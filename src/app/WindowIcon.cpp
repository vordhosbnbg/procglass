#include "app/WindowIcon.hpp"
#include <SDL3/SDL.h>
#include <array>
#include <cstdint>

namespace procglass {
namespace {
using Pixel = std::array<std::uint8_t, 4>;
constexpr int extent = 32;
constexpr auto iconPixels() {
    std::array<Pixel, extent * extent> pixels{};
    for (int y = 0; y < extent; ++y)
        for (int x = 0; x < extent; ++x) {
            // Supersample a static lens and its short trace for compositor and task-switcher sizes.
            int filled = 0, light = 0;
            for (int sy = 0; sy < 4; ++sy)
                for (int sx = 0; sx < 4; ++sx) {
                    const int px = x * 4 + sx, py = y * 4 + sy;
                    const int dx = px - 53, dy = py - 53, d2 = dx * dx + dy * dy;
                    const bool ring = d2 <= 45 * 45 && d2 >= 35 * 35;
                    const bool handle = px + py > 144 && px + py < 231 && px - py <= 7 && py - px <= 7;
                    const bool trace =
                        dx >= -28 && dx <= 28 &&
                        ((dx < -9 && dy >= 2 && dy <= 7) || (dx >= -13 && dx <= -7 && dy >= -14 && dy <= 7) ||
                         (dx >= -12 && dx <= 8 && dy >= -16 && dy <= -10) ||
                         (dx >= 3 && dx <= 9 && dy >= -14 && dy <= 13) || (dx >= 5 && dy >= 8 && dy <= 13));
                    filled += d2 <= 45 * 45 || handle;
                    light += ring || handle || trace;
                }
            if (filled)
                pixels[y * extent + x] = {static_cast<std::uint8_t>(27 + 115 * light / filled),
                                          static_cast<std::uint8_t>(43 + 177 * light / filled),
                                          static_cast<std::uint8_t>(48 + 159 * light / filled),
                                          static_cast<std::uint8_t>(255 * filled / 16)};
        }
    return pixels;
}
} // namespace
bool setWindowIcon(SDL_Window* window) {
    static auto pixels = iconPixels();
    auto* surface =
        SDL_CreateSurfaceFrom(extent, extent, SDL_PIXELFORMAT_RGBA32, pixels.data(), extent * sizeof(Pixel));
    if (!surface)
        return false;
    const bool ok = SDL_SetWindowIcon(window, surface);
    SDL_DestroySurface(surface);
    return ok;
}
} // namespace procglass
