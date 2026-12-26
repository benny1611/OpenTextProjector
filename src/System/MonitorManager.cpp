#include "MonitorManager.h"
#include <mutex>

// GLFW uses a C-style callback, so we need a bridge to route it to our instance.
static MonitorManager* g_MonitorManagerInstance = nullptr;

void glfw_monitor_callback(GLFWmonitor* monitor, int event) {
    if (g_MonitorManagerInstance) {
        g_MonitorManagerInstance->onMonitorEvent(monitor, event);
    }
}

MonitorManager::MonitorManager() : activeMonitorIndex(-1) {
    g_MonitorManagerInstance = this;
}

MonitorManager::~MonitorManager() {
    g_MonitorManagerInstance = nullptr;
}

void MonitorManager::init() {
    glfwSetMonitorCallback(glfw_monitor_callback);
    refreshMonitors();
}

void MonitorManager::refreshMonitors() {
    // Ask GLFW first (main thread), then update our state under the lock
    std::vector<MonitorInfo> found;
    int count = 0;
    GLFWmonitor** glfwMonitors = glfwGetMonitors(&count);
    GLFWmonitor* primary = glfwGetPrimaryMonitor();

    for (int i = 0; i < count; i++) {
        MonitorInfo info;
        info.handle = glfwMonitors[i];
        const char* name = glfwGetMonitorName(glfwMonitors[i]);
        info.name = name ? name : "Unknown monitor";

        const GLFWvidmode* mode = glfwGetVideoMode(glfwMonitors[i]);
        if (mode) {
            info.width = mode->width;
            info.height = mode->height;
            info.refreshRate = mode->refreshRate;
        }

        glfwGetMonitorPos(glfwMonitors[i], &info.xpos, &info.ypos);
        found.push_back(info);
    }

    std::unique_lock lock(mtx); // Write lock
    applyMonitorList(std::move(found), primary);
}

void MonitorManager::applyMonitorList(std::vector<MonitorInfo> found, GLFWmonitor* primary) {
    GLFWmonitor* previousActive = nullptr;
    if (activeMonitorIndex >= 0 && activeMonitorIndex < static_cast<int>(monitors.size())) {
        previousActive = monitors[activeMonitorIndex].handle;
    }

    // A monitor that stays connected keeps its id; new monitors get a new one
    std::unordered_map<GLFWmonitor*, int> newIds;
    for (auto& info : found) {
        auto it = monitorIds.find(info.handle);
        info.id = (it != monitorIds.end()) ? it->second : nextMonitorId++;
        newIds[info.handle] = info.id;
    }
    monitorIds = std::move(newIds);
    monitors = std::move(found);

    // Keep the same monitor active. If it is gone (or this is the first run), use the primary one.
    int newIndex = -1;
    for (int i = 0; i < static_cast<int>(monitors.size()); i++) {
        if (previousActive && monitors[i].handle == previousActive) newIndex = i;
    }
    if (newIndex < 0) {
        for (int i = 0; i < static_cast<int>(monitors.size()); i++) {
            if (monitors[i].handle == primary) newIndex = i;
        }
    }
    if (newIndex < 0 && !monitors.empty()) newIndex = 0;
    activeMonitorIndex = newIndex;

    // The active monitor was unplugged: tell the listener (not on the very first run)
    if (previousActive && newIndex >= 0 && monitors[newIndex].handle != previousActive && activeChangedCallback) {
        activeChangedCallback(monitors[newIndex]);
    }
}

void MonitorManager::onMonitorEvent(GLFWmonitor* /*monitor*/, int event) {
    if (event == GLFW_CONNECTED || event == GLFW_DISCONNECTED) {
        // A monitor was plugged or unplugged. Rebuild the list.
        // NOTE: This callback is fired ON THE MAIN THREAD during glfwPollEvents().
        refreshMonitors();

        std::function<void()> callback;
        {
            std::shared_lock lock(mtx);
            callback = monitorsChangedCallback;
        }
        if (callback) callback(); // lock released: the callback may use this manager
    }
}

void MonitorManager::setMonitorsChangedCallback(std::function<void()> callback) {
    std::unique_lock lock(mtx);
    monitorsChangedCallback = std::move(callback);
}

std::vector<MonitorInfo> MonitorManager::getMonitors() const {
    std::shared_lock lock(mtx);
    return monitors;
}

MonitorInfo MonitorManager::getActiveMonitor() const {
    std::shared_lock lock(mtx);
    if (activeMonitorIndex < 0 || activeMonitorIndex >= static_cast<int>(monitors.size())) return MonitorInfo{};
    return monitors[activeMonitorIndex];
}

bool MonitorManager::activate(int index) {
    if (index != activeMonitorIndex) {
        activeMonitorIndex = index;
        if (activeChangedCallback) {
            activeChangedCallback(monitors[index]);
        }
    }
    return true;
}

bool MonitorManager::setActiveMonitorById(int id) {
    std::unique_lock lock(mtx);
    for (size_t i = 0; i < monitors.size(); ++i) {
        if (monitors[i].id == id) {
            return activate(static_cast<int>(i));
        }
    }
    return false; // Monitor not found
}

void MonitorManager::setActiveMonitorChangedCallback(std::function<void(const MonitorInfo&)> callback) {
    std::unique_lock lock(mtx);
    activeChangedCallback = std::move(callback);
}
