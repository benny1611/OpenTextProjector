#pragma once
#include <atomic>

// Small object shared between the RenderingManager and all managers.
//  - hands out IDs that are unique across ALL managers (a text box and a video never share an ID)
//  - lets managers tell the RenderingManager "the draw order changed" (item added/removed/z-index changed)
class RenderContext {
public:
    int allocateId() { return nextId.fetch_add(1); }

    void markOrderDirty() { orderDirty.store(true); }
    bool consumeOrderDirty() { return orderDirty.exchange(false); }

private:
    std::atomic<int> nextId{1};
    std::atomic<bool> orderDirty{true};
};
