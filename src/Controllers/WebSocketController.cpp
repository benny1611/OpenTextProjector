#include "WebSocketController.h"
#include "Poco/Net/WebSocket.h"
#include "Poco/Net/NetException.h"
#include "Poco/URI.h"
#include "Poco/Buffer.h"
#include "Poco/JSON/Parser.h"
#include "Poco/JSON/Object.h"
#include "Poco/JSON/Array.h"
#include "Poco/Dynamic/Var.h"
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
        ~ConnectionGuard() {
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
    std::shared_ptr<ThreadSafeQueue<Command>> commandQueue)
    : _authService(authService), _commandQueue(commandQueue) {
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
        ConnectionGuard guard{ state };

        std::cout << "[WebSocket] Connection authenticated and established with: " << sub << "!" << std::endl;

        // Handed to the worker thread with every command, so it can answer this client
        auto reply = [state](const std::string& message) { sendText(state, message); };

        // Poco::Buffer grows to fit the frame, so long texts (Base64) are no problem
        Poco::Buffer<char> buffer(0);
        int flags = 0;
        int n = 0;

        do {
            n = ws.receiveFrame(buffer, flags);
            if (n > 0 && ((flags & Poco::Net::WebSocket::FRAME_OP_BITMASK) != Poco::Net::WebSocket::FRAME_OP_CLOSE)) {

                std::string receivedData(buffer.begin(), static_cast<size_t>(n));

                try {
                    Poco::JSON::Parser parser;
                    Poco::Dynamic::Var result = parser.parse(receivedData);
                    Poco::JSON::Object::Ptr jsonObject = result.extract<Poco::JSON::Object::Ptr>();

                    // Pack into our structure and hand off to the queue
                    Command newCmd;
                    newCmd.senderId = sub;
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
        } while (n > 0 && ((flags & Poco::Net::WebSocket::FRAME_OP_BITMASK) != Poco::Net::WebSocket::FRAME_OP_CLOSE));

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
