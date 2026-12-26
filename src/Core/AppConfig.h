#pragma once
#include <string>

// A simple DTO to hold our environment properties so we don't 
// have to inject the entire POCO Configuration object everywhere.
struct AppConfig {
    std::string jwtSecret;
    int jwtExpHours;

    // false: POST /api/register is refused (accounts can only exist already)
    bool registrationEnabled = true;

    // A WebSocket connection that sends nothing for this long is closed (seconds, 0 = never).
    // Clients keep it open by sending {"ping": true} regularly, see the README.
    int websocketIdleTimeoutSeconds = 90;
};