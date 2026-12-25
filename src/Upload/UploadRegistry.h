#pragma once
#include "UploadType.h"
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

// Knows all upload types and keeps track of the disk space promised to uploads that are still running.
class UploadRegistry {
public:
    // minFreeBytes: free disk space that must remain after an upload
    explicit UploadRegistry(uint64_t minFreeBytes);

    // Creates the type's folder. Throws std::invalid_argument for a name that is used or reserved.
    void add(UploadType type);

    const UploadType* find(const std::string& name) const;
    const std::vector<UploadType>& types() const { return _types; }
    uint64_t minFreeBytes() const { return _minFreeBytes; }

    // Free space on the disk of `directory`: raw, and what an upload may still use
    // (minus the reserve and the space promised to running uploads). Returns false if it cannot be read.
    bool queryStorage(const std::filesystem::path& directory, uint64_t& freeBytes, uint64_t& usableBytes) const;

    // Promises `bytes` to an upload. Fails (and reserves nothing) if the disk cannot hold it plus the reserve.
    bool reserve(const std::filesystem::path& directory, uint64_t bytes, uint64_t& usableBytes);
    void release(uint64_t bytes);

    // Held while an upload is made visible, so two uploads cannot overwrite each other
    std::mutex& finalizeMutex() { return _finalizeMutex; }

private:
    std::vector<UploadType> _types;
    uint64_t _minFreeBytes;

    mutable std::mutex _spaceMutex;
    uint64_t _reservedBytes = 0;
    std::mutex _finalizeMutex;
};
