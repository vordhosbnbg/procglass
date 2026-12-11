#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include "collect/CpuCapture.hpp"
#include "collect/windows/CaptureClock.hpp"
#include "collect/windows/CpuSampler.hpp"
#include <windows.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <new>

namespace {
std::atomic<unsigned> allocations{};
std::atomic<bool> countAllocations{};
} // namespace
void* operator new(std::size_t size) {
    if (countAllocations.load(std::memory_order_relaxed))
        allocations.fetch_add(1, std::memory_order_relaxed);
    if (auto* memory = std::malloc(size ? size : 1))
        return memory;
    throw std::bad_alloc();
}
void operator delete(void* memory) noexcept {
    std::free(memory);
}
void* operator new[](std::size_t size) {
    return ::operator new(size);
}
void operator delete[](void* memory) noexcept {
    ::operator delete(memory);
}
void operator delete(void* memory, std::size_t) noexcept {
    ::operator delete(memory);
}
void operator delete[](void* memory, std::size_t) noexcept {
    ::operator delete(memory);
}

int main() {
    using namespace procglass;
    using namespace std::chrono_literals;
    windows::CaptureClock clock;
    windows::CpuSampler sampler;
    LogicalCpuCounters logical;
    CpuCounters first{}, second{};
    if (!sampler.read(first, &logical))
        return 1;
    const auto source = sampler.source();
    const auto online = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    if (!online || source == windows::CpuSource::unavailable)
        return 1;
    if (source == windows::CpuSource::performanceCounters) {
        unsigned measured = 0;
        CpuCounters sum{};
        for (const auto& core : logical)
            if (core) {
                ++measured;
                sum.busyTicks += core->busyTicks;
                sum.idleTicks += core->idleTicks;
            }
        if (measured != online || sum.busyTicks != first.busyTicks || sum.idleTicks != first.idleTicks)
            return 1;
    } else if (GetActiveProcessorGroupCount() != 1 || !logical.empty())
        return 1;

    CpuCapture capture({}, windows::CpuSampler::ticksPerSecond);
    HardwareReading hardware;
    hardware.memory = windows::readMemory();
    if (!hardware.memory || hardware.memory->anonymousResidentBytes)
        return 1;
    const auto before = clock.now();
    capture.observe(before.boot, before.awake, first, hardware, {}, logical);
    Sleep(120);
    if (!sampler.read(second, &logical) || sampler.source() != source)
        return 1;
    const auto after = clock.now();
    const auto fraction = cpuBusyFraction(first, second);
    if (!fraction || !std::isfinite(*fraction) || *fraction < 0 || *fraction > 1 || after.boot <= before.boot ||
        after.awake <= before.awake || after.awake > after.boot + 2ms)
        return 1;
    hardware.memory = windows::readMemory();
    capture.observe(after.boot, after.awake, second, hardware, {}, logical);
    const auto sampleTime = before.boot + (after.boot - before.boot) / 2;
    if (capture.snapshot().history.summarize(before.boot, after.boot).covered != after.boot - before.boot ||
        !std::isfinite(capture.snapshot().hardware.valueAt(Metric::usedRam, sampleTime, 0)) ||
        std::isfinite(capture.snapshot().hardware.valueAt(Metric::residentAnon, sampleTime, 0)))
        return 1;

    // Warm discovery buffers before counting only first-party C++ allocations.
    for (unsigned i = 0; i < 3; ++i)
        if (!sampler.read(second, &logical))
            return 1;
    allocations = 0;
    countAllocations = true;
    bool valid = true;
    for (unsigned i = 0; i < 16; ++i)
        valid &= sampler.read(second, &logical) && windows::readMemory().has_value();
    countAllocations = false;
    if (!valid || allocations != 0)
        return 1;
    std::printf("Native CPU source=%u, online=%lu, logical width=%zu, warm allocations=%u\n",
                static_cast<unsigned>(source), online, logical.size(), allocations.load());
}
