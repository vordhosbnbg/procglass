#include "collect/linux/SystemCpu.hpp"

#include <cstdio>
#include <iostream>
#include <memory>
#include <sstream>

bool logicalRows() {
    using namespace procglass;
    LogicalCpuCounters cores;
    auto read = [&](const std::string& rows) {
        const auto file = std::unique_ptr<FILE, decltype(&std::fclose)>{std::tmpfile(), std::fclose};
        if (!file || std::fputs(rows.c_str(), file.get()) < 0 || std::fflush(file.get()) != 0)
            return false;
        const auto path = "/proc/self/fd/" + std::to_string(fileno(file.get()));
        const auto aggregate = readSystemCpu(&cores, path.c_str());
        return aggregate && aggregate->busyTicks == 4 && aggregate->idleTicks == 6;
    };
    const std::string header = "cpu 1 1 2 6\n";
    std::string rows = header;
    // Cross multiple read boundaries. CPU numbers survive absent rows and reordering.
    for (int id = 1023; id >= 0; id -= 2)
        rows += "cpu" + std::to_string(id) + " 10 5 20 100 8 2 3 4 7 3\n";
    if (!read(rows + "intr " + std::string(32000, '0') + "\n") || cores.size() != 1024 || cores[0] ||
        cores[1]->busyTicks != 44 || cores[1023]->idleTicks != 108 || cores[1023]->stealTicks != 4)
        return false;
    for (const auto* invalid : {"cpu2 1 2 3\n", "cpu0 1 2 3 4\n", "cpu99999 1 2 3 4\n", "cpu1 1 2 3"})
        if (!read(header + "cpu0 1 2 3 4\n" + invalid) || !cores.empty())
            return false;
    return read(header + "cpu7 2 2 2 10\n") && cores.size() == 8 && !cores[0] && cores[7]->busyTicks == 6;
}

int main() {
    if (!logicalRows())
        return 1;
    std::istringstream first("cpu 10 5 20 100 8 2 3 4 7 3\ncpu0 0 0 0 0\n");
    std::istringstream second("cpu 15 5 20 113 10 2 3 4 9 3\n");
    const auto a = procglass::readCpuCounters(first);
    const auto b = procglass::readCpuCounters(second);
    if (!a || !b || a->busyTicks != 44 || a->idleTicks != 108 || a->stealTicks != 4 ||
        procglass::cpuBusyFraction(*a, *b) != 0.25 || procglass::cpuBusyFraction(*a, *a) ||
        procglass::cpuBusyFraction(*b, *a)) {
        std::cerr << "CPU accounting, reset, or zero-delta handling failed\n";
        return 1;
    }
    std::istringstream shortRow("cpu 2 3 4 5\n");
    const auto legacy = procglass::readCpuCounters(shortRow);
    if (!legacy || legacy->busyTicks != 9 || legacy->idleTicks != 5) {
        std::cerr << "Missing optional CPU fields should count as zero\n";
        return 1;
    }
    for (const char* row :
         {"cpu0 1 2 3 4", "cpu 1 2 3", "cpu -1 2 3 4", "cpu 1 2oops 3 4", "cpu 18446744073709551615 1 0 0"}) {
        std::istringstream input(row);
        if (procglass::readCpuCounters(input)) {
            std::cerr << "Accepted invalid row: " << row << '\n';
            return 1;
        }
    }
    return 0;
}
