#pragma once
#include <Poco/JSON/Object.h>
#include <Poco/Net/HTTPServerRequest.h>
#include <Poco/Net/HTTPServerResponse.h>
#include <sstream>
#include <string>

namespace http {

// "Authorization: Bearer <jwt>" -> "<jwt>" (empty if the header is missing or has another form)
inline std::string bearerToken(const Poco::Net::HTTPServerRequest& request) {
    const std::string header = request.get("Authorization", "");
    const std::string prefix = "Bearer ";
    if (header.size() > prefix.size() && header.compare(0, prefix.size(), prefix) == 0) {
        return header.substr(prefix.size());
    }
    return "";
}

// closeConnection: use it when the request body was NOT read, so the connection cannot be reused
inline void sendJson(Poco::Net::HTTPServerResponse& response, Poco::Net::HTTPResponse::HTTPStatus status,
                     const Poco::JSON::Object& body, bool closeConnection = false) {
    if (closeConnection) response.setKeepAlive(false);
    response.setStatus(status);
    response.setContentType("application/json");
    std::ostringstream out;
    body.stringify(out);
    response.send() << out.str();
}

inline void sendError(Poco::Net::HTTPServerResponse& response, Poco::Net::HTTPResponse::HTTPStatus status,
                      const std::string& message, bool closeConnection = false) {
    Poco::JSON::Object body;
    body.set("error", message);
    sendJson(response, status, body, closeConnection);
}

}
