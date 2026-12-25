#include "RegisterController.h"
#include <Poco/Net/HTTPServerRequest.h>
#include <Poco/Net/HTTPServerResponse.h>
#include <Poco/JSON/Parser.h>

RegisterController::RegisterController(std::shared_ptr<AuthService> service, std::shared_ptr<AppConfig> config)
    : _authService(service), _config(config) {}

void RegisterController::handleRequest(Poco::Net::HTTPServerRequest& request, Poco::Net::HTTPServerResponse& response) {
    // Switched off in the properties file (auth.registration_enabled = false)
    if (!_config->registrationEnabled) {
        response.setKeepAlive(false); // the request body is not read
        response.setStatus(Poco::Net::HTTPResponse::HTTP_FORBIDDEN);
        response.setContentType("application/json");
        response.send() << "{\"error\":\"Registration is disabled\"}";
        return;
    }

    try {
        Poco::JSON::Parser parser;
        auto jsonObject = parser.parse(request.stream()).extract<Poco::JSON::Object::Ptr>();
        
        std::string username = jsonObject->getValue<std::string>("username");
        std::string password = jsonObject->getValue<std::string>("password");
        
        _authService->registerUser(username, password);
        
        response.setStatus(Poco::Net::HTTPResponse::HTTP_CREATED);
        response.setContentType("application/json");
        response.send() << "{\"status\":\"success\"}";
        
    } catch (const std::invalid_argument& exc) {
        response.setStatus(Poco::Net::HTTPResponse::HTTP_CONFLICT);
        response.setContentType("application/json");
        response.send() << "{\"error\":\"" << exc.what() << "\"}";
    } catch (const Poco::Exception& exc) {
        response.setStatus(Poco::Net::HTTPResponse::HTTP_BAD_REQUEST);
        response.setContentType("application/json");
        response.send() << "{\"error\":\"Invalid Request\"}";
    }
}