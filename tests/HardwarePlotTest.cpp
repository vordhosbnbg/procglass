#include "app/HardwarePlot.hpp"
#include <chrono>
#include <cmath>

using namespace std::chrono_literals;
using namespace procglass;
int main() {
    HardwareHistory history(300);
    for (int i = 0; i < 80; ++i) {
        if (i >= 30 && i < 40)
            continue;
        HardwareInterval interval{i * 1s, (i + 1) * 1s, {}};
        interval.measured[Metric::diskRead] = i == 22 ? 64000000 : 1000000;
        interval.measured[Metric::ioStall] = i == 66 ? .75 : .01;
        if (!history.append(interval))
            return 1;
    }
    HardwarePlot plot;
    plot.prepare(history, 80s, {0s, 80s}, 8);
    const auto disk = plot.spans(Metric::diskRead), stall = plot.spans(Metric::ioStall);
    if (disk.size() != 3 || disk[1].first != 2 || disk[1].past != 3 || disk[1].peak != 64000000 || disk[2].first != 4 ||
        stall.size() != 4 || stall[2].first != 6 || stall[2].peak != .75 || !plot.spans(Metric::cpuStall).empty())
        return 1;
    plot.prepare(history, 80s, {20s, 25s}, 100);
    auto zoomed = plot.spans(Metric::diskRead);
    if (zoomed.size() != 3 || zoomed[1].first != 40 || zoomed[1].past != 60 || !history.at(22500ms) || history.at(35s))
        return 1;
}
