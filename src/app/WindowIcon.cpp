#include "app/WindowIcon.hpp"
#include <SDL3/SDL.h>
#include <array>
#include <memory>
#include <span>
#include <string_view>

namespace procglass {
namespace {
#include "WindowIconData.inc"

auto loadIcon(std::span<const unsigned char> bytes) {
    return std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)>{
        SDL_LoadPNG_IO(SDL_IOFromConstMem(bytes.data(), bytes.size()), true), SDL_DestroySurface};
}
} // namespace

bool setWindowIcon(SDL_Window* window) {
    // SDL's X11 backend publishes only the primary image. Wayland advertises
    // alternates as multiples of its logical size. Use a switcher-sized base
    // because KWin also scales that logical image for its large previews.
    const bool multipleSizes = std::string_view{SDL_GetCurrentVideoDriver()} == "wayland";
    auto primary = loadIcon(multipleSizes ? images.front() : images.back());
    if (!primary)
        return false;
    if (multipleSizes) {
        for (auto bytes : std::span{images}.subspan(1)) {
            auto image = loadIcon(bytes);
            if (!image || !SDL_AddSurfaceAlternateImage(primary.get(), image.get()))
                return false;
        }
    }
    return SDL_SetWindowIcon(window, primary.get());
}
} // namespace procglass
