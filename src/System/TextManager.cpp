#include "TextManager.h"
#include <Poco/Base64Encoder.h>
#include <algorithm>
#include <filesystem>
#include <sstream>
#include <iostream>
#include <algorithm>
#include <filesystem>
#include <tuple>

TextManager::TextManager(std::shared_ptr<RenderContext> context)
    : context(std::move(context)), _logger(Poco::Logger::get("TextManager")) {
    if (FT_Init_FreeType(&ftLibrary)) {
        _logger.critical("CRITICAL ERROR: Failed initialization of FreeType pipeline reference.");
        exit(1);
    }
}

TextManager::~TextManager() {
    // Renderers go first: they do not need the faces, but nothing may use a face after it is freed
    textRenderers.clear();
    trash.clear();
    for (auto& pair : loadedFaces) {
        FT_Done_Face(pair.second);
    }
    FT_Done_FreeType(ftLibrary);
}

// Only called from render() on the GL thread while managerMutex is held
FT_Face TextManager::getFaceHandle(const std::string& fontPath) {
    if (loadedFaces.find(fontPath) != loadedFaces.end()) {
        return loadedFaces[fontPath];
    }

    FT_Face newFace;
    if (FT_New_Face(ftLibrary, fontPath.c_str(), 0, &newFace)) {
        _logger.error("ERROR: FreeType failed reading font system target: %s", fontPath);
        return nullptr;
    }
    loadedFaces[fontPath] = newFace;
    return newFace;
}

int TextManager::createTextBox(float x, float y, float width, float height) {
    std::lock_guard<std::mutex> lock(managerMutex);
    int id = context->allocateId();
    auto renderer = std::make_unique<TextRenderer>(id);
    renderer->setBoxDimensions(x, y, width, height);
    renderer->setFaceProvider([this](const std::string& path) { return getFaceHandle(path); });
    textRenderers[id] = std::move(renderer);
    context->markOrderDirty();
    _logger.debug("Created text box at x: %.2f, y: %.2f, width: %.2f, height: %.2f, id: %d",
        static_cast<double>(x),
        static_cast<double>(y),
        static_cast<double>(width),
        static_cast<double>(height), id);
    return id;
}

void TextManager::removeTextBox(int id) {
    std::lock_guard<std::mutex> lock(managerMutex);
    auto it = textRenderers.find(id);
    if (it == textRenderers.end()) return;
    // Don't destroy here: ~TextRenderer deletes GL textures, which must happen on the GL thread.
    trash.push_back(std::move(it->second));
    textRenderers.erase(it);
    context->markOrderDirty();
}

// Thread-safe command routing endpoints
void TextManager::setText(int id, const std::string& text) {
    std::lock_guard<std::mutex> lock(managerMutex);
    if (textRenderers.find(id) != textRenderers.end()) {
        if (textRenderers[id]->getText() != text) {
            textRenderers[id]->setText(text);
            _logger.debug("@%d: Text set to: %s", id, text);
        }
    }
}

/**
* Sets the box position without checking of it's actually on the screen. I.e. a user can set the position posiztion outside of the visible area
* TODO: pass the monitor manager to the constructor and check for such cases
*/
void TextManager::setBoxPosition(int id, float x, float y) {
    std::lock_guard<std::mutex> lock(managerMutex);
    if (textRenderers.find(id) != textRenderers.end()) {
        std::tuple<float, float> currentPos = textRenderers[id]->getBoxPosition();
        float currentX = std::get<0>(currentPos);
        float currentY = std::get<1>(currentPos);
        if (x != currentX || y != currentY) {
            textRenderers[id]->setBoxPosition(x, y);
            _logger.debug("@%d: Box position set to: %.2f, %.2f", id, static_cast<double>(x), static_cast<double>(y));
        }
    }
}
/**
* Sets the box size without checking if the size is bigger than the current display or if parts of it are not visible due to the position and size
*/
void TextManager::setBoxSize(int id, float width, float height) {
    std::lock_guard<std::mutex> lock(managerMutex);
    if (textRenderers.find(id) != textRenderers.end()) {
        std::tuple<float, float> currentSize = textRenderers[id]->getBoxSize();
        float currentWidth = std::get<0>(currentSize);
        float currentHeight = std::get<1>(currentSize);
        if (width != currentWidth || height != currentHeight) {
            textRenderers[id]->setBoxSize(width, height);
            _logger.debug("@%d: Box size set to: %.2f x %.2f", id, static_cast<double>(width), static_cast<double>(height));
        }
    }
}

void TextManager::setFontColor(int id, float r, float g, float b, float a) {
    std::lock_guard<std::mutex> lock(managerMutex);
    if (textRenderers.find(id) != textRenderers.end()) {
        Color c = textRenderers[id]->getColor();
        if (c.r != r || c.g != g || c.b != b || c.a != a) {
            textRenderers[id]->setColor(r, g, b, a);
            _logger.debug("@%d: color set to: R: %.2f, G: %.2f, B: %.2f, A: %.2f",
                id,
                static_cast<double>(r),
                static_cast<double>(g),
                static_cast<double>(b),
                static_cast<double>(a));
        }
    }
}

void TextManager::setFont(int id, const std::string& fontName) {
    std::lock_guard<std::mutex> lock(managerMutex);
    if (textRenderers.find(id) != textRenderers.end()) {
        // Only plain font names: no path, so a client cannot reach files outside resources/fonts
        if (fontName.empty() || fontName.find_first_of("/\\:") != std::string::npos || fontName.find("..") != std::string::npos) {
            _logger.error("@%d: Invalid font name", id);
            return;
        }
        // Construct the expected path (uploaded fonts can be .ttf or .otf)
        std::filesystem::path newFontPath = "resources/fonts/" + fontName + ".ttf";
        if (!std::filesystem::exists(newFontPath)) {
            newFontPath = "resources/fonts/" + fontName + ".otf";
        }
        std::string newFontPathString = newFontPath.string();
        if (std::filesystem::exists(newFontPath) && std::filesystem::is_regular_file(newFontPath)) {
            std::string currentFontPath = textRenderers[id]->getFontPath();
            if (newFontPathString != currentFontPath) {
                textRenderers[id]->setFontPath(newFontPathString);
                _logger.debug("@%d: Font path set to: %s", id, newFontPathString);
            }
        }
    }
}

void TextManager::setFontSize(int id, float desiredSize, float decreaseStep) {
    std::lock_guard<std::mutex> lock(managerMutex);
    if (textRenderers.find(id) != textRenderers.end()) {
        if (textRenderers[id]->getFontSize() != desiredSize) {
            textRenderers[id]->setFontSize(desiredSize, decreaseStep);
            _logger.debug("@%d: Set font size to: %.2f, decrease step: %.2f", id, static_cast<double>(desiredSize), static_cast<double>(decreaseStep));
        }
    }
}

void TextManager::setLineSpacing(int id, float spacing) {
    std::lock_guard<std::mutex> lock(managerMutex);
    if (textRenderers.find(id) != textRenderers.end()) textRenderers[id]->setLineSpacing(spacing);
}

void TextManager::setWordWrap(int id, bool wrap) {
    std::lock_guard<std::mutex> lock(managerMutex);
    if (textRenderers.find(id) != textRenderers.end()) textRenderers[id]->setWordWrap(wrap);
}

void TextManager::setAlignment(int id, TextAlignment alignment) {
    std::lock_guard<std::mutex> lock(managerMutex);
    if (textRenderers.find(id) != textRenderers.end()) textRenderers[id]->setAlignment(alignment);
}

void TextManager::setZIndex(int id, int zIndex) {
    std::lock_guard<std::mutex> lock(managerMutex);
    auto it = textRenderers.find(id);
    if (it != textRenderers.end()) {
        if (it->second->getZIndex() != zIndex) {
            it->second->setZIndex(zIndex);
            context->markOrderDirty();
            _logger.debug("@%d: Set Z index to: %d", id, zIndex);
        }
    }
}

void TextManager::setDebugMode(int id, bool showDebug) {
    std::lock_guard<std::mutex> lock(managerMutex);
    if (textRenderers.find(id) != textRenderers.end()) {
        bool debug = textRenderers[id]->getDebugLines();
        if (debug != showDebug) {
            textRenderers[id]->setDebugLines(showDebug);
            _logger.debug("@%d: set debug to: %s", id, std::string(showDebug ? "true" : "false"));
        }
    }
}

bool TextManager::hasId(int id) {
    std::lock_guard<std::mutex> lock(managerMutex);
    return textRenderers.find(id) != textRenderers.end();
}

void TextManager::collectRenderables(std::vector<IRenderable*>& out) {
    for (auto& pair : textRenderers) {
        out.push_back(pair.second.get());
    }
}

void TextManager::rescale(float scaleX, float scaleY) {
    for (auto& pair : textRenderers) {
        pair.second->rescale(scaleX, scaleY);
    }
}

void TextManager::releasePending() {
    trash.clear();
}


namespace {
    std::string toBase64(const std::string& text) {
        std::ostringstream out;
        Poco::Base64Encoder encoder(out);
        encoder.rdbuf()->setLineLength(0); // one line, no line breaks
        encoder << text;
        encoder.close();
        return out.str();
    }

    Poco::JSON::Array::Ptr pair(float a, float b) {
        Poco::JSON::Array::Ptr array = new Poco::JSON::Array;
        array->add(static_cast<double>(a));
        array->add(static_cast<double>(b));
        return array;
    }

    Poco::JSON::Object::Ptr describeRenderer(const TextRenderer& renderer) {
        Poco::JSON::Object::Ptr json = new Poco::JSON::Object;
        json->set("id", renderer.getId());
        json->set("text", toBase64(renderer.getText())); // Base64, like in the command
        auto position = renderer.getBoxPosition();
        auto size = renderer.getBoxSize();
        json->set("box_position", pair(std::get<0>(position), std::get<1>(position)));
        json->set("box_size", pair(std::get<0>(size), std::get<1>(size)));
        json->set("font", std::filesystem::path(renderer.getFontPath()).stem().string());
        json->set("font_size", static_cast<double>(renderer.getFontSize()));
        Color color = renderer.getColor();
        Poco::JSON::Array::Ptr rgba = new Poco::JSON::Array;
        rgba->add(static_cast<double>(color.r));
        rgba->add(static_cast<double>(color.g));
        rgba->add(static_cast<double>(color.b));
        rgba->add(static_cast<double>(color.a));
        json->set("font_color", rgba);
        const char* alignment = "left";
        if (renderer.getAlignment() == TextAlignment::Center) alignment = "center";
        else if (renderer.getAlignment() == TextAlignment::Right) alignment = "right";
        json->set("alignment", std::string(alignment));
        json->set("line_spacing", static_cast<double>(renderer.getLineSpacing()));
        json->set("word_wrap", renderer.getWordWrap());
        json->set("z_index", renderer.getZIndex());
        json->set("debug", renderer.getDebugLines());
        return json;
    }
}

Poco::JSON::Object::Ptr TextManager::describe(int id) {
    std::lock_guard<std::mutex> lock(managerMutex);
    auto it = textRenderers.find(id);
    if (it == textRenderers.end()) return nullptr;
    return describeRenderer(*it->second);
}

Poco::JSON::Array::Ptr TextManager::describeAll() {
    std::lock_guard<std::mutex> lock(managerMutex);
    std::vector<int> ids;
    for (const auto& entry : textRenderers) ids.push_back(entry.first);
    std::sort(ids.begin(), ids.end());
    Poco::JSON::Array::Ptr all = new Poco::JSON::Array;
    for (int id : ids) all->add(describeRenderer(*textRenderers[id]));
    return all;
}
