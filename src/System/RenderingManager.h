#pragma once
#include "IRenderManager.h"
#include "RenderContext.h"
#include <memory>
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

private:
    void rebuildRenderOrder();

    std::shared_ptr<RenderContext> context;
    std::vector<std::shared_ptr<IRenderManager>> managers;
    std::vector<IRenderable*> renderOrder;
};
