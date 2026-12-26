#include "VideoManager.h"
#include <algorithm>
#include <filesystem>

extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/log.h>
}

VideoManager::VideoManager(std::shared_ptr<RenderContext> context)
    : context(std::move(context)), _logger(Poco::Logger::get("VideoManager")) {
    av_log_set_level(AV_LOG_ERROR);
}

VideoManager::~VideoManager() = default;

int VideoManager::createVideo(const std::string& fileName, float x, float y, float width, float height) {
    // Only plain file names inside resources/videos/ are accepted (no "..", no sub-paths, no URLs)
    std::filesystem::path name(fileName);
    if (fileName.empty() || name.filename() != name || fileName == "." || fileName == "..") {
        _logger.error("Rejected video file name: " + fileName);
        return -1;
    }
    std::filesystem::path fullPath = std::filesystem::path("resources/videos") / name;
    if (!std::filesystem::is_regular_file(fullPath)) {
        _logger.error("Video file not found: " + fullPath.string());
        return -1;
    }

    std::lock_guard<std::mutex> lock(managerMutex);
    int id = context->allocateId();
    auto player = std::make_unique<VideoPlayer>(id, fullPath.string());
    player->setBoxPosition(x, y);
    player->setBoxSize(width, height);
    player->start();
    videos[id] = std::move(player);
    context->markOrderDirty();
    _logger.debug("Created video @%d: %s at x: %.2f, y: %.2f, width: %.2f, height: %.2f", id, fullPath.string(),
        static_cast<double>(x), static_cast<double>(y), static_cast<double>(width), static_cast<double>(height));
    return id;
}

void VideoManager::removeVideo(int id) {
    std::lock_guard<std::mutex> lock(managerMutex);
    auto it = videos.find(id);
    if (it == videos.end()) return;
    trash.push_back(std::move(it->second)); // destroyed on the GL thread in releasePending()
    videos.erase(it);
    context->markOrderDirty();
}

void VideoManager::setBoxPosition(int id, float x, float y) {
    std::lock_guard<std::mutex> lock(managerMutex);
    auto it = videos.find(id);
    if (it == videos.end()) return;
    auto pos = it->second->getBoxPosition();
    if (pos.first != x || pos.second != y) {
        it->second->setBoxPosition(x, y);
        _logger.debug("@%d: Box position set to: %.2f, %.2f", id, static_cast<double>(x), static_cast<double>(y));
    }
}

void VideoManager::setBoxSize(int id, float width, float height) {
    std::lock_guard<std::mutex> lock(managerMutex);
    auto it = videos.find(id);
    if (it == videos.end()) return;
    auto size = it->second->getBoxSize();
    if (size.first != width || size.second != height) {
        it->second->setBoxSize(width, height);
        _logger.debug("@%d: Box size set to: %.2f x %.2f", id, static_cast<double>(width), static_cast<double>(height));
    }
}

void VideoManager::setZIndex(int id, int zIndex) {
    std::lock_guard<std::mutex> lock(managerMutex);
    auto it = videos.find(id);
    if (it == videos.end()) return;
    if (it->second->getZIndex() != zIndex) {
        it->second->setZIndex(zIndex);
        context->markOrderDirty();
        _logger.debug("@%d: Set Z index to: %d", id, zIndex);
    }
}

void VideoManager::setLoop(int id, bool loop) {
    std::lock_guard<std::mutex> lock(managerMutex);
    auto it = videos.find(id);
    if (it != videos.end()) it->second->setLoop(loop);
}

void VideoManager::setPaused(int id, bool paused) {
    std::lock_guard<std::mutex> lock(managerMutex);
    auto it = videos.find(id);
    if (it != videos.end()) it->second->setPaused(paused);
}

bool VideoManager::hasId(int id) {
    std::lock_guard<std::mutex> lock(managerMutex);
    return videos.find(id) != videos.end();
}

void VideoManager::collectRenderables(std::vector<IRenderable*>& out) {
    for (auto& pair : videos) {
        out.push_back(pair.second.get());
    }
}

void VideoManager::rescale(float scaleX, float scaleY) {
    for (auto& pair : videos) {
        pair.second->rescale(scaleX, scaleY);
    }
}

void VideoManager::releasePending() {
    trash.clear();
}


namespace {
    Poco::JSON::Array::Ptr pair(float a, float b) {
        Poco::JSON::Array::Ptr array = new Poco::JSON::Array;
        array->add(static_cast<double>(a));
        array->add(static_cast<double>(b));
        return array;
    }

    Poco::JSON::Object::Ptr describePlayer(const VideoPlayer& player) {
        Poco::JSON::Object::Ptr json = new Poco::JSON::Object;
        json->set("id", player.getId());
        json->set("file", std::filesystem::path(player.getFilePath()).filename().string());
        auto position = player.getBoxPosition();
        auto size = player.getBoxSize();
        json->set("box_position", pair(position.first, position.second));
        json->set("box_size", pair(size.first, size.second));
        json->set("z_index", player.getZIndex());
        json->set("loop", player.getLoop());
        json->set("paused", player.isPaused());
        return json;
    }
}

Poco::JSON::Object::Ptr VideoManager::describe(int id) {
    std::lock_guard<std::mutex> lock(managerMutex);
    auto it = videos.find(id);
    if (it == videos.end()) return nullptr;
    return describePlayer(*it->second);
}

Poco::JSON::Array::Ptr VideoManager::describeAll() {
    std::lock_guard<std::mutex> lock(managerMutex);
    std::vector<int> ids;
    for (const auto& entry : videos) ids.push_back(entry.first);
    std::sort(ids.begin(), ids.end());
    Poco::JSON::Array::Ptr all = new Poco::JSON::Array;
    for (int id : ids) all->add(describePlayer(*videos[id]));
    return all;
}
