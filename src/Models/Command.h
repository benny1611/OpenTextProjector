#pragma once
#include <functional>
#include <string>
#include "Poco/JSON/Object.h"

struct Command {
    std::string senderId;
    Poco::JSON::Object::Ptr payload;

    // Sends one text message (JSON) back to the client that sent this command.
    // Thread-safe, may be called from the worker thread, and does nothing if the client is gone.
    // Empty for internal commands.
    std::function<void(const std::string&)> reply;
};
