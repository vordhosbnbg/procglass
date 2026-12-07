#include "app/TrayGraph.hpp"

#include <chrono>
#include <iostream>

using namespace std::chrono_literals;

int main() {
    procglass::CpuHistory history(3);
    if (!history.append({0ms, 1s, 0.0}) || !history.append({2s, 2100ms, 0.5}) ||
        !history.append({2100ms, 2101ms, 1.0})) {
        return 1;
    }
    procglass::TrayGraph graph;
    graph.draw(history, 3s);
    const auto pixel = [&](int x, int y) { return graph.pixels[y * graph.extent + x]; };
    const auto background = pixel(0, 0);
    if (pixel(28, 30) == background || pixel(28, 29) != background || pixel(29, 30) != background ||
        pixel(30, 1) != pixel(28, 30) || pixel(30, 30) == background) {
        std::cerr << "Tray pixels lost a short peak, a gap, or measured zero\n";
        return 1;
    }
    graph.draw(history, 33s);
    for (const auto& p : graph.pixels) {
        if (p != background) {
            std::cerr << "Expired samples still visible\n";
            return 1;
        }
    }
    return 0;
}
