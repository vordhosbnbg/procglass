#pragma once
#include <imgui.h>
#include <string_view>
#include <vector>

namespace procglass {
enum class TextMotion { fixed, scrolling };

// Glyph quads for one single-line chart annotation, relative to its origin.
class ChartGlyphs {
  public:
    // The owner sets this when the text, typeface, size or raster density changes.
    void invalidate() {
        texture_ = nullptr;
    }
    void draw(ImDrawList& list, ImFont& font, float em, ImVec2 position, ImU32 color, std::string_view text,
              TextMotion motion = TextMotion::fixed);
    [[nodiscard]] std::size_t reservedBytes() const {
        return quads_.capacity() * sizeof(Quad);
    }

  private:
    struct Quad {
        ImVec2 min, max, uvMin, uvMax;
        ImU32 tintMask;
    };
    void shape(ImFont& font, ImFontBaked& baked, float em, std::string_view text);
    std::vector<Quad> quads_;
    ImTextureData* texture_{};
    int textureId_{};
};
} // namespace procglass
