#pragma once
#include <GLFW/glfw3.h>
#include <vector>
#include <string>
#include <shared_mutex>
#include <memory>
#include <functional>
#include <unordered_map>

struct MonitorInfo {
    int id = -1;              // Stable while the monitor stays connected; new monitors get a new id
    std::string name;
    int width = 0;
    int height = 0;
    int xpos = 0;
    int ypos = 0;
    int refreshRate = GLFW_DONT_CARE;
    GLFWmonitor* handle = nullptr;

    bool operator==(const MonitorInfo& other) const
    {
        return handle == other.handle;
    }

    bool operator!=(const MonitorInfo& other) const
    {
        return handle != other.handle;
    }
};

class MonitorManager {
public:
    MonitorManager();
    ~MonitorManager();

    // Initializes the monitor list (Call this once after glfwInit)
    void init();

    // Thread-safe getters
    std::vector<MonitorInfo> getMonitors() const;
    MonitorInfo getActiveMonitor() const;

    // Thread-safe setter. It only changes which monitor is active; the main loop moves the window.
    bool setActiveMonitorById(int id);

    // Called whenever the active monitor changes: on a request from a client, or because the
    // active monitor was unplugged. IMPORTANT: it runs while the monitor lock is held, so it must not
    // call back into the MonitorManager.
    void setActiveMonitorChangedCallback(std::function<void(const MonitorInfo&)> callback);

    // Callback used by GLFW
    void onMonitorEvent(GLFWmonitor* monitor, int event);

private:
    void refreshMonitors();
    void applyMonitorList(std::vector<MonitorInfo> found, GLFWmonitor* primary); // lock held
    bool activate(int index); // lock held

    mutable std::shared_mutex mtx;
    std::vector<MonitorInfo> monitors;
    int activeMonitorIndex;
    std::unordered_map<GLFWmonitor*, int> monitorIds;
    int nextMonitorId = 0;
    std::function<void(const MonitorInfo&)> activeChangedCallback;
};