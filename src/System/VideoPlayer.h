#pragma once
#include "IRenderable.h"
#include <glad/glad.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// One playing video. A background thread demuxes/decodes with FFmpeg, converts each frame to RGBA and
// paces it against the clock. The GL thread (render()) only uploads the newest frame and draws it.
//
// The video is drawn "contain" style: scaled uniformly to fit inside the user's box, centered,
// never stretched. Leftover space in the box stays transparent.
class VideoPlayer : public IRenderable {
public:
    VideoPlayer(int id, std::string filePath);
    ~VideoPlayer() override; // Must run on the GL thread (deletes the texture). Joins the decode thread.

    VideoPlayer(const VideoPlayer&) = delete;
    VideoPlayer& operator=(const VideoPlayer&) = delete;

    void start();

    // IRenderable
    int getId() const override { return id; }
    int getZIndex() const override { return zIndex; }
    void render() override;

    // Box + z-index: only touched while the VideoManager mutex is held.
    void setBoxPosition(float x, float y) { boxX = x; boxY = y; }
    void setBoxSize(float width, float height) { boxWidth = width; boxHeight = height; }
    void setZIndex(int z) { zIndex = z; }
    void rescale(float scaleX, float scaleY) { boxX *= scaleX; boxY *= scaleY; boxWidth *= scaleX; boxHeight *= scaleY; }
    std::pair<float, float> getBoxPosition() const { return { boxX, boxY }; }
    std::pair<float, float> getBoxSize() const { return { boxWidth, boxHeight }; }

    // Playback control: thread-safe on their own.
    void setLoop(bool value) { loop = value; }
    bool getLoop() const { return loop; }
    void setPaused(bool value);
    bool isPaused() const { return paused; }
    const std::string& getFilePath() const { return filePath; }

private:
    void decodeLoop();
    void stop();
    bool presentAt(double ptsSeconds); // blocks until the frame is due; false if stop was requested

    const int id;
    const std::string filePath;

    // Layout (guarded by the manager mutex)
    float boxX = 0.0f, boxY = 0.0f;
    float boxWidth = 320.0f, boxHeight = 180.0f;
    int zIndex = 0;

    // Playback control
    std::atomic<bool> loop{true};
    std::atomic<bool> paused{false};
    std::atomic<bool> stopRequested{false};
    std::mutex ctrlMutex;
    std::condition_variable ctrlCv;

    // Playback clock: "anchorPts was/is due at anchorTime". Decode thread only.
    bool anchorValid = false;
    std::chrono::steady_clock::time_point anchorTime;
    double anchorPts = 0.0;

    // Frame hand-off decode thread -> GL thread
    std::mutex frameMutex;
    std::vector<uint8_t> pending;   // newest decoded RGBA frame
    int pendingW = 0, pendingH = 0;
    bool hasNewFrame = false;

    // GL thread only
    std::vector<uint8_t> uploadBuf;
    GLuint texture = 0;
    int texW = 0, texH = 0;

    std::thread worker;
};
