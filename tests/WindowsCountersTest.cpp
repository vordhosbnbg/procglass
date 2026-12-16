#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include "collect/CpuCapture.hpp"
#include "collect/windows/BusySamples.hpp"
#include "collect/windows/CaptureClock.hpp"
#include "collect/windows/CpuSampler.hpp"
#include "collect/windows/GpuSampler.hpp"
#include "collect/windows/IoSampler.hpp"
#include "collect/windows/NvidiaDirectRecords.hpp"
#include "collect/windows/NvidiaPm.hpp"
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
bool checkBusyClock() {
    using namespace procglass;
    using namespace std::chrono_literals;
    constexpr std::uint64_t epoch = 1797383700000000;
    windows::detail::BusySamples driver;
    driver.start({0ms, 0ms}, epoch);
    const auto sample = [&](unsigned t, unsigned percent) { driver.accept(epoch + t, percent, epoch + 5000000); };
    sample(0, 60); // backlog predating this recording
    sample(100000, 85);
    sample(300000, 0);
    sample(300000, 90);
    sample(500000, 100);
    const auto batch = driver.readings();
    if (batch.size() != 2 || !driver.readings(500ms).empty() || driver.readings(300ms).size() != 1 ||
        batch[0].begin != 100ms || batch[0].end != 300ms || batch[0].first != 0 || batch[1].begin != 300ms ||
        batch[1].end != 500ms || batch[1].first != 1)
        return false;
    driver.start({1s, 1s}, epoch + 1000000);
    if (!driver.readings().empty() || driver.cursor() != epoch + 500000)
        return false;
    sample(500228, 90); // extra sample less than 1 ms later
    sample(700000, 25);
    sample(1100000, 40); // missed one timestamp
    sample(1300000, 75);
    const auto next = driver.readings();
    if (next.size() != 2 || next[0].first != .25 || next[1].begin != 1100ms || next[1].first != .75)
        return false;
    driver.start({2s, 1s}, epoch + 2000000); // suspend
    sample(2100000, 55);
    if (!driver.readings().empty())
        return false;
    driver.start({2200ms, 1200ms}, epoch + 3200000); // UTC adjustment
    sample(3300000, 0);
    sample(3500000, 101); // invalid breaks continuity
    sample(3700000, 20);
    sample(3900000, 50);
    const auto final = driver.readings();
    if (final.size() != 1 || final.front().begin != 2700ms || final.front().end != 2900ms)
        return false;
    driver.start({3s, 2s}, epoch + 4000000);
    driver.accept(epoch + 4300000, 40, epoch + 4100000); // driver ahead of the query
    sample(4300000, 40);
    if (!driver.readings().empty())
        return false;
    sample(4500000, 25);
    if (driver.readings().size() != 1 || driver.readings()[0].begin != 3300ms)
        return false;
    driver.reset();
    return !driver.cursor() && driver.readings().empty();
}
bool checkBusyDelivery() {
    using namespace procglass;
    using namespace std::chrono_literals;
    constexpr std::uint64_t epoch = 1797383700000000;
    windows::detail::BusySamples driver;
    driver.start({0ms, 0ms}, epoch);
    driver.start({498ms, 498ms}, epoch + 500000);
    driver.accept(epoch + 100000, 10, epoch + 500000);
    driver.accept(epoch + 300000, 0, epoch + 500000);
    driver.accept(epoch + 500000, 100, epoch + 500000);
    driver.finish({499ms, 499ms}, epoch + 500000);
    auto batch = driver.readings();
    if (batch.size() != 1 || batch.front().end != 300ms || batch.front().first != 0 ||
        driver.cursor() != epoch + 500000)
        return false;
    driver.start({599ms, 599ms}, epoch + 600000);
    batch = driver.readings(); // even when NVML has nothing new
    if (batch.size() != 1 || batch.front().begin != 300ms || batch.front().end != 500ms || batch.front().first != 1)
        return false;
    driver.start({699ms, 699ms}, epoch + 700000);
    driver.accept(epoch + 500000, 50, epoch + 700000); // repeated
    driver.accept(epoch + 700000, 20, epoch + 700000);
    driver.finish({699ms, 699ms}, epoch + 700000);
    if (!driver.readings().empty())
        return false;
    driver.start({799ms, 799ms}, epoch + 800000);
    driver.accept(epoch + 900000, 10, epoch + 901000);
    driver.finish({900ms, 900ms}, epoch + 901000);
    batch = driver.readings();
    if (batch.size() != 2 || batch[0].begin != 500ms || batch[0].end != 700ms || batch[1].begin != 700ms ||
        batch[1].end != 900ms)
        return false;
    driver.start({1099ms, 1099ms}, epoch + 1100000);
    driver.accept(epoch + 1100000, 80, epoch + 1100000);
    driver.finish({1099ms, 1099ms}, epoch + 1100000);
    driver.start({2099ms, 1199ms}, epoch + 2100000); // suspend drops the pending sample
    if (!driver.readings().empty())
        return false;
    driver.accept(epoch + 2300000, 10, epoch + 2500000);
    driver.accept(epoch + 2500000, 20, epoch + 2500000);
    driver.finish({2100ms, 1200ms}, epoch + 2500000); // UTC changed during query
    return !driver.cursor() && driver.readings().empty();
}
bool checkDirectCounters() {
    using namespace procglass;
    using namespace std::chrono_literals;
    using windows::detail::Calibration;
    using windows::detail::DirectDecoder;
    constexpr std::uint64_t gpu = 15'000'000'000, qpc = 8'000'000'000;
    constexpr auto tick = DirectDecoder::period;
    constexpr Calibration origin{gpu, qpc};
    const auto record = [](unsigned n) {
        DirectDecoder::Record data{};
        size_t i{};
        for (unsigned id = 0; id < 256; ++id)
            if (ga102::expectedIds[id / 64] & (1ull << (id % 64)))
                data[i++] = {0, (0x0a0100u + id) << 8, 100, 0, 0, 0, n};
        for (unsigned part = 0; part < 12; ++part)
            data[i++] = {0, (0x0c0102u + (part / 2) * 32 + part % 2) << 8, 20, 10, 0, 0, n};
        const auto time = gpu + n * tick - 20'000'000;
        data[i] = {0, 0x0e00ff00, 0, 0, n, 0, static_cast<unsigned>(time), static_cast<unsigned>(time >> 32)};
        return data;
    };
    const auto bytes = [](const DirectDecoder::Record& row) {
        return std::span(reinterpret_cast<const unsigned char*>(row.data()), sizeof(row));
    };
    DirectDecoder stream({}, origin);
    allocations = 0;
    countAllocations = true;
    bool ok = true;
    Milliseconds last{};
    for (unsigned i = 1; i <= 3001 && ok; ++i) {
        const auto data = record(i);
        // Deliver the final bytes one poll late. Keep the original edge
        // and normalize against GPU time despite a slow QPC clock.
        const auto split = i == 1410 ? 2752u : i % sizeof(data);
        const auto now = Milliseconds{100 * i};
        const Calibration stamp{gpu + tick * i, qpc + (tick - 300) * i};
        const auto start = stream.drain({now, now}, stamp, bytes(data).first(split));
        const auto end = stream.drain({now + 50ms, now + 50ms}, {stamp.gpuNs + tick / 2, stamp.qpcNs + tick / 2},
                                      bytes(data).subspan(split));
        ok = start && start->empty() && end && end->size() == (i == 1 ? 0u : 1u);
        if (!ok || i == 1)
            continue;
        const auto& row = end->front();
        ok = row.begin == (i == 2 ? 79ms : last) && row.end <= now - 20ms && row.end >= now - 22ms &&
             std::abs(row.execution - 80 * 100 * 128 / 2'150'400'000'000.) < 1e-14 &&
             std::abs(row.bandwidth - 12 * 30 * 128 / 91'209'600'000.) < 1e-14;
        last = row.end;
    }
    countAllocations = false;
    if (!ok || allocations)
        return false;
    const auto initial = record(1);
    auto bad = initial;
    bad[0] = bad[1];
    if (ga102::decode(bad))
        return false;
    bad[0] = {0, 0x08010e00, 0, 0, 0, 0, 1};
    if (ga102::decode(bad))
        return false;
    DirectDecoder fresh({}, origin);
    const auto first = fresh.drain({100ms, 100ms}, {gpu + tick, qpc + tick}, bytes(initial));
    if (!first || !first->empty())
        return false;
    const Calibration next{gpu + 2 * tick, qpc + 2 * tick};
    const windows::ClockReading now{200ms, 200ms};
    // Each error terminates its session. Copy only the clean baseline.
    auto changed = record(2);
    ++changed.back()[6];
    auto check = [&](windows::ClockReading at, Calibration pair, const auto& data) {
        auto copy = fresh;
        return !copy.drain(at, pair, bytes(data));
    };
    return check(now, next, initial) && check(now, next, record(3)) && check(now, next, changed) &&
           check({200ms, 100ms}, next, record(2)) && check(now, origin, record(2)) &&
           check(now, {next.gpuNs + 1, next.qpcNs}, record(2));
}

bool checkPmHistory() {
    using namespace procglass;
    using namespace std::chrono_literals;
    using windows::detail::NvidiaPm;
    using windows::detail::PmReading;
    constexpr std::uint64_t base = 62'100'000'000'000;
    constexpr std::uint64_t period = 99'997'720;
    constexpr auto reading = [](unsigned n) {
        return PmReading{base + n * period, base + (n + 1) * period, n % 2 ? 26'877'100'032. : 0., 4'294'967'296.};
    };
    constexpr auto origin = windows::ClockReading{17ms, 11ms};
    NvidiaPm pm(origin, base);
    HardwareHistory producer(3001), reader(3001);
    bool valid = true;
    for (unsigned n = 1; n <= 3100; ++n) {
        const auto raw = reading(n);
        const auto elapsed = Milliseconds{static_cast<Milliseconds::rep>((raw.endNs - base) / 1'000'000)} + 25ms;
        const auto sample = pm.accept({origin.boot + elapsed, origin.awake + elapsed}, raw.endNs + 25'000'000, raw);
        if (!sample) {
            countAllocations = false;
            return false;
        }
        producer.observeGpuCounters(1, std::span(&*sample, 1));
        if (n == 1 || n == 3000) {
            producer.publishTrayTo(reader);
            if (n == 1) {
                allocations = 0;
                countAllocations = true;
            }
        }
        valid &= sample->end <= origin.boot + elapsed;
        valid &= std::abs(sample->bandwidth - raw.bytes * 1e9 / period / NvidiaPm::bytesPerSecond) < 1e-12;
        valid &= producer.valueAt(Metric::gpuExecution, sample->begin, 1) == sample->execution;
        valid &= !std::isfinite(producer.valueAt(Metric::gpuExecution, sample->begin, 0));
        if (n == 3000)
            valid &= sample->end == 300110ms && allocations == 0;
    }
    countAllocations = false;
    const auto first = reader.valueAt(Metric::gpuExecution, 120ms, 1);
    if (!valid || allocations || !(first > 0) || std::isfinite(producer.valueAt(Metric::gpuExecution, 120ms, 1)) ||
        reader.valueAt(Metric::gpuExecution, 220ms, 1) != 0 ||
        std::isfinite(reader.valueAt(Metric::gpuExecution, 300120ms, 1)))
        return false;
    NvidiaPm batch(origin, base);
    const auto now = windows::ClockReading{1017ms, 1011ms};
    const auto delivered = base + 1'000'000'000;
    auto bad = reading(4);
    bad.beginNs -= period;
    if (!batch.accept(now, delivered, reading(1)) || batch.accept(now, delivered, reading(1)) ||
        !batch.accept(now, delivered, reading(3)) || batch.accept(now, delivered, bad) ||
        batch.accept(now, delivered, reading(10)))
        return false;
    bad = reading(4);
    bad.bytes = noReading;
    if (batch.accept(now, delivered, bad))
        return false;
    bad.bytes = -1;
    if (batch.accept(now, delivered, bad))
        return false;
    bad.bytes = 0;
    bad.instructions = NvidiaPm::instructionsPerSecond;
    if (batch.accept(now, delivered, bad))
        return false;
    const auto next = batch.accept(now, delivered, reading(6));
    if (!next || next->begin != 616ms || next->end != 716ms)
        return false;
    if (batch.accept({2017ms, 1011ms}, delivered + 1'000'000'000, reading(15)) ||
        batch.accept({2117ms, 1111ms}, delivered + 1'100'000'000, reading(19)))
        return false;
    NvidiaPm changed(origin, base);
    if (changed.accept(now, delivered + 4'000'000, reading(1)) || changed.accept(now, delivered, reading(2)))
        return false;
    NvidiaPm stopped(origin, base);
    return stopped.accept(now, delivered, reading(1)).has_value() && !stopped.accept(now, delivered - 1, reading(2)) &&
           !stopped.accept(now, delivered, reading(3));
}

bool checkGpu() {
    using namespace procglass;
    using namespace std::chrono_literals;
    std::vector<GpuAdapter> adapters;
    windows::GpuSampler sampler(adapters);
    if (adapters.size() > GpuPercentages::capacity)
        return false;
    TrackingSources source;
    windows::CaptureClock clock;
    VramReadings memory;
    memory.fill({0, 1});
    sampler.read(source, clock, 0, memory, 100ms);
    for (unsigned i = 0; i < GpuPercentages::capacity; ++i)
        if (!sampler.busy(i).empty() || memory[i].total != VramReading::missing ||
            memory[i].used != VramReading::missing)
            return false;
    const auto disabled = sampler.temperatures(source);
    for (auto value : disabled.gpus)
        if (std::isfinite(value))
            return false;
    source.gpuBusy.set();
    source.vram.set();
    sampler.read(source, clock, 0, memory, 100ms);
    allocations = 0;
    countAllocations = true;
    Temperatures temperatures;
    for (unsigned i = 0; i < 16; ++i) {
        sampler.read(source, clock, 0, memory, 100ms);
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
        if (i >= adapters.size() && (!sampler.busy(i).empty() || memory[i].total != VramReading::missing))
            return false;
        if (memory[i].total != VramReading::missing && memory[i].used > memory[i].total)
            return false;
        if (i < adapters.size()) {
            if (!adapters[i].id.starts_with("nvml:GPU-"))
                return false;
            std::printf("GPU slot %u: busy samples=%zu, VRAM=%.1f/%.1f MiB\n", i, sampler.busy(i).size(),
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
    if (!checkIo() || !checkBusyClock() || !checkBusyDelivery() || !checkDirectCounters() || !checkPmHistory() ||
        !checkGpu())
        return 1;
}
