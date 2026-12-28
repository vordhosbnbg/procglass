#include "app/TrayGraph.hpp"
#include "app/GpuReadout.hpp"
#include "app/ResourceColors.hpp"
#include "app/TrayReadings.hpp"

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
    const auto trace = pixel(28, 30);
    const auto fill = pixel(30, 2);
    if (trace == background || pixel(28, 29) != background || pixel(29, 30) != background || pixel(30, 1) != trace ||
        fill == trace || fill == background || pixel(30, 30) != fill || pixel(29, 31) != background) {
        std::cerr << "Tray pixels lost a one-pixel highlight, a short peak, a gap, or measured zero\n";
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
    if (graph.advance(history, 0ms) || graph.advance(history, 483ms) || !graph.advance(history, 484ms))
        return false;
    const auto pixels = graph.pixels();
    const std::vector old(pixels.begin(), pixels.end());
    if (pixels[64 + 62] == pixels[0] || pixels[64 + 61] != pixels[0])
        return false;
    if (graph.advance(history, 965ms) || !std::ranges::equal(pixels, old) || !graph.advance(history, 968ms))
        return false;
    // The new half-height reading adds a falling edge to the previous full-height column.
    const auto trace = old[64 + 62];
    for (int row = 1; row <= 62; ++row)
        for (int col = 1; col <= 61; ++col) {
            const auto expected = col == 61 && row <= 31 ? trace : old[row * 64 + col + 1];
            if (pixels[row * 64 + col] != expected)
                return false;
        }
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

bool verticalHighlights() {
    using namespace procglass;
    CpuHistory history(4);
    if (!history.append({0ms, 1s, 0.}) || !history.append({1s, 4s, 1.}) || !history.append({4s, 5s, .5}) ||
        !history.append({6s, 7s, 1.}))
        return false;
    TrayGraph graph{32};
    if (!graph.advance(history, 7s))
        return false;
    const auto pixel = [&](int x, int y) { return graph.pixels()[y * graph.extent() + x]; };
    for (const bool light : {false, true}) {
        graph.setLightTheme(light);
        const auto trace = pixel(24, 30);
        const auto fill = pixel(26, 30);
        if (trace == fill || fill == pixel(0, 0))
            return false;
        // Rise from zero, a flat top, then a drop to half height. Leave the gap and isolated peak alone.
        for (int y = 1; y <= 30; ++y)
            if (pixel(25, y) != trace || pixel(26, y) != (y == 1 ? trace : fill) ||
                pixel(27, y) != (y <= 15 ? trace : fill) || pixel(29, y) != pixel(0, 0) ||
                pixel(30, y) != (y == 1 ? trace : fill))
                return false;
    }

    // When the zero scrolls out, the rising edge at the left of the plateau must disappear.
    TrayGraph rebuilt(32, Resource::cpu, true);
    return graph.advance(history, 30s) && pixel(2, 30) == pixel(2, 1) && graph.advance(history, 31s) &&
           pixel(1, 30) != pixel(1, 1) && rebuilt.advance(history, 31s) &&
           std::ranges::equal(graph.pixels(), rebuilt.pixels());
}

bool unchangedPixelsStillAdvanceTheClock() {
    procglass::CpuHistory history(8);
    procglass::TrayGraph graph{32};
    if (!history.append({0ms, 30s, .50}) || !graph.advance(history, 30s))
        return false;
    const std::vector steady(graph.pixels().begin(), graph.pixels().end());
    // Distinct readings can quantize to the same height. A missing column is still visible on schedule.
    if (!history.append({30s, 31s, .51}) || graph.advance(history, 31s) ||
        !std::ranges::equal(steady, graph.pixels()) || graph.advance(history, 31999ms) || !graph.advance(history, 32s))
        return false;
    if (graph.pixels()[30 * 32 + 30] != graph.pixels()[0] || graph.pixels()[30 * 32 + 29] == graph.pixels()[0])
        return false;
    if (!history.append({32s, 33s, 0.}) || !graph.advance(history, 33s))
        return false;
    return graph.pixels()[30 * 32 + 30] != graph.pixels()[0] && graph.pixels()[30 * 32 + 29] == graph.pixels()[0] &&
           graph.pixels()[30 * 32 + 28] != graph.pixels()[0];
}

bool themePreservesCoverageAndCadence() {
    using namespace procglass;
    CpuHistory history(8);
    TrayGraph graph{32};
    if (!history.append({0ms, 1s, 0.}) || !history.append({2s, 3s, .75}) || !graph.advance(history, 3s))
        return false;
    const auto pixels = graph.pixels();
    const std::vector dark(pixels.begin(), pixels.end());
    const TrayGraph::Pixel darkBackground{255, 1, 2, 3}, lightBackground{255, 255, 255, 255};
    if (dark[0] != darkBackground || TrayGraph(32, Resource::cpu, true).pixels()[0] != lightBackground)
        return false;
    graph.setLightTheme(true);
    for (std::size_t i = 0; i < pixels.size(); ++i)
        if ((dark[i] == darkBackground) != (pixels[i] == lightBackground))
            return false;
    if (graph.advance(history, 3999ms))
        return false;
    graph.setLightTheme(false);
    if (!std::ranges::equal(pixels, dark) || !graph.advance(history, 4s))
        return false;
    TrayGraph rebuilt{32};
    return rebuilt.advance(history, 4s) && std::ranges::equal(pixels, rebuilt.pixels());
}

bool resourceHighlights() {
    using namespace procglass;
    CpuHistory history(1);
    if (!history.append({0ms, 1s, .5}))
        return false;
    // Use the same half-height column for every palette entry.
    for (const auto resource : defaultGraphOrder) {
        TrayGraph graph(32, resource);
        if (!graph.advance(history, 1s))
            return false;
        const auto pixels = graph.pixels();
        for (const bool light : {false, true, false}) {
            graph.setLightTheme(light);
            const auto& colors = light ? lightGraphColors : darkGraphColors;
            const auto trace = pixels[15 * 32 + 30];
            const unsigned rgb = (trace[1] << 16) | (trace[2] << 8) | trace[3];
            if (trace[0] != 255 || rgb != colors.resources[static_cast<unsigned>(resource)] ||
                pixels[14 * 32 + 30] != pixels[0] || pixels[16 * 32 + 30] == trace || pixels[16 * 32 + 30] == pixels[0])
                return false;
        }
    }
    return true;
}

bool hardwareSources() {
    using namespace procglass;
    HardwareHistory producer(8), published(8);
    producer.setPrimaryIoDevices(0, 0);
    HardwareInterval sample{.begin = 0ms, .end = 1s, .measured = {}};
    sample.measured[Metric::usedRam] = 50;
    sample.measured[Metric::ramTotal] = 100;
    sample.measured[Metric::diskRead] = sample.measured[Metric::diskWrite] = 0;
    sample.measured[Metric::receive] = sample.measured[Metric::transmit] = 0;
    sample.gpu.percent[0] = 25;
    sample.gpu.percent[1] = 75;
    if (!producer.append(sample))
        return false;
    producer.observeVram(1, 0ms, 1s, {2, 8}, {2, 8});
    producer.appendIo(Resource::disk, 1, {0ms, 1s, 32 * 1024., 32 * 1024.});
    producer.appendIo(Resource::network, 1, {0ms, 1s, 0, 0});
    producer.appendIo(Resource::network, 1, {1s, 2s, noReading, noReading});
    producer.publishTrayTo(published);

    auto pixel = [](const TrayGraph& graph, int x, int y) { return graph.pixels()[y * graph.extent() + x]; };
    auto reaches = [&](const TrayGraph& graph, int x, int top) {
        const auto background = pixel(graph, 0, 0);
        return pixel(graph, x, top) != background && pixel(graph, x, top - 1) == background;
    };
    TrayGraph ram(32, Resource::memory), gpu(32, Resource::gpu), vram(32, Resource::vram), disk(32, Resource::disk),
        network(32, Resource::network);
    if (!ram.advance(published, {Resource::memory}, 2s) || !reaches(ram, 29, 15) ||
        !gpu.advance(published, {Resource::gpu, 0}, 2s) || !reaches(gpu, 29, 23) ||
        !vram.advance(published, {Resource::vram, 1}, 2s) || !reaches(vram, 29, 23) ||
        !disk.advance(published, {Resource::disk, 1}, 2s) || !reaches(disk, 29, 28) ||
        !network.advance(published, {Resource::network, 1}, 2s) || !reaches(network, 29, 30) ||
        pixel(network, 30, 30) != pixel(network, 0, 0))
        return false;
    if (pixel(gpu, 29, 23) == pixel(vram, 29, 23) || gpu.advance(published, {Resource::gpu, 0}, 2100ms))
        return false;
    const std::array counters{GpuCounterInterval{900ms, 1s, .75, .1}, GpuCounterInterval{1s, 1100ms, .25, .5}};
    producer.observeGpuCounters(0, counters);
    producer.publishTrayTo(published);
    CpuHistory cpu(4);
    if (!gpu.advance(published, {Resource::gpu, 0}, 2s) || !reaches(gpu, 29, 8) ||
        latestReading(cpu, published, {Resource::gpu, 0}, 1s).value != .75)
        return false;
    producer.observeGpuCounters(GpuPercentages::capacity, {});
    producer.publishTrayTo(published);
    if (!gpu.advance(published, {Resource::gpu, 0}, 2s) || !reaches(gpu, 29, 23) ||
        latestReading(cpu, published, {Resource::gpu, 0}, 1s).value != .25)
        return false;
    producer.observeBusy(0, std::array{GaugeInterval{700ms, 900ms, 0, 0}});
    producer.publishTrayTo(published);
    if (!gpu.advance(published, {Resource::gpu, 0}, 1s) ||
        latestReading(cpu, published, {Resource::gpu, 0}, 1s).value != 0)
        return false;
    // The sample covering the first column boundary arrived after the hardware clock crossed it.
    producer.observeBusy(0, std::array{GaugeInterval{900ms, 1100ms, 1, 1}});
    producer.publishTrayTo(published);
    if (!gpu.advance(published, {Resource::gpu, 0}, 1200ms) || !reaches(gpu, 30, 1) ||
        std::isfinite(latestReading(cpu, published, {Resource::gpu, 0}, 1301ms).value))
        return false;
    gpu.reset();
    return gpu.advance(published, {Resource::gpu, 1}, 2100ms) && reaches(gpu, 29, 8) &&
           pixel(gpu, 30, 30) == pixel(gpu, 0, 0);
}

bool integratedGpu() {
    using namespace procglass;
    const DeviceNames devices{
        "", "", {{"Clock", false, "0", GpuMonitor::clock, 1200}, {"Engines", true, "1", GpuMonitor::engines}}};
    const auto graphs = resolveGraphs({}, devices);
    const auto gpu = graphs.rows[2];
    const auto clock = resolveGraphs({}, devices, 0).rows[2];
    if (!gpu.showsActivity() || gpu.slot != 1 || clock.monitor != GpuMonitor::clock || clock.maxClockMHz != 1200)
        return false;
    HardwareHistory history(3);
    GpuActivity first, last;
    first.clockMHz = 600;
    last.clockMHz = 1200;
    last.engines[2] = .75;
    last.watts = 1.5;
    history.observeActivity(0, 0s, 1s, first, last);
    history.observeActivity(1, 0s, 1s, first, last);
    TrayGraph mhz(32, Resource::gpu), busy(32, Resource::gpu);
    CpuHistory cpu(1);
    const auto memory = graphs.rows[3];
    history.observeGpuResident(1, 1048576, {100ms, 4100ms, false});
    TrayGraph buffers(32, Resource::vram);
    const auto sum = latestReading(cpu, history, memory, 1s);
    if (!memory.showsBuffers() || !buffers.advance(history, memory, 1s) || sum.value != 1048576 ||
        sum.unit != Unit::bytes || std::isfinite(latestReading(cpu, history, memory, 4100ms).value))
        return false;
    history.setTimedActivity(1);
    if (latestReading(cpu, history, gpu, 1100ms).value != .75 ||
        std::isfinite(latestReading(cpu, history, gpu, 2001ms).value) ||
        std::isfinite(history.valueAt(Metric::gpuBusy, 1100ms, 1)))
        return false;
    history.setTimedActivity(GpuPercentages::capacity);
    const auto reading = latestReading(cpu, history, clock, 1s);
    unsigned fields{};
    std::string label;
    visitGpuFields(history.activityAt(0, 1ms), false, [&](std::string_view name, const Label& v) {
        ++fields;
        if (name == "Clock" || name == "GPU power")
            label += v.data();
    });
    return fields == 3 && label == "600 MHz1.50 W" && reading.value == 1200 && reading.unit == Unit::megahertz &&
           latestReading(cpu, history, gpu, 1s).value == .75 && mhz.advance(history, clock, 1s) &&
           busy.advance(history, gpu, 1s) && mhz.pixels()[32 * 8 + 30] == mhz.pixels()[0] &&
           busy.pixels()[32 * 8 + 30] != busy.pixels()[0] && !std::isfinite(latestReading(cpu, history, gpu, 2s).value);
}

int main() {
    if (!integratedGpu())
        return 1;
    if (!verticalHighlights()) {
        std::cerr << "Tray step highlights crossed a gap, missed a transition, or survived scrolling out\n";
        return 1;
    }
    if (!fixedColumnClock()) {
        std::cerr << "Tray column deadlines, retained pixels, or catch-up changed\n";
        return 1;
    }
    if (!unchangedPixelsStillAdvanceTheClock()) {
        std::cerr << "Suppressing unchanged tray bitmaps shifted a later visible update\n";
        return 1;
    }
    if (!themePreservesCoverageAndCadence()) {
        std::cerr << "Changing the tray theme moved the graph or lost its coverage\n";
        return 1;
    }
    if (!resourceHighlights()) {
        std::cerr << "Tray highlights must use the resource color in each theme\n";
        return 1;
    }
    if (!hardwareSources()) {
        std::cerr << "Tray hardware scaling, device binding, colors or missing samples changed\n";
        return 1;
    }
    return peaksGapsAndExpiration() ? 0 : 1;
}
