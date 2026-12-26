#include "ClientHub.h"
#include <sstream>
#include <vector>

int ClientHub::add(const std::string& user, Sender sender) {
    std::lock_guard<std::mutex> lock(_mutex);
    const int id = _nextId++;
    _clients[id] = Client{ user, std::move(sender) };
    return id;
}

void ClientHub::remove(int connectionId) {
    std::lock_guard<std::mutex> lock(_mutex);
    _clients.erase(connectionId);
}

void ClientHub::broadcast(const std::string& message, int exceptConnectionId) {
    // Copy the senders first, so the lock is not held while sending (a slow client must not block add/remove)
    std::vector<Sender> senders;
    {
        std::lock_guard<std::mutex> lock(_mutex);
        senders.reserve(_clients.size());
        for (const auto& entry : _clients) {
            if (entry.first != exceptConnectionId) senders.push_back(entry.second.sender);
        }
    }
    for (const auto& sender : senders) {
        try {
            sender(message);
        } catch (...) {
            // A broken connection is cleaned up by its own handler
        }
    }
}

void ClientHub::broadcast(const Poco::JSON::Object& event, int exceptConnectionId) {
    broadcast(toJson(event), exceptConnectionId);
}

size_t ClientHub::clientCount() const {
    std::lock_guard<std::mutex> lock(_mutex);
    return _clients.size();
}

Poco::JSON::Object::Ptr ClientHub::makeEvent(const std::string& name, const std::string& by) {
    Poco::JSON::Object::Ptr event = new Poco::JSON::Object;
    event->set("event", name);
    if (!by.empty()) event->set("by", by);
    return event;
}

std::string ClientHub::toJson(const Poco::JSON::Object& object) {
    std::ostringstream out;
    object.stringify(out);
    return out.str();
}
