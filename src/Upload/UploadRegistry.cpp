#include "UploadRegistry.h"
#include <stdexcept>

UploadRegistry::UploadRegistry(uint64_t minFreeBytes) : _minFreeBytes(minFreeBytes) {}

void UploadRegistry::add(UploadType type) {
    // These belong to other endpoints
    static const char* reserved[] = { "login", "register", "ws", "storage" };
    for (const char* name : reserved) {
        if (type.name == name) throw std::invalid_argument("Upload type name is reserved: " + type.name);
    }
    if (type.name.empty() || find(type.name)) {
        throw std::invalid_argument("Upload type name is empty or already used: " + type.name);
    }
    if (!type.validate) {
        throw std::invalid_argument("Upload type has no validator: " + type.name);
    }
    std::filesystem::create_directories(type.directory);
    _types.push_back(std::move(type));
}

const UploadType* UploadRegistry::find(const std::string& name) const {
    for (const auto& type : _types) {
        if (type.name == name) return &type;
    }
    return nullptr;
}

bool UploadRegistry::queryStorage(const std::filesystem::path& directory, uint64_t& freeBytes, uint64_t& usableBytes) const {
    std::error_code ec;
    std::filesystem::space_info info = std::filesystem::space(directory, ec);
    if (ec) return false;

    std::lock_guard<std::mutex> lock(_spaceMutex);
    freeBytes = info.available;
    const uint64_t taken = _reservedBytes + _minFreeBytes;
    usableBytes = freeBytes > taken ? freeBytes - taken : 0;
    return true;
}

bool UploadRegistry::reserve(const std::filesystem::path& directory, uint64_t bytes, uint64_t& usableBytes) {
    std::error_code ec;
    std::filesystem::space_info info = std::filesystem::space(directory, ec);
    if (ec) {
        usableBytes = 0;
        return false;
    }

    std::lock_guard<std::mutex> lock(_spaceMutex);
    const uint64_t taken = _reservedBytes + _minFreeBytes;
    usableBytes = info.available > taken ? info.available - taken : 0;
    if (bytes > usableBytes) return false;
    _reservedBytes += bytes;
    return true;
}

void UploadRegistry::release(uint64_t bytes) {
    std::lock_guard<std::mutex> lock(_spaceMutex);
    _reservedBytes = bytes > _reservedBytes ? 0 : _reservedBytes - bytes;
}
