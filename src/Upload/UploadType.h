#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

struct ValidationResult {
    bool ok = false;
    std::string message; // why it failed, or (when ok) a short description of what was found

    static ValidationResult success(std::string description = "") { return { true, std::move(description) }; }
    static ValidationResult failure(std::string reason) { return { false, std::move(reason) }; }
};

// Describes one kind of uploadable file. To support a new kind (images, GIFs, ...):
//   1. write a function like makeVideoUploadType() that fills in this struct (see VideoUploadType.cpp)
//   2. register it in main.cpp:  uploadRegistry->add(makeImageUploadType(...));
// The HTTP endpoints (/api/<name>) and the storage checks then work for it automatically.
struct UploadType {
    std::string name;                        // URL segment: "videos" -> GET /api/videos, PUT /api/videos/<file>
    std::filesystem::path directory;         // where the files are stored
    uint64_t maxBytes = 0;                   // largest accepted file
    std::vector<std::string> extensions;     // allowed file extensions: lowercase, without the dot
    std::vector<std::string> protectedFiles; // file names that cannot be deleted (the program needs them)
    std::map<std::string, std::string> mimeTypes; // extension -> Content-Type used for downloads (optional)

    // Looks at the CONTENT of a completely received file and decides whether it really is what its
    // extension says. Called once per upload, before the file is made visible.
    std::function<ValidationResult(const std::filesystem::path& file, const std::string& extension)> validate;
};
