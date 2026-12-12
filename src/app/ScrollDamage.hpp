#pragma once

#include "core/GraphLayout.hpp"
#include <array>
#include <imgui.h>
#include <span>

namespace procglass {
struct ScrollDamage {
    static constexpr auto capacity = GraphLayout::limit + 1; // The plots and time ruler.
    std::array<ImVec4, capacity> bounds;
    unsigned count{};

    [[nodiscard]] std::span<const ImVec4> rectangles() const {
        return std::span(bounds).first(count);
    }
};
} // namespace procglass
