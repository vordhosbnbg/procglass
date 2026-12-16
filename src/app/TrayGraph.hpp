#pragma once

#include "core/CpuHistory.hpp"
#include "core/GraphLayout.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace procglass {

class TrayGraph {
  public:
    static constexpr int minExtent = 16, maxExtent = 128, defaultExtent = 64;
    using Pixel = std::array<std::uint8_t, 4>; // Network byte order for StatusNotifierItem IconPixmap.

    explicit TrayGraph(int extent, Resource resource = Resource::cpu, bool light = false);
    [[nodiscard]] int extent() const {
        return extent_;
    }
    [[nodiscard]] std::span<const Pixel> pixels() const {
        return pixels_;
    }
    // Advance the capture clock and report whether any visible pixel changed.
    [[nodiscard]] bool advance(const CpuHistory& history, Milliseconds end);

    [[nodiscard]] bool advance(const HardwareHistory& history, GraphRow row, Milliseconds end);
    void reset();
    void setLightTheme(bool light);

  private:
    template <class Peak> bool advanceColumns(Milliseconds end, Peak peak);
    void drawColumn(int x);
    int extent_;
    Resource resource_;
    bool execution_{}, timedBusy_{};
    Pixel background_{}, trace_, fill_;
    std::vector<Pixel> pixels_;
    std::array<std::uint8_t, maxExtent - 2> heights_{}; // Zero represents a gap.
    std::optional<Milliseconds::rep> completed_;
};

} // namespace procglass
