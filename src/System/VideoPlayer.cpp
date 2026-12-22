#include "VideoPlayer.h"
#include <Poco/Logger.h>
#include <algorithm>
#include <chrono>

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
#include <libavutil/avutil.h>
#include <libavutil/dict.h>
#include <libavutil/rational.h>
}

VideoPlayer::VideoPlayer(int id, std::string filePath) : id(id), filePath(std::move(filePath)) {}

VideoPlayer::~VideoPlayer() {
    stop();
    if (texture) {
        glDeleteTextures(1, &texture);
        texture = 0;
    }
}

void VideoPlayer::start() {
    worker = std::thread(&VideoPlayer::decodeLoop, this);
}

void VideoPlayer::stop() {
    {
        std::lock_guard<std::mutex> lock(ctrlMutex);
        stopRequested = true;
    }
    ctrlCv.notify_all();
    if (worker.joinable()) worker.join();
}

void VideoPlayer::setPaused(bool value) {
    {
        std::lock_guard<std::mutex> lock(ctrlMutex);
        paused = value;
    }
    ctrlCv.notify_all();
}

// ---------------------------------------------------------------------------------------------
// Decode thread
// ---------------------------------------------------------------------------------------------

bool VideoPlayer::presentAt(double pts) {
    using clock = std::chrono::steady_clock;
    for (;;) {
        std::unique_lock<std::mutex> lock(ctrlMutex);
        if (stopRequested) return false;

        if (paused) {
            ctrlCv.wait(lock, [&] { return stopRequested.load() || !paused.load(); });
            anchorValid = false; // re-anchor after a pause so playback doesn't fast-forward
            continue;
        }

        const auto now = clock::now();
        if (!anchorValid) {
            anchorValid = true;
            anchorTime = now;
            anchorPts = pts;
            return true;
        }

        const auto target = anchorTime + std::chrono::duration_cast<clock::duration>(
            std::chrono::duration<double>(pts - anchorPts));

        if (target <= now) {
            // Very late (slow decode, stalled thread): re-anchor instead of rushing through frames
            if (now - target > std::chrono::milliseconds(500)) {
                anchorTime = now;
                anchorPts = pts;
            }
            return true;
        }

        ctrlCv.wait_until(lock, target, [&] { return stopRequested.load() || paused.load(); });
        // Loop again: re-check stop / pause / remaining time
    }
}

void VideoPlayer::decodeLoop() {
    Poco::Logger& logger = Poco::Logger::get("VideoPlayer");
    anchorValid = false;

    AVFormatContext* fmt = nullptr;
    AVCodecContext* codecCtx = nullptr;
    SwsContext* sws = nullptr;
    AVPacket* packet = av_packet_alloc();
    AVFrame* frame = av_frame_alloc();
    std::vector<uint8_t> rgba;

    auto cleanup = [&]() {
        sws_freeContext(sws);
        av_frame_free(&frame);
        av_packet_free(&packet);
        avcodec_free_context(&codecCtx);
        avformat_close_input(&fmt);
    };

    // Only local files: never let FFmpeg follow http/concat/etc. protocols from a user-supplied name
    AVDictionary* opts = nullptr;
    av_dict_set(&opts, "protocol_whitelist", "file", 0);
    int ret = avformat_open_input(&fmt, filePath.c_str(), nullptr, &opts);
    av_dict_free(&opts);
    if (ret < 0) {
        logger.error("@" + std::to_string(id) + ": could not open video: " + filePath);
        cleanup();
        return;
    }
    if (avformat_find_stream_info(fmt, nullptr) < 0) {
        logger.error("@" + std::to_string(id) + ": no stream info in: " + filePath);
        cleanup();
        return;
    }

    const AVCodec* codec = nullptr;
    const int streamIdx = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
    if (streamIdx < 0 || !codec) {
        logger.error("@" + std::to_string(id) + ": no video stream in: " + filePath);
        cleanup();
        return;
    }

    AVStream* stream = fmt->streams[streamIdx];
    codecCtx = avcodec_alloc_context3(codec);
    if (!codecCtx
        || avcodec_parameters_to_context(codecCtx, stream->codecpar) < 0) {
        logger.error("@" + std::to_string(id) + ": could not set up decoder");
        cleanup();
        return;
    }
    codecCtx->thread_count = 0; // let FFmpeg pick
    if (avcodec_open2(codecCtx, codec, nullptr) < 0) {
        logger.error("@" + std::to_string(id) + ": could not open decoder");
        cleanup();
        return;
    }

    const double timeBase = av_q2d(stream->time_base);
    const double fallbackDuration = (stream->avg_frame_rate.num > 0 && stream->avg_frame_rate.den > 0)
        ? 1.0 / av_q2d(stream->avg_frame_rate) : 1.0 / 30.0;
    double lastPts = 0.0;
    int framesThisPass = 0;

    // Receives all frames the decoder currently has. Returns false if playback must stop.
    auto drainFrames = [&]() -> bool {
        for (;;) {
            const int r = avcodec_receive_frame(codecCtx, frame);
            if (r < 0) return true; // EAGAIN / EOF / decode error: nothing more for now

            const int w = frame->width;
            const int h = frame->height;

            double pts = (frame->best_effort_timestamp == AV_NOPTS_VALUE)
                ? lastPts + fallbackDuration
                : static_cast<double>(frame->best_effort_timestamp) * timeBase;
            lastPts = pts;

            sws = sws_getCachedContext(sws, w, h, static_cast<AVPixelFormat>(frame->format),
                                       w, h, AV_PIX_FMT_RGBA, SWS_BILINEAR, nullptr, nullptr, nullptr);
            if (sws && w > 0 && h > 0) {
                rgba.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
                uint8_t* dst[4] = { rgba.data(), nullptr, nullptr, nullptr };
                int dstStride[4] = { w * 4, 0, 0, 0 };
                sws_scale(sws, frame->data, frame->linesize, 0, h, dst, dstStride);
            }
            av_frame_unref(frame);
            if (!sws || w <= 0 || h <= 0) continue;

            // Convert first, then wait: the wait is only for the hand-over, so decode time isn't added to it
            if (!presentAt(pts)) return false;

            {
                std::lock_guard<std::mutex> lock(frameMutex);
                pending.swap(rgba); // rgba now holds the recycled older buffer
                pendingW = w;
                pendingH = h;
                hasNewFrame = true;
            }
            ++framesThisPass;
        }
    };

    bool keepGoing = true;
    while (keepGoing && !stopRequested) {
        const int r = av_read_frame(fmt, packet);
        if (r >= 0) {
            if (packet->stream_index == streamIdx && avcodec_send_packet(codecCtx, packet) >= 0) {
                keepGoing = drainFrames();
            }
            av_packet_unref(packet);
            continue;
        }

        // End of file (or read error): flush the decoder's remaining frames
        avcodec_send_packet(codecCtx, nullptr);
        keepGoing = drainFrames();
        if (!keepGoing || r != AVERROR_EOF || !loop || framesThisPass == 0) break;

        framesThisPass = 0;
        if (av_seek_frame(fmt, streamIdx, 0, AVSEEK_FLAG_BACKWARD) < 0) break;
        avcodec_flush_buffers(codecCtx);
        lastPts = 0.0;
        anchorValid = false;
    }

    cleanup();
    // Not looping: thread ends here, the last frame stays on screen.
}

// ---------------------------------------------------------------------------------------------
// GL thread
// ---------------------------------------------------------------------------------------------

void VideoPlayer::render() {
    // 1. Grab the newest decoded frame (if any) with minimal lock time
    bool needUpload = false;
    int w = 0, h = 0;
    {
        std::lock_guard<std::mutex> lock(frameMutex);
        if (hasNewFrame) {
            uploadBuf.swap(pending);
            w = pendingW; // dimensions are read in the same critical section as the swap
            h = pendingH;
            hasNewFrame = false;
            needUpload = true;
        }
    }

    // 2. Upload
    if (needUpload) {
        if (w > 0 && h > 0 && uploadBuf.size() >= static_cast<size_t>(w) * h * 4) {
            if (!texture) glGenTextures(1, &texture);
            glBindTexture(GL_TEXTURE_2D, texture);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            if (w != texW || h != texH) {
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, uploadBuf.data());
                texW = w;
                texH = h;
            }
            else {
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, uploadBuf.data());
            }
        }
    }

    if (!texture || texW <= 0 || texH <= 0 || boxWidth <= 0.0f || boxHeight <= 0.0f) return;

    // 3. Contain: largest rectangle with the video's aspect ratio that fits in the box, centered
    const float videoAspect = static_cast<float>(texW) / static_cast<float>(texH);
    const float boxAspect = boxWidth / boxHeight;
    float drawW, drawH;
    if (videoAspect > boxAspect) {
        drawW = boxWidth;
        drawH = boxWidth / videoAspect;
    }
    else {
        drawH = boxHeight;
        drawW = boxHeight * videoAspect;
    }
    const float x = boxX + (boxWidth - drawW) * 0.5f;
    const float y = boxY + (boxHeight - drawH) * 0.5f;

    glEnable(GL_TEXTURE_2D);
    glDisable(GL_BLEND);
    glColor4f(1.0f, 1.0f, 1.0f, 1.0f);
    glBindTexture(GL_TEXTURE_2D, texture);
    glBegin(GL_QUADS);
    glTexCoord2f(0.0f, 0.0f); glVertex2f(x, y);
    glTexCoord2f(1.0f, 0.0f); glVertex2f(x + drawW, y);
    glTexCoord2f(1.0f, 1.0f); glVertex2f(x + drawW, y + drawH);
    glTexCoord2f(0.0f, 1.0f); glVertex2f(x, y + drawH);
    glEnd();
    glBindTexture(GL_TEXTURE_2D, 0);
    glDisable(GL_TEXTURE_2D);
}
