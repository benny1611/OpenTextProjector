#pragma once
#include <functional>
#include <string>
#include "Poco/JSON/Object.h"

struct Command {
    std::string senderId;
    Poco::JSON::Object::Ptr payload;

    // Which WebSocket connection sent it (0 = none). Change events are not sent back to this connection,
    // because it already gets the reply.
    int connectionId = 0;

    // Not empty for internal commands made by the program itself (never set from client data).
    // Known value: "monitors_changed" (a monitor was plugged or unplugged).
    std::string event;

    // Sends one text message (JSON) back to the client that sent this command.
    // Thread-safe, may be called from the worker thread, and does nothing if the client is gone.
    // Empty for internal commands.
    std::function<void(const std::string&)> reply;
};
