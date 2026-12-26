#include "UploadTypes.h"
#include <ft2build.h>
#include FT_FREETYPE_H
#include <fstream>

namespace {

// A font file starts with one of these 4 bytes: TrueType, Apple TrueType ("true") or OpenType/CFF ("OTTO")
bool hasFontSignature(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    unsigned char magic[4] = {};
    if (!in.read(reinterpret_cast<char*>(magic), 4)) return false;
    const bool trueType = magic[0] == 0x00 && magic[1] == 0x01 && magic[2] == 0x00 && magic[3] == 0x00;
    const bool apple = magic[0] == 't' && magic[1] == 'r' && magic[2] == 'u' && magic[3] == 'e';
    const bool openType = magic[0] == 'O' && magic[1] == 'T' && magic[2] == 'T' && magic[3] == 'O';
    return trueType || apple || openType;
}

ValidationResult validateFont(const std::filesystem::path& file, const std::string& /*extension*/) {
    // 1. Cheap check first: the first bytes
    if (!hasFontSignature(file)) {
        return ValidationResult::failure("The file is not a TrueType or OpenType font (wrong file signature)");
    }

    // 2. The real check: let FreeType (the library that will draw the text) parse it.
    //    A separate FreeType instance is used, so this is safe next to the renderer.
    FT_Library library = nullptr;
    if (FT_Init_FreeType(&library)) {
        return ValidationResult::failure("Could not start the font checker");
    }

    FT_Face face = nullptr;
    ValidationResult result;
    if (FT_New_Face(library, file.string().c_str(), 0, &face) != 0 || !face) {
        result = ValidationResult::failure("FreeType could not read the file: it is not a valid font");
    }
    else if (!FT_IS_SCALABLE(face) || face->num_glyphs <= 0) {
        result = ValidationResult::failure("The font has no scalable glyphs");
    }
    else if (FT_Set_Pixel_Sizes(face, 0, 32) != 0 || FT_Load_Glyph(face, 0, FT_LOAD_DEFAULT) != 0) {
        result = ValidationResult::failure("The font data is damaged (a glyph could not be loaded)");
    }
    else {
        std::string description = "Font: ";
        description += face->family_name ? face->family_name : "unnamed";
        if (face->style_name) {
            description += " ";
            description += face->style_name;
        }
        result = ValidationResult::success(description);
    }

    if (face) FT_Done_Face(face);
    FT_Done_FreeType(library);
    return result;
}

} // namespace

UploadType makeFontUploadType(uint64_t maxBytes) {
    UploadType type;
    type.name = "fonts";
    type.directory = "resources/fonts";
    type.maxBytes = maxBytes;
    type.extensions = { "ttf", "otf" };
    type.mimeTypes = { { "ttf", "font/ttf" }, { "otf", "font/otf" } };
    type.protectedFiles = { "Raleway.ttf" }; // the default font of text boxes and of the help window
    type.validate = validateFont;
    return type;
}
