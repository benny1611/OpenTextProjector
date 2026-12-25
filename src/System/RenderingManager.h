#pragma once
#include "IRenderManager.h"
#include "RenderContext.h"
#include <memory>
#include <mutex>
#include <vector>

// Owns the frame: sets up the projection, merges the items of all registered managers into one
// list sorted by z-index, and renders them in that order. The sorted list is only rebuilt when
// something changed (item added/removed, z-index changed), not every frame.
class RenderingManager {
public:
    RenderingManager();

    // Pass this to every manager's constructor so they share IDs and can flag order changes.
    std::shared_ptr<RenderContext> getContext() const { return context; }

    // Call before the render loop starts (not thread-safe against renderAll).
    void registerManager(std::shared_ptr<IRenderManager> manager);

    // Main OpenGL loop only.
    void renderAll();

    // Tells the manager how big the output screen is (in pixels). The first call only remembers the size.
    // When the size changes later, every item keeps its place relative to the screen: the position and
    // size of each box are scaled by new/old, so for example "10% from the left" stays "10% from the left".
    // Thread-safe, and doing it twice with the same size does nothing.
    void setScreenSize(float width, float height);

private:
    void rebuildRenderOrder();

    std::shared_ptr<RenderContext> context;
    std::vector<std::shared_ptr<IRenderManager>> managers;
    std::vector<IRenderable*> renderOrder;

    std::mutex screenMutex;
    float screenWidth = 0.0f;
    float screenHeight = 0.0f;
};
