#pragma once

#include <array>

namespace procglass {
// RGB colors in Resource order. The tray uses the dark palette for its fixed dark background.
inline constexpr std::array<unsigned, 6> darkResourceColors{
    0xf1ca61, // CPU
    0x79aeff, // RAM
    0xba92f8, // Disk
    0xa6b3c4, // Network
    0x8bd76a, // GPU
    0x58d9cd, // VRAM
};
} // namespace procglass
