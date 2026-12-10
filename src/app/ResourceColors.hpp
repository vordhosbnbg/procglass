#pragma once

#include <array>

namespace procglass {
struct GraphColors {
    unsigned background;
    std::array<unsigned, 6> resources; // RGB colors in Resource order.
};
inline constexpr GraphColors darkGraphColors{0x010203, {0xf1ca61, 0x79aeff, 0xba92f8, 0xa6b3c4, 0x8bd76a, 0x58d9cd}};
inline constexpr GraphColors lightGraphColors{0xffffff, {0x866100, 0x225daf, 0x7543a7, 0x4d6073, 0x2e6d35, 0x006e68}};
} // namespace procglass
