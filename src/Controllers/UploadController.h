#pragma once
#include <Poco/Net/HTTPRequestHandler.h>
#include "../Services/AuthService.h"
#include "../Upload/UploadRegistry.h"
#include <memory>
#include <string>

// One handler class for every upload type. The router creates it for:
//   GET    /api/<type>            list the files
//   PUT    /api/<type>/<file>     upload a file (the request body is the file itself)
//   DELETE /api/<type>/<file>     delete a file
// All of them need "Authorization: Bearer <jwt>".
class UploadController : public Poco::Net::HTTPRequestHandler {
public:
    UploadController(std::shared_ptr<AuthService> authService, std::shared_ptr<UploadRegistry> registry,
                     const UploadType& type, std::string fileName);

    void handleRequest(Poco::Net::HTTPServerRequest& request, Poco::Net::HTTPServerResponse& response) override;

private:
    void handleList(Poco::Net::HTTPServerResponse& response);
    void handleUpload(Poco::Net::HTTPServerRequest& request, Poco::Net::HTTPServerResponse& response, const std::string& user);
    void handleDelete(Poco::Net::HTTPServerResponse& response, const std::string& user);

    std::shared_ptr<AuthService> _authService;
    std::shared_ptr<UploadRegistry> _registry;
    const UploadType& _type;
    std::string _fileName; // from the URL, empty for the list
};

// GET /api/storage: free disk space and the limits of every upload type.
// Clients call it BEFORE uploading, so they only need the size of the file (not its content) to warn the user.
class StorageController : public Poco::Net::HTTPRequestHandler {
public:
    StorageController(std::shared_ptr<AuthService> authService, std::shared_ptr<UploadRegistry> registry);
    void handleRequest(Poco::Net::HTTPServerRequest& request, Poco::Net::HTTPServerResponse& response) override;

private:
    std::shared_ptr<AuthService> _authService;
    std::shared_ptr<UploadRegistry> _registry;
};
