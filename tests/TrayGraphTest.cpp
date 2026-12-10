#include "app/TrayGraph.hpp"

#include <algorithm>
#include <chrono>
#include <iostream>
#include <vector>

using namespace std::chrono_literals;

bool peaksGapsAndExpiration() {
    procglass::CpuHistory history(3);
    if (!history.append({0ms, 1s, 0.0}) || !history.append({2s, 2100ms, 0.5}) ||
        !history.append({2100ms, 2101ms, 1.0})) {
        return false;
    }
    procglass::TrayGraph graph{32};
    if (!graph.advance(history, 3s))
        return false;
    const auto pixel = [&](int x, int y) { return graph.pixels()[y * graph.extent() + x]; };
    const auto background = pixel(0, 0);
    if (pixel(28, 30) == background || pixel(28, 29) != background || pixel(29, 30) != background ||
        pixel(30, 1) != pixel(28, 30) || pixel(30, 30) == background) {
        std::cerr << "Tray pixels lost a short peak, a gap, or measured zero\n";
        return false;
    }
    if (!graph.advance(history, 33s))
        return false;
    for (const auto& p : graph.pixels()) {
        if (p != background) {
            std::cerr << "Expired samples still visible\n";
            return false;
        }
    }
    return true;
}

bool fixedColumnClock() {
    procglass::CpuHistory history(8);
    procglass::TrayGraph graph{64};
    if (!history.append({100ms, 101ms, 1.0}) || !history.append({484ms, 600ms, 0.5}) ||
        !history.append({600ms, 968ms, 0.0}) || !history.append({1250ms, 1500ms, 0.25}))
        return false;
    if (!graph.advance(history, 0ms) || graph.advance(history, 483ms) || !graph.advance(history, 484ms))
        return false;
    const auto pixels = graph.pixels();
    const std::vector old(pixels.begin(), pixels.end());
    if (pixels[64 + 62] == pixels[0] || pixels[64 + 61] != pixels[0])
        return false;
    if (graph.advance(history, 965ms) || !std::ranges::equal(pixels, old) || !graph.advance(history, 968ms))
        return false;
    for (int row = 1; row <= 62; ++row)
        for (int col = 1; col <= 61; ++col)
            if (pixels[row * 64 + col] != old[row * 64 + col + 1])
                return false;
    if (pixels[64 + 62] != pixels[0] || pixels[62 * 64 + 62] == pixels[0])
        return false;

    // A missed publication advances all completed columns in one update. At 30 seconds the clock has no drift.
    procglass::TrayGraph rebuilt{64};
    if (!graph.advance(history, 30500ms) || !rebuilt.advance(history, 30500ms) ||
        !std::ranges::equal(pixels, rebuilt.pixels()))
        return false;
    return graph.advance(history, 968ms) && rebuilt.advance(history, 968ms) &&
           std::ranges::equal(pixels, rebuilt.pixels());
}

int main() {
    if (!fixedColumnClock()) {
        std::cerr << "Tray column deadlines, retained pixels, or catch-up changed\n";
        return 1;
    }
    return peaksGapsAndExpiration() ? 0 : 1;
}
