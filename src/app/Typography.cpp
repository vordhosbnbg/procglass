#include "app/Typography.hpp"
#include <cstdio>
#include <limits>
#include <span>
#include <zstd.h>

namespace procglass {
namespace {
constexpr unsigned char inter[] = {
#include "inter.inc"
};
constexpr unsigned char hack[] = {
#include "hack.inc"
};

ImFont* addFont(ImFontAtlas& atlas, std::span<const unsigned char> compressed, const char* name) {
    const auto size = ZSTD_getFrameContentSize(compressed.data(), compressed.size());
    if (!size || size > std::numeric_limits<int>::max())
        return nullptr;
    auto* data = IM_ALLOC(static_cast<std::size_t>(size));
    if (!data)
        return nullptr;
    if (ZSTD_decompress(data, size, compressed.data(), compressed.size()) != size) {
        IM_FREE(data);
        return nullptr;
    }
    ImFontConfig cfg;
    std::snprintf(cfg.Name, sizeof cfg.Name, "%s", name);
    return atlas.AddFontFromMemoryTTF(data, static_cast<int>(size), 15.f, &cfg);
}
} // namespace

bool loadDesktopFonts() {
    auto& io = ImGui::GetIO();
    auto* ui = addFont(*io.Fonts, inter, "Inter");
    auto* values = addFont(*io.Fonts, hack, "Hack");
    io.FontDefault = ui;
    io.Fonts->UserData = values;
    return ui && values;
}
} // namespace procglass
