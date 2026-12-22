#pragma once

// Something that can be drawn on screen (a text box, a video, later an image, ...).
// All methods are called on the OpenGL thread while the owning manager's mutex is held.
class IRenderable {
public:
    virtual ~IRenderable() = default;

    virtual int getId() const = 0;
    virtual int getZIndex() const = 0;

    // Called once per frame, in z-order (lowest z first, so higher z ends up on top).
    // Do any GL work here: upload textures, rebuild layout, draw.
    // The projection (top-left origin, pixel units) is already set up by the RenderingManager.
    virtual void render() = 0;
};
