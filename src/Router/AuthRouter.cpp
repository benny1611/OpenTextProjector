#include "AuthRouter.h"
#include "../Controllers/RegisterController.h"
#include "../Controllers/LoginController.h"
#include "../Controllers/WebSocketController.h"
#include "../Controllers/UploadController.h"
#include "../Upload/UploadRegistry.h"
#include "../Services/ClientHub.h"
#include "../Services/AuthService.h"
#include <Poco/Net/HTTPServerRequest.h>
#include <Poco/Net/HTTPRequestHandler.h>
#include <Poco/Net/HTTPServerResponse.h>
#include <Poco/URI.h>

namespace {
// Answer for every unknown URL: a clean JSON 404 instead of Poco's empty 501.
// The body is not read, so the connection is closed afterwards.
class NotFoundHandler : public Poco::Net::HTTPRequestHandler {
public:
    void handleRequest(Poco::Net::HTTPServerRequest&, Poco::Net::HTTPServerResponse& response) override {
        response.setKeepAlive(false);
        response.setStatus(Poco::Net::HTTPResponse::HTTP_NOT_FOUND);
        response.setContentType("application/json");
        response.send() << "{\"error\":\"Not found\"}";
    }
};
}

AuthRouter::AuthRouter(std::shared_ptr<DIContainer> container) : _container(container) {}

// POCO takes ownership of the returned raw pointer and deletes it when the request is done.
// We safely pass in our Singleton Services via the DI container.
Poco::Net::HTTPRequestHandler* AuthRouter::createRequestHandler(const Poco::Net::HTTPServerRequest& request) {
    Poco::URI uri(request.getURI());
    std::string path = uri.getPath();
    if (request.getMethod() == "POST") {
        if (path == "/api/register") {
            return new RegisterController(_container->resolve<AuthService>(), _container->resolve<AppConfig>());
        }
        if (path == "/api/login") {
            return new LoginController(_container->resolve<AuthService>());
        }
    }
    else if (request.getMethod() == "GET") {
        if (path == "/api/ws") {
            return new WebSocketController(_container->resolve<AuthService>(), _container->resolve<ThreadSafeQueue<Command>>(),
                                           _container->resolve<ClientHub>(), _container->resolve<AppConfig>());
        }
    }

    // Uploads: /api/storage, /api/<type> and /api/<type>/<file name>. <type> is any registered upload type
    // (fonts, videos, ...), so new types need no change here.
    std::vector<std::string> segments;
    uri.getPathSegments(segments);
    if (segments.size() >= 2 && segments.size() <= 3 && segments[0] == "api") {
        auto registry = _container->resolve<UploadRegistry>();
        if (segments.size() == 2 && segments[1] == "storage" && request.getMethod() == "GET") {
            return new StorageController(_container->resolve<AuthService>(), registry);
        }
        if (const UploadType* type = registry->find(segments[1])) {
            return new UploadController(_container->resolve<AuthService>(), registry, *type,
                                        segments.size() == 3 ? segments[2] : std::string(),
                                        _container->resolve<ClientHub>());
        }
    }
    return new NotFoundHandler();
}