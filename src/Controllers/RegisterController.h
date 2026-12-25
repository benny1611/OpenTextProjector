#pragma once
#include <Poco/Net/HTTPRequestHandler.h>
#include "../Services/AuthService.h"
#include "../Core/AppConfig.h"
#include <memory>

class RegisterController : public Poco::Net::HTTPRequestHandler {
private:
    std::shared_ptr<AuthService> _authService;
    std::shared_ptr<AppConfig> _config;
public:
    RegisterController(std::shared_ptr<AuthService> service, std::shared_ptr<AppConfig> config);
    void handleRequest(Poco::Net::HTTPServerRequest& request, Poco::Net::HTTPServerResponse& response) override;
};