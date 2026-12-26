#pragma once
#include "IRenderManager.h"
#include "RenderContext.h"
#include "VideoPlayer.h"
#include <Poco/Logger.h>
#include <Poco/JSON/Array.h>
#include <Poco/JSON/Object.h>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

class VideoManager : public IRenderManager {
public:
    explicit VideoManager(std::shared_ptr<RenderContext> context);
    ~VideoManager() override;

    // Thread-safe facade for external workers (same style as TextManager).
    // fileName is a file inside resources/videos/ (e.g. "intro.mp4"). Returns the new id, or -1 if the file is invalid.
    int createVideo(const std::string& fileName, float x, float y, float width, float height);
    void removeVideo(int id);

    void setBoxPosition(int id, float x, float y);
    void setBoxSize(int id, float width, float height);
    void setZIndex(int id, int zIndex);
    void setLoop(int id, bool loop);
    void setPaused(int id, bool paused);
    bool hasId(int id);

    // The current state of one video (or all, sorted by id), in the field names of the "video" command.
    // Returns null if the id does not exist.
    Poco::JSON::Object::Ptr describe(int id);
    Poco::JSON::Array::Ptr describeAll();

    // IRenderManager
    std::mutex& getMutex() override { return managerMutex; }
    void collectRenderables(std::vector<IRenderable*>& out) override;
    void releasePending() override;
    void rescale(float scaleX, float scaleY) override;

private:
    std::shared_ptr<RenderContext> context;
    std::mutex managerMutex;
    std::unordered_map<int, std::unique_ptr<VideoPlayer>> videos;
    std::vector<std::unique_ptr<VideoPlayer>> trash; // removed, destroyed on the GL thread
    Poco::Logger& _logger;
};
