#pragma once
#include "TextRenderer.h"
#include "IRenderManager.h"
#include "RenderContext.h"
#include <Poco/Logger.h>
#include <Poco/JSON/Array.h>
#include <Poco/JSON/Object.h>
#include <unordered_map>
#include <vector>
#include <mutex>
#include <memory>
#include <string>
#include <ft2build.h>
#include FT_FREETYPE_H

class TextManager : public IRenderManager {
public:
    explicit TextManager(std::shared_ptr<RenderContext> context);
    ~TextManager() override;

    // Standard allocation interface for incoming client configurations
    int createTextBox(float x, float y, float width, float height);
    void removeTextBox(int id);

    // Completely Thread-Safe Setter Facades for external pipeline workers
    void setText(int id, const std::string& text);
    void setBoxPosition(int id, float x, float y);
    void setBoxSize(int id, float width, float height);
    void setFontColor(int id, float r, float g, float b, float a);
    void setFont(int id, const std::string& fontPath);
    void setFontSize(int id, float desiredSize, float decreaseStep = 2.0f);
    void setLineSpacing(int id, float spacing);
    void setWordWrap(int id, bool wrap);
    void setAlignment(int id, TextAlignment alignment);
    void setZIndex(int id, int zIndex);
    void setDebugMode(int id, bool showDebug);
    bool hasId(int id);

    // The current state of one text box (or of all of them, sorted by id), in the same field names that the
    // "text" command uses. Returns null if the id does not exist. Used for change events and the "state" command.
    Poco::JSON::Object::Ptr describe(int id);
    Poco::JSON::Array::Ptr describeAll();

    // IRenderManager: drawing is driven by the RenderingManager (there is no renderAll() here anymore)
    std::mutex& getMutex() override { return managerMutex; }
    void collectRenderables(std::vector<IRenderable*>& out) override;
    void releasePending() override;
    void rescale(float scaleX, float scaleY) override;

private:
    std::shared_ptr<RenderContext> context;
    FT_Library ftLibrary;
    std::unordered_map<std::string, FT_Face> loadedFaces;
    std::unordered_map<int, std::unique_ptr<TextRenderer>> textRenderers;
    std::vector<std::unique_ptr<TextRenderer>> trash; // removed, destroyed on the GL thread

    std::mutex managerMutex;
    Poco::Logger& _logger;

    FT_Face getFaceHandle(const std::string& fontPath);
};
