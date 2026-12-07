#include "app/Typography.hpp"
#include "hack.inc"
#include "inter.inc"
#include <cstdio>

namespace procglass {
bool loadDesktopFonts() {
    auto& io = ImGui::GetIO();
    ImFontConfig cfg;
    std::snprintf(cfg.Name, sizeof cfg.Name, "Inter");
    auto* ui = io.Fonts->AddFontFromMemoryCompressedTTF(inter_compressed_data, inter_compressed_size, 15.f, &cfg);
    std::snprintf(cfg.Name, sizeof cfg.Name, "Hack");
    auto* values = io.Fonts->AddFontFromMemoryCompressedTTF(hack_compressed_data, hack_compressed_size, 15.f, &cfg);
    io.FontDefault = ui;
    io.Fonts->UserData = values;
    return ui && values;
}
} // namespace procglass
