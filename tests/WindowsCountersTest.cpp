#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include "collect/CpuCapture.hpp"
#include "collect/windows/CaptureClock.hpp"
#include "collect/windows/CpuSampler.hpp"
#include "collect/windows/GpuSampler.hpp"
#include "collect/windows/IoSampler.hpp"
#include <winsock2.h>
#include <ws2ipdef.h>

#include <windows.h>

#include <iphlpapi.h>
#include <netioapi.h>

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

namespace {
bool checkIo() {
    using namespace procglass;
    DeviceNames devices;
    windows::IoSampler sampler(devices);
    if (devices.disks.size() > DeviceNames::maxIoDevices || devices.interfaces.size() > DeviceNames::maxIoDevices)
        return false;
    for (const auto* sources : {&devices.disks, &devices.interfaces})
        for (std::size_t i = 0; i < sources->size(); ++i) {
            if ((*sources)[i].name.empty() || (*sources)[i].id.empty())
                return false;
            for (std::size_t j = 0; j < i; ++j)
                if ((*sources)[i].id == (*sources)[j].id)
                    return false;
        }
    IoCounters disks, interfaces;
    disks.fill(DeviceCounters{1, 2, 3});
    interfaces.fill(DeviceCounters{1, 2, 3});
    TrackingSources selected;
    allocations = 0;
    countAllocations = true;
    sampler.read(selected, disks, interfaces);
    countAllocations = false;
    if (allocations != 0)
        return false;
    for (std::size_t i = 0; i < disks.size(); ++i)
        if (disks[i] || interfaces[i])
            return false;

    selected.disks.set();
    selected.interfaces.set();
    for (unsigned i = 0; i < 3; ++i)
        sampler.read(selected, disks, interfaces);
    allocations = 0;
    countAllocations = true;
    for (unsigned i = 0; i < 16; ++i)
        sampler.read(selected, disks, interfaces);
    countAllocations = false;
    if (allocations != 0)
        return false;
    unsigned measuredDisks{}, measuredInterfaces{};
    for (std::size_t i = 0; i < disks.size(); ++i) {
        if ((i >= devices.disks.size() && disks[i]) || (i >= devices.interfaces.size() && interfaces[i]))
            return false;
        measuredDisks += disks[i].has_value();
        measuredInterfaces += interfaces[i].has_value();
        if (interfaces[i]) {
            MIB_IF_ROW2 reference{};
            reference.InterfaceLuid.Value = interfaces[i]->identity;
            if (GetIfEntry2(&reference) != NO_ERROR || reference.InOctets < interfaces[i]->read ||
                reference.OutOctets < interfaces[i]->written)
                return false;
        }
    }
    selected.disks.reset();
    selected.interfaces.reset();
    selected.disks[0] = selected.interfaces[0] = true;
    sampler.read(selected, disks, interfaces);
    for (std::size_t i = 1; i < disks.size(); ++i)
        if (disks[i] || interfaces[i])
            return false;
    const auto coverage = sampler.coverage();
    std::printf("Native I/O: disk counters=%u, network discovery=%u, measured=%u/%zu disks and %u/%zu interfaces, "
                "omitted=%u/%u, warm allocations=%u\n",
                coverage.diskCountersAvailable, coverage.interfacesDiscovered, measuredDisks, devices.disks.size(),
                measuredInterfaces, devices.interfaces.size(), coverage.omittedDisks, coverage.omittedInterfaces,
                allocations.load());
    return true;
}
bool checkGpu() {
    using namespace procglass;
    std::vector<GpuAdapter> adapters;
    windows::GpuSampler sampler(adapters);
    if (adapters.size() > GpuPercentages::capacity)
        return false;
    TrackingSources source;
    GpuPercentages gpu;
    VramReadings memory;
    gpu.percent.fill(0);
    memory.fill({0, 1});
    sampler.read(source, gpu, memory);
    for (unsigned i = 0; i < GpuPercentages::capacity; ++i)
        if (std::isfinite(gpu.fraction(i)) || memory[i].total != VramReading::missing ||
            memory[i].used != VramReading::missing)
            return false;
    const auto disabled = sampler.temperatures(source);
    for (auto value : disabled.gpus)
        if (std::isfinite(value))
            return false;
    source.gpuBusy.set();
    source.vram.set();
    sampler.read(source, gpu, memory);
    allocations = 0;
    countAllocations = true;
    Temperatures temperatures;
    for (unsigned i = 0; i < 16; ++i) {
        sampler.read(source, gpu, memory);
        temperatures = sampler.temperatures(source);
    }
    countAllocations = false;
    if (allocations != 0 || std::isfinite(temperatures.cpu))
        return false;
    for (std::size_t i = 0; i < temperatures.gpus.size(); ++i) {
        const auto value = temperatures.gpus[i];
        if (std::isfinite(value) && (i >= adapters.size() || value < 0 || value > 120))
            return false;
    }
    for (unsigned i = 0; i < GpuPercentages::capacity; ++i) {
        if (i >= adapters.size() && (std::isfinite(gpu.fraction(i)) || memory[i].total != VramReading::missing))
            return false;
        if (memory[i].total != VramReading::missing && memory[i].used > memory[i].total)
            return false;
        if (i < adapters.size()) {
            if (!adapters[i].id.starts_with("nvml:GPU-"))
                return false;
            std::printf("GPU slot %u: utilization=%g, VRAM=%.1f/%.1f MiB\n", i, gpu.fraction(i),
                        memory[i].value(Metric::vramUsed) / 1048576.0, memory[i].value(Metric::vramTotal) / 1048576.0);
        }
    }
    std::printf("Native GPU: %zu NVML adapters, warm allocations=%u\n", adapters.size(), allocations.load());
    return true;
}
} // namespace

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
    if (!checkIo() || !checkGpu())
        return 1;
}
