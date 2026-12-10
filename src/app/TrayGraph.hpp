#pragma once

#include "core/CpuHistory.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace procglass {

class TrayGraph {
  public:
    static constexpr int minExtent = 16, maxExtent = 128;
    static constexpr std::array defaultExtents{32, 48, 64};
    using Pixel = std::array<std::uint8_t, 4>; // Network byte order for StatusNotifierItem IconPixmap.

    explicit TrayGraph(int extent);
    [[nodiscard]] int extent() const {
        return extent_;
    }
    [[nodiscard]] std::span<const Pixel> pixels() const {
        return pixels_;
    }
    [[nodiscard]] bool advance(const CpuHistory& history, Milliseconds end);

  private:
    int extent_;
    std::vector<Pixel> pixels_;
    std::optional<Milliseconds::rep> completed_;
};

} // namespace procglass
