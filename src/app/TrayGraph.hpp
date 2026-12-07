#pragma once

#include "core/CpuHistory.hpp"

#include <array>
#include <cstdint>

namespace procglass {

// A fixed 30-second history with a one-pixel margin. The panel scales the finished icon.
struct TrayGraph {
    static constexpr int extent = 32;
    using Pixel = std::array<std::uint8_t, 4>; // Network byte order for StatusNotifierItem IconPixmap.
    std::array<Pixel, extent * extent> pixels{};

    void draw(const CpuHistory& history, Milliseconds end);
};

} // namespace procglass
