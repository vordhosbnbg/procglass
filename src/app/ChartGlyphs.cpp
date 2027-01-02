#include "app/ChartGlyphs.hpp"
#include "app/FrameWork.hpp"
#include <cmath>
#include <imgui_internal.h>

namespace procglass {
void ChartGlyphs::shape(ImFont& font, ImFontBaked& baked, float em, std::string_view text) {
    // The owning label bounds text length. A new glyph can resize and repack the atlas while loading.
    quads_.reserve(text.size());
    const float scale = em / baked.Size;
    do {
        texture_ = font.OwnerAtlas->TexData;
        textureId_ = texture_->UniqueID;
        quads_.clear();
        float x = 0;
        for (auto* p = text.data(); p != text.data() + text.size();) {
            unsigned code = static_cast<unsigned char>(*p);
            if (code < 128)
                ++p;
            else
                p += ImTextCharFromUtf8(&code, p, text.data() + text.size());
            const auto* glyph = baked.FindGlyph(static_cast<ImWchar>(code));
            if (glyph->Visible)
                quads_.push_back({{x + glyph->X0 * scale, glyph->Y0 * scale},
                                  {x + glyph->X1 * scale, glyph->Y1 * scale},
                                  {glyph->U0, glyph->V0},
                                  {glyph->U1, glyph->V1},
                                  glyph->Colored ? ~IM_COL32_A_MASK : 0u});
            x += glyph->AdvanceX * scale;
        }
    } while (texture_ != font.OwnerAtlas->TexData || textureId_ != font.OwnerAtlas->TexData->UniqueID);
    if (auto* work = FrameWork::current)
        ++work->glyphRuns;
}

void ChartGlyphs::draw(ImDrawList& list, ImFont& font, float em, ImVec2 position, ImU32 color, std::string_view text,
                       TextMotion motion) {
    // Clip at the displayed origin, including any fractional horizontal travel.
    const auto min = list.GetClipRectMin(), max = list.GetClipRectMax();
    if (motion == TextMotion::fixed)
        position.x = std::trunc(position.x);
    position.y = std::trunc(position.y);
    if (!(color & IM_COL32_A_MASK) || position.y > max.y || position.y + em < min.y)
        return;
    auto* baked = font.GetFontBaked(em);
    if (texture_ != font.OwnerAtlas->TexData || textureId_ != font.OwnerAtlas->TexData->UniqueID)
        shape(font, *baked, em, text);
    const auto count = static_cast<int>(quads_.size());
    list.PrimReserve(count * 6, count * 4);
    int clipped = 0;
    for (const auto& glyph : quads_) {
        const ImVec2 a{position.x + glyph.min.x, position.y + glyph.min.y};
        const ImVec2 b{position.x + glyph.max.x, position.y + glyph.max.y};
        if (a.x > max.x || b.x < min.x) {
            ++clipped;
            continue;
        }
        list.PrimRectUV(a, b, glyph.uvMin, glyph.uvMax, color | glyph.tintMask);
    }
    if (clipped)
        list.PrimUnreserve(clipped * 6, clipped * 4);
}
} // namespace procglass
