#include "UploadController.h"
#include "../Util/Http.h"
#include <Poco/JSON/Array.h>
#include <Poco/Logger.h>
#include <Poco/URI.h>
#include <algorithm>
#include <cctype>
#include <fstream>
#include <random>

namespace {

using Poco::Net::HTTPResponse;

std::string toLower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

bool isNameChar(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == ' ' || c == '_' || c == '-';
}

bool isWindowsReservedName(const std::string& stem) {
    static const char* reserved[] = { "con", "prn", "aux", "nul", "com1", "com2", "com3", "com4", "com5", "com6",
                                      "com7", "com8", "com9", "lpt1", "lpt2", "lpt3", "lpt4", "lpt5", "lpt6", "lpt7",
                                      "lpt8", "lpt9" };
    const std::string lower = toLower(stem);
    for (const char* name : reserved) {
        if (lower == name) return true;
    }
    return false;
}

// Accepts only simple names like "My Video-2.mp4": letters, digits, space, _ and - in the name, one dot, an
// allowed extension. Never a path. On success `stored` is the name to store (extension in lowercase).
bool checkFileName(const std::string& name, const UploadType& type, std::string& stored, std::string& error) {
    const size_t dot = name.find('.');
    if (name.empty() || name.size() > 100 || dot == std::string::npos || dot != name.rfind('.')) {
        error = "The file name must look like \"name.ext\" (letters, digits, space, _ and -, one dot, at most 100 characters)";
        return false;
    }
    const std::string stem = name.substr(0, dot);
    const std::string extension = toLower(name.substr(dot + 1));
    const bool stemOk = !stem.empty() && stem.size() <= 64 && std::isalnum(static_cast<unsigned char>(stem[0])) &&
                        stem.back() != ' ' && std::all_of(stem.begin(), stem.end(), isNameChar);
    if (!stemOk || isWindowsReservedName(stem)) {
        error = "The file name must look like \"name.ext\" (letters, digits, space, _ and -, one dot, at most 100 characters)";
        return false;
    }
    if (std::find(type.extensions.begin(), type.extensions.end(), extension) == type.extensions.end()) {
        error = "Allowed file types for " + type.name + ":";
        for (const auto& allowed : type.extensions) error += " ." + allowed;
        return false;
    }
    stored = stem + "." + extension;
    return true;
}

// Deletes the half-written temporary file unless the upload succeeded
struct TempFile {
    std::filesystem::path path;
    bool keep = false;
    ~TempFile() {
        if (!keep) {
            std::error_code ec;
            std::filesystem::remove(path, ec);
        }
    }
};

// Space promised to this upload is given back when the upload ends, however it ends
struct Reservation {
    UploadRegistry& registry;
    uint64_t bytes;
    ~Reservation() { registry.release(bytes); }
};

std::string randomHex() {
    static std::mutex mutex;
    static std::mt19937_64 engine{ std::random_device{}() };
    std::lock_guard<std::mutex> lock(mutex);
    const char* digits = "0123456789abcdef";
    std::string result;
    for (int i = 0; i < 16; i++) result += digits[engine() % 16];
    return result;
}

// "Movie.MP4" -> "mp4", "noextension" -> ""
std::string extensionOf(const std::filesystem::path& path) {
    const std::string extension = path.extension().string();
    return extension.empty() ? "" : toLower(extension.substr(1));
}

bool isHiddenOrTemp(const std::string& name) {
    return name.empty() || name[0] == '.';
}

Poco::JSON::Array::Ptr toJsonArray(const std::vector<std::string>& items) {
    Poco::JSON::Array::Ptr array = new Poco::JSON::Array;
    for (const auto& item : items) array->add(item);
    return array;
}

} // namespace

// ---------------------------------------------------------------------------------------------

UploadController::UploadController(std::shared_ptr<AuthService> authService, std::shared_ptr<UploadRegistry> registry,
                                   const UploadType& type, std::string fileName, std::shared_ptr<ClientHub> hub)
    : _authService(std::move(authService)), _registry(std::move(registry)), _hub(std::move(hub)),
      _type(type), _fileName(std::move(fileName)) {}

void UploadController::handleRequest(Poco::Net::HTTPServerRequest& request, Poco::Net::HTTPServerResponse& response) {
    const std::string& method = request.getMethod();

    // Everything here needs a logged-in user
    std::string user;
    const std::string token = http::bearerToken(request);
    if (token.empty() || !_authService->validateToken(token, user)) {
        response.set("WWW-Authenticate", "Bearer");
        http::sendError(response, HTTPResponse::HTTP_UNAUTHORIZED, "Invalid or expired token. Send \"Authorization: Bearer <token>\"", true);
        return;
    }

    try {
        if (_fileName.empty() && method == "GET") {
            handleList(response);
        } else if (!_fileName.empty() && method == "GET") {
            handleDownload(request, response);
        } else if (!_fileName.empty() && method == "PUT") {
            handleUpload(request, response, user);
        } else if (!_fileName.empty() && method == "DELETE") {
            handleDelete(response, user);
        } else {
            response.set("Allow", _fileName.empty() ? "GET" : "GET, PUT, DELETE");
            http::sendError(response, HTTPResponse::HTTP_METHOD_NOT_ALLOWED, "Method not allowed here", true);
        }
    }
    catch (const Poco::Exception& e) { // (a Poco exception is also a std::exception, so it must come first)
        Poco::Logger::get("UploadController").error("Upload request failed: " + e.displayText());
        if (!response.sent()) http::sendError(response, HTTPResponse::HTTP_INTERNAL_SERVER_ERROR, "Internal error", true);
    }
    catch (const std::exception& e) {
        Poco::Logger::get("UploadController").error(std::string("Upload request failed: ") + e.what());
        if (!response.sent()) http::sendError(response, HTTPResponse::HTTP_INTERNAL_SERVER_ERROR, "Internal error", true);
    }
}

void UploadController::handleList(Poco::Net::HTTPServerResponse& response) {
    struct Entry { std::string name; uint64_t size; };
    std::vector<Entry> entries;

    std::error_code ec;
    for (std::filesystem::directory_iterator it(_type.directory, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().string();
        std::error_code fileEc;
        if (isHiddenOrTemp(name) || !it->is_regular_file(fileEc)) continue;
        const std::string extension = extensionOf(it->path());
        if (std::find(_type.extensions.begin(), _type.extensions.end(), extension) == _type.extensions.end()) continue;
        entries.push_back({ name, static_cast<uint64_t>(it->file_size(fileEc)) });
    }
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return toLower(a.name) < toLower(b.name); });

    Poco::JSON::Array::Ptr files = new Poco::JSON::Array;
    for (const auto& entry : entries) {
        Poco::JSON::Object::Ptr file = new Poco::JSON::Object;
        file->set("name", entry.name);
        file->set("size", entry.size);
        files->add(file);
    }
    Poco::JSON::Object body;
    body.set("type", _type.name);
    body.set("files", files);
    http::sendJson(response, HTTPResponse::HTTP_OK, body);
}

void UploadController::handleUpload(Poco::Net::HTTPServerRequest& request, Poco::Net::HTTPServerResponse& response, const std::string& user) {
    Poco::Logger& logger = Poco::Logger::get("UploadController");

    // --- Everything below is decided from the request HEADERS only. Not one byte of the file is read yet.
    // (Rejections keep the connection from being reused, because the body is left unread.)

    std::string storedName, error;
    if (!checkFileName(_fileName, _type, storedName, error)) {
        http::sendError(response, HTTPResponse::HTTP_BAD_REQUEST, error, true);
        return;
    }

    // The size must be announced: we need it for the limits and the disk check
    if (request.getChunkedTransferEncoding() || !request.hasContentLength()) {
        http::sendError(response, HTTPResponse::HTTP_LENGTH_REQUIRED,
                        "Send the file with a Content-Length header (chunked uploads are not accepted)", true);
        return;
    }
    const uint64_t length = static_cast<uint64_t>(request.getContentLength64());
    if (length == 0) {
        http::sendError(response, HTTPResponse::HTTP_BAD_REQUEST, "The file is empty", true);
        return;
    }
    if (length > _type.maxBytes) {
        Poco::JSON::Object body;
        body.set("error", "The file is too large for " + _type.name);
        body.set("size", length);
        body.set("max_bytes", _type.maxBytes);
        http::sendJson(response, HTTPResponse::HTTP_REQUEST_ENTITY_TOO_LARGE, body, true);
        return;
    }

    const std::filesystem::path finalPath = _type.directory / storedName;
    std::error_code ec;
    if (std::filesystem::exists(finalPath, ec)) {
        http::sendError(response, HTTPResponse::HTTP_CONFLICT,
                        "A file named \"" + storedName + "\" already exists. Delete it first or use another name", true);
        return;
    }

    // Is there room on the disk? (This also counts the space promised to other running uploads.)
    uint64_t usable = 0;
    if (!_registry->reserve(_type.directory, length, usable)) {
        Poco::JSON::Object body;
        body.set("error", "Not enough free disk space for this file");
        body.set("size", length);
        body.set("available_bytes", usable);
        http::sendJson(response, HTTPResponse::HTTP_INSUFFICIENT_STORAGE, body, true);
        return;
    }
    Reservation reservation{ *_registry, length };

    // --- Now the body is read, in small pieces, straight into a temporary file next to the final one.
    TempFile temp{ _type.directory / (".upload-" + randomHex() + ".part") };
    {
        std::ofstream out(temp.path, std::ios::binary);
        if (!out) {
            http::sendError(response, HTTPResponse::HTTP_INTERNAL_SERVER_ERROR, "The file could not be stored", true);
            return;
        }

        std::istream& in = request.stream();
        std::vector<char> buffer(64 * 1024);
        uint64_t received = 0;
        while (received < length) {
            in.read(buffer.data(), static_cast<std::streamsize>(std::min<uint64_t>(buffer.size(), length - received)));
            const std::streamsize count = in.gcount();
            if (count <= 0) break;
            out.write(buffer.data(), count);
            if (!out) {
                http::sendError(response, HTTPResponse::HTTP_INSUFFICIENT_STORAGE, "The disk is full", true);
                return;
            }
            received += static_cast<uint64_t>(count);
        }
        out.close();

        if (received != length) {
            logger.warning("Upload of " + storedName + " by " + user + " was interrupted");
            return; // the client is gone, nobody to answer. The temporary file is removed by TempFile
        }
    }

    // --- Look inside the file. Only now does the file exist completely, still under a temporary name.
    const std::string extension = extensionOf(storedName);
    ValidationResult check = _type.validate(temp.path, extension);
    if (!check.ok) {
        logger.warning("Rejected upload " + storedName + " by " + user + ": " + check.message);
        http::sendError(response, HTTPResponse::HTTP_UNSUPPORTED_MEDIA_TYPE, check.message);
        return;
    }

    // --- Make it visible. Under a lock so two uploads of the same name cannot replace each other.
    {
        std::lock_guard<std::mutex> lock(_registry->finalizeMutex());
        if (std::filesystem::exists(finalPath, ec)) {
            http::sendError(response, HTTPResponse::HTTP_CONFLICT, "A file named \"" + storedName + "\" already exists");
            return;
        }
        std::filesystem::rename(temp.path, finalPath, ec);
        if (ec) {
            logger.error("Could not move upload into place: " + ec.message());
            http::sendError(response, HTTPResponse::HTTP_INTERNAL_SERVER_ERROR, "The file could not be stored");
            return;
        }
        temp.keep = true;
    }

    logger.information("Stored " + _type.name + "/" + storedName + " (" + std::to_string(length) + " bytes) uploaded by " + user);
    Poco::JSON::Object body;
    body.set("type", _type.name);
    body.set("name", storedName);
    body.set("size", length);
    body.set("details", check.message);
    http::sendJson(response, HTTPResponse::HTTP_CREATED, body);
    notify("file_uploaded", user, storedName, length);
}

void UploadController::handleDelete(Poco::Net::HTTPServerResponse& response, const std::string& user) {
    std::string storedName, error;
    if (!checkFileName(_fileName, _type, storedName, error)) {
        http::sendError(response, HTTPResponse::HTTP_BAD_REQUEST, error);
        return;
    }
    // Files the program needs (like the default font) stay
    for (const auto& protectedFile : _type.protectedFiles) {
        if (toLower(protectedFile) == toLower(storedName)) {
            http::sendError(response, HTTPResponse::HTTP_FORBIDDEN, "This file is needed by the program and cannot be deleted");
            return;
        }
    }

    const std::filesystem::path path = _type.directory / storedName;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) {
        http::sendError(response, HTTPResponse::HTTP_NOT_FOUND, "No such file");
        return;
    }
    if (!std::filesystem::remove(path, ec) || ec) {
        http::sendError(response, HTTPResponse::HTTP_CONFLICT, "The file could not be deleted (is it in use?)");
        return;
    }

    Poco::Logger::get("UploadController").information("Deleted " + _type.name + "/" + storedName + " by " + user);
    Poco::JSON::Object body;
    body.set("deleted", storedName);
    http::sendJson(response, HTTPResponse::HTTP_OK, body);
    notify("file_deleted", user, storedName, 0);
}

// Every connected client hears about it (the uploader or deleter too: its other open pages need it as well)
void UploadController::notify(const std::string& eventName, const std::string& user, const std::string& fileName, uint64_t size) {
    if (!_hub) return;
    Poco::JSON::Object::Ptr event = ClientHub::makeEvent(eventName, user);
    event->set("type", _type.name);
    event->set("name", fileName);
    if (eventName == "file_uploaded") event->set("size", size);
    _hub->broadcast(*event);
}

// GET /api/<type>/<file>: sends the file. A single "Range: bytes=..." is supported, so big videos can be resumed.
void UploadController::handleDownload(Poco::Net::HTTPServerRequest& request, Poco::Net::HTTPServerResponse& response) {
    std::string storedName, error;
    if (!checkFileName(_fileName, _type, storedName, error)) {
        http::sendError(response, HTTPResponse::HTTP_BAD_REQUEST, error);
        return;
    }
    const std::filesystem::path path = _type.directory / storedName;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) {
        http::sendError(response, HTTPResponse::HTTP_NOT_FOUND, "No such file");
        return;
    }
    const uint64_t size = static_cast<uint64_t>(std::filesystem::file_size(path, ec));
    std::ifstream in(path, std::ios::binary);
    if (ec || !in) {
        http::sendError(response, HTTPResponse::HTTP_INTERNAL_SERVER_ERROR, "The file could not be read");
        return;
    }

    // Which part? Default: everything. A Range header we do not understand is ignored (allowed by HTTP).
    uint64_t first = 0, last = size > 0 ? size - 1 : 0;
    bool partial = false;
    const std::string range = request.get("Range", "");
    if (size > 0 && range.compare(0, 6, "bytes=") == 0 && range.find(',') == std::string::npos) {
        const std::string spec = range.substr(6);
        const size_t dash = spec.find('-');
        auto number = [](const std::string& text, uint64_t& value) {
            if (text.empty() || text.size() > 18 || !std::all_of(text.begin(), text.end(), [](unsigned char c) { return std::isdigit(c) != 0; })) return false;
            value = std::stoull(text);
            return true;
        };
        uint64_t a = 0, b = 0;
        bool understood = false, satisfiable = true;
        if (dash != std::string::npos) {
            const std::string from = spec.substr(0, dash), to = spec.substr(dash + 1);
            if (from.empty() && number(to, b)) {                 // "-500": the last 500 bytes
                understood = true;
                if (b == 0) satisfiable = false;
                else { a = b >= size ? 0 : size - b; b = size - 1; }
            } else if (number(from, a) && to.empty()) {          // "500-": from byte 500 to the end
                understood = true;
                b = size - 1;
                satisfiable = a < size;
            } else if (number(from, a) && number(to, b) && a <= b) { // "500-999"
                understood = true;
                satisfiable = a < size;
                if (b >= size) b = size - 1;
            }
        }
        if (understood && !satisfiable) {
            response.set("Content-Range", "bytes */" + std::to_string(size));
            http::sendError(response, HTTPResponse::HTTP_REQUESTED_RANGE_NOT_SATISFIABLE, "The requested range is outside the file");
            return;
        }
        if (understood) { first = a; last = b; partial = true; }
    }

    const std::string extension = extensionOf(storedName);
    auto mime = _type.mimeTypes.find(extension);
    response.setContentType(mime != _type.mimeTypes.end() ? mime->second : "application/octet-stream");
    response.set("Accept-Ranges", "bytes");
    response.set("X-Content-Type-Options", "nosniff");
    response.set("Cache-Control", "private, no-cache");
    if (Poco::URI(request.getURI()).getQuery().find("download=1") != std::string::npos) {
        response.set("Content-Disposition", "attachment; filename=\"" + storedName + "\""); // the name has only safe characters
    }
    const uint64_t length = size == 0 ? 0 : last - first + 1;
    if (partial) {
        response.setStatus(HTTPResponse::HTTP_PARTIAL_CONTENT);
        response.set("Content-Range", "bytes " + std::to_string(first) + "-" + std::to_string(last) + "/" + std::to_string(size));
    } else {
        response.setStatus(HTTPResponse::HTTP_OK);
    }
    response.setContentLength64(static_cast<std::streamsize>(length));

    std::ostream& out = response.send();
    in.seekg(static_cast<std::streamoff>(first));
    std::vector<char> buffer(64 * 1024);
    uint64_t remaining = length;
    while (remaining > 0 && out) {   // `out` fails when the client has gone away
        in.read(buffer.data(), static_cast<std::streamsize>(std::min<uint64_t>(buffer.size(), remaining)));
        const std::streamsize count = in.gcount();
        if (count <= 0) break;
        out.write(buffer.data(), count);
        remaining -= static_cast<uint64_t>(count);
    }
}

// ---------------------------------------------------------------------------------------------

StorageController::StorageController(std::shared_ptr<AuthService> authService, std::shared_ptr<UploadRegistry> registry)
    : _authService(std::move(authService)), _registry(std::move(registry)) {}

void StorageController::handleRequest(Poco::Net::HTTPServerRequest& request, Poco::Net::HTTPServerResponse& response) {
    std::string user;
    const std::string token = http::bearerToken(request);
    if (token.empty() || !_authService->validateToken(token, user)) {
        response.set("WWW-Authenticate", "Bearer");
        http::sendError(response, HTTPResponse::HTTP_UNAUTHORIZED, "Invalid or expired token. Send \"Authorization: Bearer <token>\"", true);
        return;
    }

    Poco::JSON::Array::Ptr types = new Poco::JSON::Array;
    uint64_t freeBytes = 0, usableBytes = 0;
    bool known = false;
    for (const auto& type : _registry->types()) {
        uint64_t typeFree = 0, typeUsable = 0;
        if (_registry->queryStorage(type.directory, typeFree, typeUsable)) {
            if (!known) { freeBytes = typeFree; usableBytes = typeUsable; known = true; }
        }
        Poco::JSON::Object::Ptr entry = new Poco::JSON::Object;
        entry->set("name", type.name);
        entry->set("path", "/api/" + type.name);
        entry->set("max_bytes", type.maxBytes);
        entry->set("extensions", toJsonArray(type.extensions));
        entry->set("available_bytes", std::min(typeUsable, type.maxBytes));
        types->add(entry);
    }

    Poco::JSON::Object body;
    body.set("free_bytes", freeBytes);
    body.set("min_free_bytes", _registry->minFreeBytes());
    body.set("usable_bytes", usableBytes);
    body.set("types", types);
    http::sendJson(response, HTTPResponse::HTTP_OK, body);
}
