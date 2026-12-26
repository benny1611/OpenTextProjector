#include "UploadTypes.h"
#include <chrono>

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
#include <libavutil/dict.h>
}

namespace {

constexpr int kMaxWidth = 7680;   // 8K
constexpr int kMaxHeight = 4320;
constexpr int kMaxPacketsToTry = 2000;
const auto kTimeLimit = std::chrono::seconds(15);

// Stops FFmpeg when a damaged or malicious file keeps the checker busy for too long
struct Deadline {
    std::chrono::steady_clock::time_point end;
};

int interruptCallback(void* opaque) {
    return std::chrono::steady_clock::now() > static_cast<Deadline*>(opaque)->end ? 1 : 0;
}

struct Probe {
    AVFormatContext* format = nullptr;
    AVCodecContext* codec = nullptr;
    AVPacket* packet = nullptr;
    AVFrame* frame = nullptr;
    ~Probe() {
        av_frame_free(&frame);
        av_packet_free(&packet);
        avcodec_free_context(&codec);
        avformat_close_input(&format);
    }
};

std::string friendlyContainerName(const std::string& demuxerNames);

bool listContains(const std::string& commaList, const std::string& item) {
    size_t start = 0;
    while (start <= commaList.size()) {
        size_t end = commaList.find(',', start);
        if (end == std::string::npos) end = commaList.size();
        if (commaList.compare(start, end - start, item) == 0) return true;
        start = end + 1;
    }
    return false;
}

// The container FFmpeg found must fit the extension (an .mp4 must really be an MP4/MOV file, ...)
bool containerMatchesExtension(const std::string& demuxerNames, const std::string& extension) {
    if (extension == "mp4" || extension == "m4v" || extension == "mov") return listContains(demuxerNames, "mov");
    if (extension == "mkv" || extension == "webm") return listContains(demuxerNames, "matroska");
    if (extension == "avi") return listContains(demuxerNames, "avi");
    return false;
}

std::string friendlyContainerName(const std::string& demuxerNames) {
    if (listContains(demuxerNames, "mov")) return "MP4/MOV";
    if (listContains(demuxerNames, "matroska")) return "MKV/WebM";
    if (listContains(demuxerNames, "avi")) return "AVI";
    return demuxerNames;
}

ValidationResult validateVideo(const std::filesystem::path& file, const std::string& extension) {
    Probe probe;
    Deadline deadline{ std::chrono::steady_clock::now() + kTimeLimit };

    probe.format = avformat_alloc_context();
    if (!probe.format) return ValidationResult::failure("Out of memory");
    probe.format->interrupt_callback.callback = interruptCallback;
    probe.format->interrupt_callback.opaque = &deadline;

    // Only these 3 container families may even be tried. This keeps FFmpeg's many other demuxers
    // (playlists, scripts that reference other files, images, ...) away from uploaded data.
    // Only local files (no network) and a limited amount of data to analyze.
    AVDictionary* options = nullptr;
    av_dict_set(&options, "format_whitelist", "mov,matroska,avi", 0);
    av_dict_set(&options, "protocol_whitelist", "file", 0);
    av_dict_set(&options, "probesize", "10000000", 0);
    av_dict_set(&options, "analyzeduration", "5000000", 0);
    const int openResult = avformat_open_input(&probe.format, file.string().c_str(), nullptr, &options);
    av_dict_free(&options);
    if (openResult < 0) {
        return ValidationResult::failure("The file is not a supported video (MP4, MOV, MKV, WebM or AVI)");
    }

    if (!containerMatchesExtension(probe.format->iformat->name, extension)) {
        return ValidationResult::failure("The content of the file does not match its extension \"." + extension +
                                         "\" (it is an " + friendlyContainerName(probe.format->iformat->name) + " file)");
    }

    if (avformat_find_stream_info(probe.format, nullptr) < 0) {
        return ValidationResult::failure("The video streams could not be analyzed: the file is damaged");
    }

    const AVCodec* decoder = nullptr;
    const int streamIndex = av_find_best_stream(probe.format, AVMEDIA_TYPE_VIDEO, -1, -1, &decoder, 0);
    if (streamIndex < 0 || !decoder) {
        return ValidationResult::failure("The file contains no video stream that can be played");
    }
    AVStream* stream = probe.format->streams[streamIndex];
    if (stream->disposition & AV_DISPOSITION_ATTACHED_PIC) {
        return ValidationResult::failure("The file only contains a cover picture, not a video");
    }

    const AVCodecParameters* parameters = stream->codecpar;
    if (parameters->width <= 0 || parameters->height <= 0) {
        return ValidationResult::failure("The video has no valid size");
    }
    if (parameters->width > kMaxWidth || parameters->height > kMaxHeight) {
        return ValidationResult::failure("The video is larger than 8K (" + std::to_string(kMaxWidth) + "x" +
                                         std::to_string(kMaxHeight) + ")");
    }

    // Really decode the first frame: this proves that the data is a video and not just a valid header
    probe.codec = avcodec_alloc_context3(decoder);
    probe.packet = av_packet_alloc();
    probe.frame = av_frame_alloc();
    if (!probe.codec || !probe.packet || !probe.frame) return ValidationResult::failure("Out of memory");
    if (avcodec_parameters_to_context(probe.codec, parameters) < 0 || avcodec_open2(probe.codec, decoder, nullptr) < 0) {
        return ValidationResult::failure(std::string("The video codec \"") + decoder->name + "\" cannot be decoded");
    }

    bool gotFrame = false;
    int packetsRead = 0;
    while (!gotFrame && packetsRead < kMaxPacketsToTry && av_read_frame(probe.format, probe.packet) >= 0) {
        ++packetsRead;
        if (probe.packet->stream_index == streamIndex && avcodec_send_packet(probe.codec, probe.packet) >= 0) {
            gotFrame = avcodec_receive_frame(probe.codec, probe.frame) >= 0;
        }
        av_packet_unref(probe.packet);
    }
    if (!gotFrame) {
        avcodec_send_packet(probe.codec, nullptr); // end of stream: ask for frames still inside the decoder
        gotFrame = avcodec_receive_frame(probe.codec, probe.frame) >= 0;
    }
    if (!gotFrame) {
        return ValidationResult::failure("No picture could be decoded: the file is damaged or not a real video");
    }

    return ValidationResult::success(std::string("Video: ") + decoder->name + ", " + std::to_string(parameters->width) +
                                     "x" + std::to_string(parameters->height));
}

} // namespace

UploadType makeVideoUploadType(uint64_t maxBytes) {
    UploadType type;
    type.name = "videos";
    type.directory = "resources/videos";
    type.maxBytes = maxBytes;
    type.extensions = { "mp4", "m4v", "mov", "mkv", "webm", "avi" };
    type.mimeTypes = { { "mp4", "video/mp4" }, { "m4v", "video/x-m4v" }, { "mov", "video/quicktime" },
                       { "mkv", "video/x-matroska" }, { "webm", "video/webm" }, { "avi", "video/x-msvideo" } };
    type.validate = validateVideo;
    return type;
}
