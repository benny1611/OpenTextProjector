#pragma once
#include <thread>
#include <atomic>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <Poco/Logger.h>
#include <Poco/JSON/Object.h>
#include <Poco/JSON/Array.h>
#include "../Util/ThreadSafeQueue.h"
#include "../Models/Command.h"
#include "../Core/DIContainer.h"
#include "../System/TextManager.h"
#include "../System/VideoManager.h"
#include "../System/MonitorManager.h"

class CommandProcessor {
public:
    CommandProcessor(std::shared_ptr<ThreadSafeQueue<Command>> commandQueue, std::shared_ptr<DIContainer> diContainer);
    ~CommandProcessor();

    void start();
    void stop();

private:
    void processLoop();
    void applyCommand(const Command& cmd);
    void handleText(Poco::JSON::Object::Ptr data);
    void handleVideo(Poco::JSON::Object::Ptr data);
    void handleMonitor(Poco::JSON::Object::Ptr data);
    bool resolveBoxPosition(Poco::JSON::Object::Ptr object, float& x, float& y);
    bool resolveBoxSize(Poco::JSON::Object::Ptr object, float& width, float& height);
    bool allManagersPresent();
    bool isRemoveRequested(Poco::JSON::Object::Ptr object);
    void reportError(const std::string& message);
    void copyRequestId(Poco::JSON::Object::Ptr data);
    void finishCommand(const Command& cmd);
    std::optional<int> resolveTextId(Poco::JSON::Object::Ptr object);
    std::optional<int> resolveVideoId(Poco::JSON::Object::Ptr object);
    template<typename T> std::optional<T> tryToGet(Poco::JSON::Object::Ptr object, const std::string& key);
    template<typename T> bool ensureManager(std::shared_ptr<T>& slot, const char* name);

    std::shared_ptr<ThreadSafeQueue<Command>> _commandQueue;
    std::shared_ptr<DIContainer> _diContainer;
    std::shared_ptr<TextManager> _textManager = nullptr;
    std::shared_ptr<VideoManager> _videoManager = nullptr;
    std::shared_ptr<MonitorManager> _monitorManager = nullptr;
    // State of the command that is currently being processed (the worker thread handles one at a time)
    std::vector<std::string> _errors;
    Poco::JSON::Object::Ptr _reply;

    std::thread _workerThread;
    std::atomic<bool> _isRunning;
    Poco::Logger& _logger;
};
