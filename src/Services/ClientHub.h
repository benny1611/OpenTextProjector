#pragma once
#include <Poco/JSON/Object.h>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>

// Knows every connected WebSocket client and can send a message to all of them (or all but one).
// Used for "something changed" events, so every open client UI can update itself.
//
// Thread-safe. Messages are sent from the thread that calls broadcast() (the command worker thread or an
// HTTP thread). Every connection serializes its own sends, and a send that fails is ignored.
class ClientHub {
public:
    using Sender = std::function<void(const std::string&)>;

    // Registers a connection and returns its id (always greater than 0).
    int add(const std::string& user, Sender sender);
    void remove(int connectionId);

    // exceptConnectionId: the client that caused the change usually already gets a reply, so it is skipped.
    // Use 0 to send to everybody.
    void broadcast(const std::string& message, int exceptConnectionId = 0);
    void broadcast(const Poco::JSON::Object& event, int exceptConnectionId = 0);

    size_t clientCount() const;

    // {"event": <name>, "by": <user>}: the start of every event. "by" is left out when empty
    // (for example a monitor that was unplugged).
    static Poco::JSON::Object::Ptr makeEvent(const std::string& name, const std::string& by = "");
    static std::string toJson(const Poco::JSON::Object& object);

private:
    struct Client {
        std::string user;
        Sender sender;
    };

    mutable std::mutex _mutex;
    std::unordered_map<int, Client> _clients;
    int _nextId = 1;
};
