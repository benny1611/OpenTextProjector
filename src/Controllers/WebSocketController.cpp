#include "WebSocketController.h"
#include "Poco/Net/WebSocket.h"
#include "Poco/Net/NetException.h"
#include "Poco/URI.h"
#include "Poco/Buffer.h"
#include "Poco/JSON/Parser.h"
#include "Poco/JSON/Object.h"
#include "Poco/JSON/Array.h"
#include "Poco/Dynamic/Var.h"
#include "Poco/Timespan.h"
#include "Poco/Exception.h"
#include <chrono>
#include <iostream>
#include <memory>
#include <mutex>
#include <sstream>

namespace {
    // Shared between this connection's handler thread and the command worker thread, which sends the replies.
    // The WebSocket object lives on the handler's stack, so the pointer is cleared (under the lock)
    // before the socket is destroyed. After that, late replies are silently dropped.
    struct ConnectionState {
        std::mutex mutex;
        Poco::Net::WebSocket* ws = nullptr;
    };

    // Clears the pointer when the handler leaves. Declared after the WebSocket, so it is destroyed first.
    struct ConnectionGuard {
        std::shared_ptr<ConnectionState> state;
        std::shared_ptr<ClientHub> hub;
        int connectionId = 0;
        ~ConnectionGuard() {
            if (hub && connectionId != 0) hub->remove(connectionId);
            std::lock_guard<std::mutex> lock(state->mutex);
            state->ws = nullptr;
        }
    };

    // Sends one text frame. Replies are small JSON messages; failures (client gone) are ignored.
    void sendText(const std::shared_ptr<ConnectionState>& state, const std::string& message) {
        std::lock_guard<std::mutex> lock(state->mutex);
        if (!state->ws) return;
        try {
            state->ws->sendFrame(message.data(), static_cast<int>(message.size()), Poco::Net::WebSocket::FRAME_TEXT);
        }
        catch (const Poco::Exception&) {
            // The client closed the connection; the receive loop will notice it
        }
    }

    // Answers a WebSocket ping frame (control frames are small, at most 125 bytes)
    void sendPong(const std::shared_ptr<ConnectionState>& state, const char* data, int length) {
        std::lock_guard<std::mutex> lock(state->mutex);
        if (!state->ws) return;
        try {
            state->ws->sendFrame(data, length, Poco::Net::WebSocket::FRAME_FLAG_FIN | Poco::Net::WebSocket::FRAME_OP_PONG);
        }
        catch (const Poco::Exception&) {
        }
    }

    // Asks the client to close in a friendly way (idle timeout, server stopping)
    void sendClose(const std::shared_ptr<ConnectionState>& state, Poco::UInt16 code, const std::string& reason) {
        std::lock_guard<std::mutex> lock(state->mutex);
        if (!state->ws) return;
        try {
            state->ws->shutdown(code, reason);
        }
        catch (const Poco::Exception&) {
        }
    }

    // {"ping": true, "request_id": ...} -> {"pong": true, "request_id": ..., "server_time": <ms since 1970>}
    // Handled right here on the connection thread (not by the command worker), so it is answered even when the
    // worker is busy. Returns true if the message was a ping.
    bool answerPing(const std::shared_ptr<ConnectionState>& state, const Poco::JSON::Object::Ptr& message) {
        if (!message || !message->has("ping")) return false;
        Poco::JSON::Object reply;
        reply.set("pong", true);
        if (message->has("request_id")) {
            Poco::Dynamic::Var requestId = message->get("request_id");
            if (requestId.isString() || requestId.isNumeric()) reply.set("request_id", requestId);
        }
        const auto now = std::chrono::system_clock::now().time_since_epoch();
        reply.set("server_time", static_cast<Poco::Int64>(std::chrono::duration_cast<std::chrono::milliseconds>(now).count()));
        std::ostringstream out;
        reply.stringify(out);
        sendText(state, out.str());
        return true;
    }

    std::string errorReply(const std::string& message) {
        Poco::JSON::Object reply;
        reply.set("ok", false);
        Poco::JSON::Array::Ptr errors = new Poco::JSON::Array;
        errors->add(message);
        reply.set("errors", errors);
        std::ostringstream out;
        reply.stringify(out);
        return out.str();
    }
}

WebSocketController::WebSocketController(
    std::shared_ptr<AuthService> authService,
    std::shared_ptr<ThreadSafeQueue<Command>> commandQueue,
    std::shared_ptr<ClientHub> hub,
    std::shared_ptr<AppConfig> config)
    : _authService(authService), _commandQueue(commandQueue), _hub(hub), _config(config) {
}

void WebSocketController::handleRequest(Poco::Net::HTTPServerRequest& request, Poco::Net::HTTPServerResponse& response) {
    try {
        std::string token = extractToken(request.getURI());
        std::string sub;

        if (token.empty() || !_authService->validateToken(token, sub)) {
            response.setStatus(Poco::Net::HTTPServerResponse::HTTP_UNAUTHORIZED);
            response.setContentType("text/plain");
            response.send() << "401 Unauthorized: Invalid or expired token.";
            return;
        }

        Poco::Net::WebSocket ws(request, response);
        auto state = std::make_shared<ConnectionState>();
        state->ws = &ws;
        ConnectionGuard guard{ state, _hub, 0 };

        // Without this, Poco keeps the HTTP server's timeout for the upgraded connection and cuts a quiet
        // client off. Now the limit is ours: a client that sends a ping now and then is never cut off.
        const int idleSeconds = _config ? _config->websocketIdleTimeoutSeconds : 90;
        ws.setReceiveTimeout(Poco::Timespan(idleSeconds > 0 ? idleSeconds : 0, 0));
        ws.setSendTimeout(Poco::Timespan(10, 0)); // a client that stopped reading must not block the broadcasts forever
        ws.setKeepAlive(true);                    // lets the operating system notice dead connections too

        std::cout << "[WebSocket] Connection authenticated and established with: " << sub << "!" << std::endl;

        // Handed to the worker thread with every command, so it can answer this client
        auto reply = [state](const std::string& message) { sendText(state, message); };
        if (_hub) guard.connectionId = _hub->add(sub, reply); // from now on this client also receives change events

        int flags = 0;

        while (true) {
            // A NEW buffer for every frame: receiveFrame() appends to the buffer it is given, so a reused buffer
            // still holds the previous message (the second message would then fail as "Excess characters").
            // Poco::Buffer grows to fit the frame, so long texts (Base64) are no problem.
            Poco::Buffer<char> buffer(0);
            int n = 0;
            try {
                n = ws.receiveFrame(buffer, flags);
            }
            catch (const Poco::TimeoutException&) {
                std::cout << "[WebSocket] " << sub << " sent nothing for " << idleSeconds << " s, closing the connection" << std::endl;
                sendClose(state, Poco::Net::WebSocket::WS_ENDPOINT_GOING_AWAY, "Idle timeout");
                break;
            }
            catch (const Poco::Exception& e) { // reset, broken frame, ...
                std::cout << "[WebSocket] Connection with " << sub << " ended: " << e.displayText() << std::endl;
                break;
            }

            const int opcode = flags & Poco::Net::WebSocket::FRAME_OP_BITMASK;
            if (opcode == Poco::Net::WebSocket::FRAME_OP_CLOSE) break;
            if (opcode == Poco::Net::WebSocket::FRAME_OP_PING) { // protocol level ping (not from browsers): same payload back
                sendPong(state, buffer.begin(), n);
                continue;
            }
            if (opcode == Poco::Net::WebSocket::FRAME_OP_PONG) continue;
            if (n <= 0) break; // the connection was closed without a close frame

            std::string receivedData(buffer.begin(), static_cast<size_t>(n));

            try {
                Poco::JSON::Parser parser;
                Poco::Dynamic::Var result = parser.parse(receivedData);
                Poco::JSON::Object::Ptr jsonObject = result.extract<Poco::JSON::Object::Ptr>();

                if (answerPing(state, jsonObject)) continue;

                // Pack into our structure and hand off to the queue
                Command newCmd;
                newCmd.senderId = sub;
                newCmd.connectionId = guard.connectionId;
                newCmd.payload = jsonObject;
                newCmd.reply = reply;

                _commandQueue->push(newCmd);

            }
            catch (const Poco::Exception& e) {
                std::cerr << "[WebSocket JSON Error] From " << sub << ": " << e.displayText() << std::endl;
                sendText(state, errorReply("Invalid JSON: the message must be a JSON object"));
            }
            catch (const std::exception& e) {
                std::cerr << "[WebSocket JSON Error] From " << sub << ": " << e.what() << std::endl;
                sendText(state, errorReply("Invalid JSON: the message must be a JSON object"));
            }
        }

        std::cout << "[WebSocket] Connection closed gracefully with " << sub << "!" << std::endl;
    }
    catch (Poco::Exception& exc) {
        std::cerr << "[Server Error] " << exc.displayText() << std::endl;
        if (!response.sent()) {
            response.setStatus(Poco::Net::HTTPServerResponse::HTTP_INTERNAL_SERVER_ERROR);
            response.send();
        }
    }
}

std::string WebSocketController::extractToken(const std::string& uriString) {
    Poco::URI uri(uriString);
    auto queryParameters = uri.getQueryParameters();
    for (const auto& param : queryParameters) {
        if (param.first == "token") {
            return param.second;
        }
    }
    return "";
}
