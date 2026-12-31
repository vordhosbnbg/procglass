#include "collect/linux/HardwareCounters.hpp"

#include <chrono>

int main() {
    using namespace std::chrono_literals;
    using namespace procglass;
    constexpr auto disk = "8 1 sda1 12 0 999 3 10 0 299 0\n"
                          "8 0 sda 11 0 1000 3 15 0 500 0 0 100 0\n"
                          "8 16 sdb 9 0 5000 0 2 0 4 0";
    const auto first = diskCounters(disk, "sda");
    const auto last = diskCounters("8 0 sda 12 0 1100 4 3 0 700 5", "sda");
    if (!first || !last || diskCounters(disk, "sd") || diskCounters("8 0 sda 1 0 2 0 2", "sda"))
        return 1;
    if (first->read != 512000 || first->written != 256000 || diskStatCounters("0 0 36028797018963968 0 0 0 0", 1) ||
        diskStatCounters("0 0 0 0 0 0 36028797018963968", 1))
        return 1;
    const auto rate = transferRates(*first, *last, 500ms);
    if (!rate || rate->readBytesPerSecond != 102400 || rate->writtenBytesPerSecond != 204800)
        return 1;
    auto replaced = *last;
    ++replaced.generation;
    const auto otherDisk = diskCounters(disk, "sdb");
    if (!otherDisk || transferRates(*first, replaced, 1s) || transferRates(*last, *first, 1s) ||
        transferRates(*first, *otherDisk, 1s))
        return 1;
    constexpr auto interfaces = "Inter-| Receive | Transmit\n lo: 800 2 0 0 0 0 0 0 800 2 0 0 0 0 0 0\n"
                                "  enp3s0: 140 4 0 0 0 0 0 0 240 3 0 0 0 0 0 0\n";
    const auto net = networkCounters(interfaces, "enp3s0", 3);
    const auto newInterface = networkCounters(interfaces, "enp3s0", 5);
    if (!net || !newInterface || net->read != 140 || net->written != 240 || transferRates(*net, *newInterface, 1s) ||
        networkCounters(interfaces, "enp3", 3) || networkCounters(interfaces, "lo", 0))
        return 1;
    const auto memory = memoryReading("Cached: 32 kB\nMemTotal: 1000 kB\nMemAvailable: 600 kB\nAnonPages: 350 kB\n");
    if (!memory || memory->totalBytes != 1024000 || memory->availableBytes != 614400 ||
        memory->anonymousResidentBytes != 358400 || memoryReading("MemTotal: 1000 kB\nMemFree: 600 kB\n") ||
        memoryReading("MemTotal: 1000 B\nMemAvailable: 2 kB\nAnonPages: 1 kB\n"))
        return 1;
    constexpr auto ram = "MemTotal: 1000 kB\nMemAvailable: 600 kB\nAnonPages: 350 kB\n";
    const auto swapped = memoryReading(std::string(ram) + "SwapCached: 2 kB\nSwapTotal: 16 kB\nSwapFree: 4 kB\n");
    const auto disabled = memoryReading(std::string(ram) + "SwapFree: 0 kB\nSwapTotal: 0 kB\n");
    if (memory->swap || !swapped || !swapped->swap || swapped->swap->usedBytes != 12288 ||
        swapped->swap->totalBytes != 16384 || !disabled || !disabled->swap || disabled->swap->totalBytes)
        return 1;
    for (auto fields : {"SwapTotal: 5 kB\n", "SwapTotal: 1 kB\nSwapFree: 2 kB\n", "SwapTotal: 5 B\nSwapFree: 0 kB\n"}) {
        const auto invalid = memoryReading(std::string(ram) + fields);
        if (!invalid || invalid->swap)
            return 1;
    }
    const auto swap = swapCounters("pgpgin 999\npswpout 2\npswpin 0\n", 16384);
    if (!swap || swap->read || swap->written != 32768 || swapCounters("pswpin 3\n", 4096) ||
        swapCounters("pswpout 0\npswpin 1", -1) || swapCounters("pswpin 18446744073709551615\npswpout 2", 4096))
        return 1;
    const auto psi = pressureMicros("full avg10=0 total=300\nsome avg10=9.9 total=123456\n");
    if (psi != 123456 || pressureMicros("full total=500") || pressureMicros("some total=broken") ||
        stallFraction(100, 250100, 500ms) != 0.5 || stallFraction(5, 0, 1s) || stallFraction(0, 5000000, 1s) ||
        stallFraction(0, 0, 1s) != 0.0)
        return 1;
    return 0;
}
