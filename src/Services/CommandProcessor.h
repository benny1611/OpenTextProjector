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
#include "ClientHub.h"

class CommandProcessor {
public:
    CommandProcessor(std::shared_ptr<ThreadSafeQueue<Command>> commandQueue, std::shared_ptr<DIContainer> diContainer);
    ~CommandProcessor();

    void start();
    void stop();

private:
    struct ChangedItem { int id; bool created; };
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
    void handleState(Poco::JSON::Object::Ptr data);
    void handleInternalEvent(const Command& cmd);
    Poco::JSON::Object::Ptr buildState();
    void broadcastChanges(const Command& cmd);
    void broadcast(Poco::JSON::Object::Ptr event, int exceptConnectionId);
    void noteChanged(std::vector<ChangedItem>& list, int id, bool created);
    std::optional<int> resolveTextId(Poco::JSON::Object::Ptr object);
    std::optional<int> resolveVideoId(Poco::JSON::Object::Ptr object);
    template<typename T> std::optional<T> tryToGet(Poco::JSON::Object::Ptr object, const std::string& key);
    template<typename T> bool ensureManager(std::shared_ptr<T>& slot, const char* name);

    std::shared_ptr<ThreadSafeQueue<Command>> _commandQueue;
    std::shared_ptr<DIContainer> _diContainer;
    std::shared_ptr<TextManager> _textManager = nullptr;
    std::shared_ptr<VideoManager> _videoManager = nullptr;
    std::shared_ptr<MonitorManager> _monitorManager = nullptr;
    std::shared_ptr<ClientHub> _hub = nullptr;
    // What the current command changed, so the other clients can be told afterwards
    std::vector<ChangedItem> _changedTexts, _changedVideos;
    std::vector<int> _removedTexts, _removedVideos;
    bool _monitorSwitched = false;
    // State of the command that is currently being processed (the worker thread handles one at a time)
    std::vector<std::string> _errors;
    Poco::JSON::Object::Ptr _reply;

    std::thread _workerThread;
    std::atomic<bool> _isRunning;
    Poco::Logger& _logger;
};
