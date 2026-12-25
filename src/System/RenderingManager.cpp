#include "RenderingManager.h"
#include <glad/glad.h>
#include <algorithm>

RenderingManager::RenderingManager() : context(std::make_shared<RenderContext>()) {}

void RenderingManager::registerManager(std::shared_ptr<IRenderManager> manager) {
    if (!manager) return;
    managers.push_back(std::move(manager));
    context->markOrderDirty();
}

void RenderingManager::rebuildRenderOrder() {
    renderOrder.clear();
    for (auto& manager : managers) {
        manager->collectRenderables(renderOrder);
    }
    // Lowest z first. Ties are broken by id (= creation order) so equal z-indices never flicker.
    std::sort(renderOrder.begin(), renderOrder.end(), [](const IRenderable* a, const IRenderable* b) {
        if (a->getZIndex() != b->getZIndex()) return a->getZIndex() < b->getZIndex();
        return a->getId() < b->getId();
    });
}

void RenderingManager::setScreenSize(float width, float height) {
    if (width <= 0.0f || height <= 0.0f) return;

    std::lock_guard<std::mutex> screenLock(screenMutex);
    if (screenWidth <= 0.0f || screenHeight <= 0.0f) {
        screenWidth = width;
        screenHeight = height;
        return;
    }
    if (width == screenWidth && height == screenHeight) return;

    const float scaleX = width / screenWidth;
    const float scaleY = height / screenHeight;

    // Same lock order as renderAll(): all manager mutexes, in registration order
    std::vector<std::unique_lock<std::mutex>> locks;
    locks.reserve(managers.size());
    for (auto& manager : managers) {
        locks.emplace_back(manager->getMutex());
    }
    for (auto& manager : managers) {
        manager->rescale(scaleX, scaleY);
    }

    screenWidth = width;
    screenHeight = height;
}

void RenderingManager::renderAll() {
    // Hold every manager's mutex for the whole frame. Locks are always taken in registration order and
    // setters only ever take one mutex, so this cannot deadlock.
    std::vector<std::unique_lock<std::mutex>> locks;
    locks.reserve(managers.size());
    for (auto& manager : managers) {
        locks.emplace_back(manager->getMutex());
    }

    // Destroy removed items first (GL thread, context current), then rebuild the order if needed.
    // Removal always marks the order dirty, so no stale pointer survives into the draw loop.
    for (auto& manager : managers) {
        manager->releasePending();
    }
    if (context->consumeOrderDirty()) {
        rebuildRenderOrder();
    }

    GLint viewport[4];
    glGetIntegerv(GL_VIEWPORT, viewport);

    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glLoadIdentity();
    glOrtho(0.0, viewport[2], viewport[3], 0.0, -1.0, 1.0); // Top-left origin

    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();

    for (IRenderable* item : renderOrder) {
        item->render();
    }

    glMatrixMode(GL_PROJECTION);
    glPopMatrix();
    glMatrixMode(GL_MODELVIEW);
    glPopMatrix();
}
