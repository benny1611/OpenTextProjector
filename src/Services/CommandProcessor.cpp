#include "CommandProcessor.h"
#include <Poco/JSON/Array.h>
#include <Poco/Base64Decoder.h>
#include <Poco/StreamCopier.h>
#include <Poco/Exception.h>
#include <Poco/Dynamic/Var.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <iostream>
#include <sstream>

CommandProcessor::CommandProcessor(std::shared_ptr<ThreadSafeQueue<Command>> commandQueue, std::shared_ptr<DIContainer> diContainer)
    : _commandQueue(commandQueue), _diContainer(diContainer), _isRunning(false), _logger(Poco::Logger::get("CommandProcessor")) {
}

CommandProcessor::~CommandProcessor() {
    stop();
}

void CommandProcessor::start() {
    if (_isRunning) return;
    _isRunning = true;
    _workerThread = std::thread(&CommandProcessor::processLoop, this);
    _logger.information("Background processing thread started.");
}

void CommandProcessor::stop() {
    if (!_isRunning) return;
    _isRunning = false;

    // Push an empty dummy command to wake up the condition variable so it can exit
    Command wakeUp;
    wakeUp.senderId = "SYSTEM";
    wakeUp.payload = new Poco::JSON::Object();
    _commandQueue->push(wakeUp);

    if (_workerThread.joinable()) {
        _workerThread.join();
    }
    _logger.information("Background processing thread stopped.");
}

void CommandProcessor::processLoop() {
    while (_isRunning) {
        Command cmd;
        _commandQueue->wait_and_pop(cmd);

        if (!_isRunning || cmd.senderId == "SYSTEM") {
            break;
        }

        applyCommand(cmd);
    }
}

void CommandProcessor::applyCommand(const Command& cmd) {
    if (!cmd.event.empty()) {
        handleInternalEvent(cmd);
        return;
    }

    auto data = cmd.payload;
    if (!data) return;

    _errors.clear();
    _changedTexts.clear();
    _changedVideos.clear();
    _removedTexts.clear();
    _removedVideos.clear();
    _monitorSwitched = false;
    _reply = new Poco::JSON::Object();
    copyRequestId(data);

    if (!allManagersPresent()) {
        finishCommand(cmd);
        return;
    }

    bool handled = false;

    // Monitor first: a command that switches the monitor and also creates or moves items
    // then uses the coordinates of the new screen.
    if (data->has("monitor")) {
        _logger.debug("Handling monitor");
        handled = true;
        handleMonitor(data);
    }

    if (data->has("text")) {
        _logger.debug("Handling text");
        handled = true;
        handleText(data);
    }

    if (data->has("video")) {
        _logger.debug("Handling video");
        handled = true;
        handleVideo(data);
    }

    if (data->has("state")) {
        handled = true;
        handleState(data);
    }

    if (!handled) {
        reportError("Unknown command: expected a \"monitor\", \"text\", \"video\" or \"state\" object");
    }

    finishCommand(cmd);
    broadcastChanges(cmd); // after the reply, so the sender sees its own answer first
}

// Logs the error and remembers it so it can be sent back to the client in the reply
void CommandProcessor::reportError(const std::string& message) {
    _logger.error(message);
    _errors.push_back(message);
}

// A client can send an optional "request_id" (string or number). It is echoed back in the reply,
// so the client can match replies to the commands it sent.
void CommandProcessor::copyRequestId(Poco::JSON::Object::Ptr data) {
    if (!data->has("request_id")) return;
    Poco::Dynamic::Var value = data->get("request_id");
    if (value.isString() || value.isNumeric()) {
        _reply->set("request_id", value);
    }
}

// Every command gets exactly one reply: {"request_id"?, "ok", "text"?, "video"?, "errors"?}
void CommandProcessor::finishCommand(const Command& cmd) {
    _reply->set("ok", _errors.empty());
    if (!_errors.empty()) {
        Poco::JSON::Array::Ptr errors = new Poco::JSON::Array;
        for (const auto& message : _errors) {
            errors->add(message);
        }
        _reply->set("errors", errors);
    }

    if (!cmd.reply) return;
    try {
        std::ostringstream out;
        _reply->stringify(out);
        cmd.reply(out.str());
    } catch (const std::exception& e) {
        _logger.warning(std::string("Could not send the reply: ") + e.what());
    }
}

template<typename T> bool CommandProcessor::ensureManager(std::shared_ptr<T>& slot, const char* name) {
    if (slot != nullptr) return true;
    try {
        slot = _diContainer->resolve<T>();
        return slot != nullptr;
    }
    catch (const std::exception&) {
        reportError(std::string("Could not find the ") + name);
        return false;
    }
}

bool CommandProcessor::allManagersPresent() {
    bool result = true;
    result = ensureManager(_textManager, "text manager") && result;
    result = ensureManager(_videoManager, "video manager") && result;
    result = ensureManager(_monitorManager, "monitor manager") && result;
    return result;
}

bool CommandProcessor::isRemoveRequested(Poco::JSON::Object::Ptr object) {
    std::optional<bool> remove = tryToGet<bool>(object, "remove");
    return remove.has_value() && remove.value();
}

// ---------------------------------------------------------------------------------------------
// Text
// ---------------------------------------------------------------------------------------------

void CommandProcessor::handleText(Poco::JSON::Object::Ptr data) {
    Poco::JSON::Object::Ptr textObject;
    try {
        textObject = data->getObject("text");
    } catch (const Poco::Exception& e) {
        reportError("Could not parse the text object");
        return;
    }
    if (!textObject) {
        reportError("The text value must be a JSON object");
        return;
    }

    // Removal needs an existing id and ends the command
    if (isRemoveRequested(textObject)) {
        std::optional<int> removeId = tryToGet<int>(textObject, "id");
        if (removeId.has_value() && _textManager->hasId(removeId.value())) {
            _textManager->removeTextBox(removeId.value());
            _removedTexts.push_back(removeId.value());
            Poco::JSON::Object::Ptr info = new Poco::JSON::Object;
            info->set("id", removeId.value());
            info->set("removed", true);
            _reply->set("text", info);
        } else {
            reportError("Cannot remove text box: an existing text id is required");
        }
        return;
    }

    std::optional<int> idOptional = resolveTextId(textObject);
    if (!idOptional.has_value()) {
        reportError("Couldn't get or create the ID");
        return;
    }
    int id = idOptional.value();
    bool created = !textObject->has("id");
    noteChanged(_changedTexts, id, created);

    Poco::JSON::Object::Ptr textInfo = new Poco::JSON::Object;
    textInfo->set("id", id);
    textInfo->set("created", created);
    _reply->set("text", textInfo);

    if (textObject->has("text")) {
        std::optional<std::string> base64StringOptional = tryToGet<std::string>(textObject, "text");
        if (base64StringOptional.has_value()) {
            try {
                std::string base64String = base64StringOptional.value();
                std::istringstream inStream(base64String);
                Poco::Base64Decoder decoder(inStream);
                std::ostringstream outStream;
                Poco::StreamCopier::copyStream(decoder, outStream);
                std::string utf8String = outStream.str();

                _textManager->setText(id, utf8String);
            } catch (const Poco::Exception& e) {
                reportError("POCO Exception: " + e.displayText());
            } catch (const std::exception& e) {
                reportError(std::string("Standard exception: ") + e.what());
            }
        }
    }

    if (!created && textObject->has("box_position")) {
        float x, y;
        bool isBoxPositionResolved = resolveBoxPosition(textObject, x, y);
        if (isBoxPositionResolved) {
            _textManager->setBoxPosition(id, x, y);
        } else {
            reportError("Could not resolve the box position");
        }
    }

    if (!created && textObject->has("box_size")) {
        float width, height;
        bool isBoxSizeResolved = resolveBoxSize(textObject, width, height);
        if (isBoxSizeResolved) {
            _textManager->setBoxSize(id, width, height);
        } else {
            reportError("Could not resolve the box size");
        }
    }

    if (textObject->has("font_size")) {
        std::optional<double> fontSizeOptional = tryToGet<double>(textObject, "font_size");
        if (fontSizeOptional.has_value() && fontSizeOptional.value() > 0.0) {
            _textManager->setFontSize(id, static_cast<float>(fontSizeOptional.value()));
        } else {
            reportError("font_size must be a number greater than 0");
        }
    }

    if (textObject->has("font_color")) {
        try {
            Poco::JSON::Array::Ptr colorArray = textObject->getArray("font_color");
            if (colorArray && colorArray->size() >= 4) {
                double r = colorArray->getElement<double>(0);
                double g = colorArray->getElement<double>(1);
                double b = colorArray->getElement<double>(2);
                double a = colorArray->getElement<double>(3);

                _textManager->setFontColor(id, static_cast<float>(r), static_cast<float>(g),
                                           static_cast<float>(b), static_cast<float>(a));
            } else {
                reportError("font_color must be an array of 4 numbers: r, g, b, a");
            }
        }
        catch (const Poco::Exception& e) {
            reportError("Failed to parse color array: " + e.displayText());
        }
    }

    if (textObject->has("debug")) {
        std::optional<bool> debugOptional = tryToGet<bool>(textObject, "debug");
        if (debugOptional.has_value()) {
            _textManager->setDebugMode(id, debugOptional.value());
        }
    }

    if (textObject->has("font")) {
        std::optional<std::string> fontNameOptional = tryToGet<std::string>(textObject, "font");
        if (fontNameOptional.has_value()) {
            std::string fontName = fontNameOptional.value();
            _textManager->setFont(id, fontName);
        } else {
            reportError("Could not find font name. Make sure it is a string and has no file ending");
        }
    }

    if (textObject->has("alignment")) {
        std::optional<std::string> alignmentOptional = tryToGet<std::string>(textObject, "alignment");
        if (alignmentOptional.has_value()) {
            std::string value = alignmentOptional.value();
            std::transform(value.begin(), value.end(), value.begin(),
                [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (value == "left") {
                _textManager->setAlignment(id, TextAlignment::Left);
            } else if (value == "center") {
                _textManager->setAlignment(id, TextAlignment::Center);
            } else if (value == "right") {
                _textManager->setAlignment(id, TextAlignment::Right);
            } else {
                reportError("alignment must be one of: left, center, right");
            }
        } else {
            reportError("alignment must be a string: left, center or right");
        }
    }

    if (textObject->has("line_spacing")) {
        std::optional<double> spacingOptional = tryToGet<double>(textObject, "line_spacing");
        if (spacingOptional.has_value() && spacingOptional.value() > 0.0) {
            _textManager->setLineSpacing(id, static_cast<float>(spacingOptional.value()));
        } else {
            reportError("line_spacing must be a number greater than 0");
        }
    }

    if (textObject->has("word_wrap")) {
        std::optional<bool> wrapOptional = tryToGet<bool>(textObject, "word_wrap");
        if (wrapOptional.has_value()) {
            _textManager->setWordWrap(id, wrapOptional.value());
        } else {
            reportError("word_wrap must be true or false");
        }
    }

    if (textObject->has("z_index")) {
        std::optional<int> zIndexOptional = tryToGet<int>(textObject, "z_index");
        if (zIndexOptional.has_value()) {
            int zIndex = zIndexOptional.value();
            if (zIndex >= 0) {
                _textManager->setZIndex(id, zIndex);
            } else {
                reportError("zIndex must be positive");
            }
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Monitor
// ---------------------------------------------------------------------------------------------

namespace {
    Poco::JSON::Object::Ptr monitorToJson(const MonitorInfo& monitor, bool active) {
        Poco::JSON::Object::Ptr json = new Poco::JSON::Object;
        json->set("id", monitor.id);
        json->set("name", monitor.name);
        json->set("width", monitor.width);
        json->set("height", monitor.height);
        if (monitor.refreshRate > 0) {
            json->set("refresh_rate", monitor.refreshRate);
        }
        json->set("x", monitor.xpos);
        json->set("y", monitor.ypos);
        json->set("active", active);
        return json;
    }
}

void CommandProcessor::handleMonitor(Poco::JSON::Object::Ptr data) {
    Poco::JSON::Object::Ptr monitorObject;
    try {
        monitorObject = data->getObject("monitor");
    } catch (const Poco::Exception&) {
        reportError("Could not parse the monitor object");
        return;
    }
    if (!monitorObject) {
        reportError("The monitor value must be a JSON object");
        return;
    }
    if (!monitorObject->has("id") && !monitorObject->has("list")) {
        reportError("monitor needs an \"id\" (to switch) and/or \"list\": true (to get the monitors)");
        return;
    }

    // Switch first, so a list in the same command already shows the new active monitor
    if (monitorObject->has("id")) {
        std::optional<int> idOptional = tryToGet<int>(monitorObject, "id");
        if (!idOptional.has_value()) {
            reportError("monitor id must be an integer");
        } else if (const int previousMonitorId = _monitorManager->getActiveMonitor().id;
                   !_monitorManager->setActiveMonitorById(idOptional.value())) {
            reportError("No monitor with id " + std::to_string(idOptional.value()) +
                        ". Send {\"monitor\": {\"list\": true}} to get the available monitors");
        } else {
            // The items were already rescaled for the new screen by the MonitorManager callback.
            // The output window itself is moved by the main loop within a frame.
            if (_monitorManager->getActiveMonitor().id != previousMonitorId) _monitorSwitched = true;
            _reply->set("monitor", monitorToJson(_monitorManager->getActiveMonitor(), true));
        }
    }

    if (monitorObject->has("list")) {
        std::optional<bool> listOptional = tryToGet<bool>(monitorObject, "list");
        if (!listOptional.has_value()) {
            reportError("list must be true or false");
        } else if (listOptional.value()) {
            MonitorInfo active = _monitorManager->getActiveMonitor();
            Poco::JSON::Array::Ptr monitors = new Poco::JSON::Array;
            for (const auto& monitor : _monitorManager->getMonitors()) {
                monitors->add(monitorToJson(monitor, monitor.id == active.id));
            }
            _reply->set("monitors", monitors);
        }
    }
}

// ---------------------------------------------------------------------------------------------
// State and change events
// ---------------------------------------------------------------------------------------------

// Everything a client needs to draw its UI: the active monitor, all monitors, all text boxes and all videos
Poco::JSON::Object::Ptr CommandProcessor::buildState() {
    Poco::JSON::Object::Ptr state = new Poco::JSON::Object;
    MonitorInfo active = _monitorManager->getActiveMonitor();
    Poco::JSON::Array::Ptr monitors = new Poco::JSON::Array;
    for (const auto& monitor : _monitorManager->getMonitors()) {
        monitors->add(monitorToJson(monitor, monitor.id == active.id));
    }
    state->set("monitor", monitorToJson(active, true));
    state->set("monitors", monitors);
    state->set("texts", _textManager->describeAll());
    state->set("videos", _videoManager->describeAll());
    return state;
}

// {"state": true}: a client that has just connected asks for everything that is on screen right now
void CommandProcessor::handleState(Poco::JSON::Object::Ptr data) {
    std::optional<bool> wanted = tryToGet<bool>(data, "state");
    if (!wanted.has_value()) {
        reportError("state must be true");
    } else if (wanted.value()) {
        _reply->set("state", buildState());
    }
}

void CommandProcessor::noteChanged(std::vector<ChangedItem>& list, int id, bool created) {
    for (auto& item : list) {
        if (item.id == id) {
            item.created = item.created || created;
            return;
        }
    }
    list.push_back({ id, created });
}

void CommandProcessor::broadcast(Poco::JSON::Object::Ptr event, int exceptConnectionId) {
    if (!_hub) {
        try {
            _hub = _diContainer->resolve<ClientHub>();
        } catch (const std::exception&) {
            return; // no hub registered: nobody to tell
        }
    }
    try {
        _hub->broadcast(*event, exceptConnectionId);
    } catch (const std::exception& e) {
        _logger.warning(std::string("Could not send an event: ") + e.what());
    }
}

// Tells the other clients what the command that was just applied has changed. The sender is skipped, it has the reply.
void CommandProcessor::broadcastChanges(const Command& cmd) {
    if (_monitorSwitched) {
        // The items were rescaled for the new screen, so send everything
        Poco::JSON::Object::Ptr event = ClientHub::makeEvent("monitor_changed", cmd.senderId);
        Poco::JSON::Object::Ptr state = buildState();
        for (const char* key : { "monitor", "monitors", "texts", "videos" }) event->set(key, state->get(key));
        broadcast(event, cmd.connectionId);
        return;
    }

    for (int id : _removedTexts) {
        Poco::JSON::Object::Ptr event = ClientHub::makeEvent("text_removed", cmd.senderId);
        event->set("id", id);
        broadcast(event, cmd.connectionId);
    }
    for (const auto& item : _changedTexts) {
        Poco::JSON::Object::Ptr description = _textManager->describe(item.id);
        if (!description) continue;
        Poco::JSON::Object::Ptr event = ClientHub::makeEvent("text_updated", cmd.senderId);
        event->set("created", item.created);
        event->set("text", description);
        broadcast(event, cmd.connectionId);
    }
    for (int id : _removedVideos) {
        Poco::JSON::Object::Ptr event = ClientHub::makeEvent("video_removed", cmd.senderId);
        event->set("id", id);
        broadcast(event, cmd.connectionId);
    }
    for (const auto& item : _changedVideos) {
        Poco::JSON::Object::Ptr description = _videoManager->describe(item.id);
        if (!description) continue;
        Poco::JSON::Object::Ptr event = ClientHub::makeEvent("video_updated", cmd.senderId);
        event->set("created", item.created);
        event->set("video", description);
        broadcast(event, cmd.connectionId);
    }
}

// Commands made by the program itself
void CommandProcessor::handleInternalEvent(const Command& cmd) {
    _errors.clear();
    if (!allManagersPresent()) return;

    if (cmd.event == "monitors_changed") {
        // A monitor was plugged or unplugged. If it was the active one, the items were already rescaled.
        Poco::JSON::Object::Ptr event = ClientHub::makeEvent("monitors_changed");
        Poco::JSON::Object::Ptr state = buildState();
        for (const char* key : { "monitor", "monitors", "texts", "videos" }) event->set(key, state->get(key));
        broadcast(event, 0);
    }
}

// ---------------------------------------------------------------------------------------------
// Video
// ---------------------------------------------------------------------------------------------

void CommandProcessor::handleVideo(Poco::JSON::Object::Ptr data) {
    Poco::JSON::Object::Ptr videoObject;
    try {
        videoObject = data->getObject("video");
    } catch (const Poco::Exception& e) {
        reportError("Could not parse the video object");
        return;
    }
    if (!videoObject) {
        reportError("The video value must be a JSON object");
        return;
    }

    if (isRemoveRequested(videoObject)) {
        std::optional<int> removeId = tryToGet<int>(videoObject, "id");
        if (removeId.has_value() && _videoManager->hasId(removeId.value())) {
            _videoManager->removeVideo(removeId.value());
            _removedVideos.push_back(removeId.value());
            Poco::JSON::Object::Ptr info = new Poco::JSON::Object;
            info->set("id", removeId.value());
            info->set("removed", true);
            _reply->set("video", info);
        } else {
            reportError("Cannot remove video: an existing video id is required");
        }
        return;
    }

    std::optional<int> idOptional = resolveVideoId(videoObject);
    if (!idOptional.has_value()) {
        reportError("Couldn't get or create the video ID");
        return;
    }
    int id = idOptional.value();
    bool created = !videoObject->has("id");
    noteChanged(_changedVideos, id, created);

    Poco::JSON::Object::Ptr videoInfo = new Poco::JSON::Object;
    videoInfo->set("id", id);
    videoInfo->set("created", created);
    _reply->set("video", videoInfo);

    if (!created && videoObject->has("box_position")) {
        float x, y;
        if (resolveBoxPosition(videoObject, x, y)) {
            _videoManager->setBoxPosition(id, x, y);
        } else {
            reportError("Could not resolve the box position");
        }
    }

    if (!created && videoObject->has("box_size")) {
        float width, height;
        if (resolveBoxSize(videoObject, width, height)) {
            _videoManager->setBoxSize(id, width, height);
        } else {
            reportError("Could not resolve the box size");
        }
    }

    if (videoObject->has("z_index")) {
        std::optional<int> zIndexOptional = tryToGet<int>(videoObject, "z_index");
        if (zIndexOptional.has_value() && zIndexOptional.value() >= 0) {
            _videoManager->setZIndex(id, zIndexOptional.value());
        } else {
            reportError("z_index must be an integer >= 0");
        }
    }

    if (videoObject->has("loop")) {
        std::optional<bool> loopOptional = tryToGet<bool>(videoObject, "loop");
        if (loopOptional.has_value()) {
            _videoManager->setLoop(id, loopOptional.value());
        } else {
            reportError("loop must be true or false");
        }
    }

    if (videoObject->has("paused")) {
        std::optional<bool> pausedOptional = tryToGet<bool>(videoObject, "paused");
        if (pausedOptional.has_value()) {
            _videoManager->setPaused(id, pausedOptional.value());
        } else {
            reportError("paused must be true or false");
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------------------------

template<typename T> std::optional<T> CommandProcessor::tryToGet(Poco::JSON::Object::Ptr object, const std::string& key) {
    if (!object || !object->has(key))
        return std::nullopt;

    try {
        return object->getValue<T>(key);
    } catch (const Poco::Exception&) {
        return std::nullopt;
    }
}

std::optional<int> CommandProcessor::resolveTextId(Poco::JSON::Object::Ptr textObject) {
    int id;
    if (textObject->has("id")) {
        std::optional<int> idOptional = tryToGet<int>(textObject, "id");
        if (idOptional.has_value()) {
            id = idOptional.value();
            if (!_textManager->hasId(id)) {
                reportError("id value does not exist");
                return std::nullopt;
            }
            _logger.debug("Hanlding id: %d", id);
            return std::optional<int>(id);
        }
        else {
            reportError("id value could not be parsed");
            return std::nullopt;
        }
    }
    else {
        _logger.debug("Creating new text box");
        // check given coordinates
        float x, y;
        bool isBoxPositionResolved = resolveBoxPosition(textObject, x, y);
        if (!isBoxPositionResolved) {
            reportError("No id given and box position not found");
            return std::nullopt;
        }

        // check the given box size
        float width, height;
        bool isBoxSizeResolved = resolveBoxSize(textObject, width, height);
        if (!isBoxSizeResolved) {
            reportError("No id given and box size not found");
            return std::nullopt;
        }

        id = _textManager->createTextBox(x, y, width, height);
        return std::optional<int>(id);
    }
}

std::optional<int> CommandProcessor::resolveVideoId(Poco::JSON::Object::Ptr videoObject) {
    if (videoObject->has("id")) {
        std::optional<int> idOptional = tryToGet<int>(videoObject, "id");
        if (!idOptional.has_value()) {
            reportError("video id value could not be parsed");
            return std::nullopt;
        }
        if (!_videoManager->hasId(idOptional.value())) {
            reportError("video id value does not exist");
            return std::nullopt;
        }
        return idOptional;
    }

    _logger.debug("Creating new video");
    std::optional<std::string> fileOptional = tryToGet<std::string>(videoObject, "file");
    if (!fileOptional.has_value() || fileOptional.value().empty()) {
        reportError("No id given and no video file name found");
        return std::nullopt;
    }

    float x, y;
    if (!resolveBoxPosition(videoObject, x, y)) {
        reportError("No id given and box position not found");
        return std::nullopt;
    }

    float width, height;
    if (!resolveBoxSize(videoObject, width, height)) {
        reportError("No id given and box size not found");
        return std::nullopt;
    }

    int id = _videoManager->createVideo(fileOptional.value(), x, y, width, height);
    if (id < 0) {
        reportError("Could not create the video: \"" + fileOptional.value() +
                    "\" must be a plain file name of an existing file in resources/videos/");
        return std::nullopt;
    }
    return std::optional<int>(id);
}

bool CommandProcessor::resolveBoxPosition(Poco::JSON::Object::Ptr object, float& x, float& y) {
    if (object->has("box_position")) {
        try {
            Poco::JSON::Array::Ptr boxPositionArray = object->getArray("box_position");
            if (!boxPositionArray || boxPositionArray->size() != 2) {
                reportError("box position array must have exactly 2 elements: x and y");
                return false;
            }
            x = boxPositionArray->getElement<float>(0);
            y = boxPositionArray->getElement<float>(1);
            if (!std::isfinite(x) || !std::isfinite(y)) {
                reportError("box position values must be finite numbers");
                return false;
            }
            return true;
        } catch (const Poco::Exception& e) {
            reportError("Error while pasing the box position array: " + e.message());
            return false;
        }
    } else {
        reportError("Box position not found");
        return false;
    }
}

bool CommandProcessor::resolveBoxSize(Poco::JSON::Object::Ptr object, float& width, float& height) {
    if (object->has("box_size")) {
        try {
            Poco::JSON::Array::Ptr boxSizeArray = object->getArray("box_size");
            if (!boxSizeArray || boxSizeArray->size() != 2) {
                reportError("box size must have exactly 2 elements: width and height");
                return false;
            }
            width = boxSizeArray->getElement<float>(0);
            height = boxSizeArray->getElement<float>(1);
            if (!std::isfinite(width) || !std::isfinite(height) || width <= 0.0f || height <= 0.0f) {
                reportError("box size values must be finite numbers greater than 0");
                return false;
            }
            return true;
        }
        catch (const Poco::Exception& e) {
            reportError("Error while parsing the box size: " + e.message());
            return false;
        }
    }
    else {
        reportError("Box size not found");
        return false;
    }
}
