#include "collect/linux/SystemCpu.hpp"

#include <iostream>
#include <sstream>

int main() {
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
