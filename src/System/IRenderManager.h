#pragma once
#include "IRenderable.h"
#include <mutex>
#include <vector>

// Implemented by every manager that owns renderables (TextManager, VideoManager, ImageManager, ...).
// The RenderingManager uses this to merge all managers' items into ONE z-sorted draw list.
class IRenderManager {
public:
    virtual ~IRenderManager() = default;

    // The manager's own mutex. The RenderingManager holds it for the whole frame,
    // so setters called from other threads wait until the frame is done.
    virtual std::mutex& getMutex() = 0;

    // Append raw pointers to all currently live items. Called with the mutex held.
    virtual void collectRenderables(std::vector<IRenderable*>& out) = 0;

    // Destroy items that were removed since the last frame. Called on the GL thread with the
    // mutex held, because item destructors delete GL textures and must run with the GL context current.
    virtual void releasePending() = 0;

    // The screen got a different size: multiply all x positions and widths by scaleX and all
    // y positions and heights by scaleY. Called with the mutex held.
    virtual void rescale(float scaleX, float scaleY) = 0;
};
