#include "collect/linux/NvidiaCounters.hpp"
#include "AllocationCounter.hpp"
#include "collect/linux/NvidiaCapture.hpp"
#include "collect/linux/NvidiaRecords.hpp"
#ifdef PROCGLASS_LINUX_AMPERE
#include "collect/linux/NvidiaRm.hpp"
#endif
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <thread>
#include <time.h>

using namespace procglass;
using namespace procglass::ga102;

namespace {
#ifdef PROCGLASS_LINUX_AMPERE
bool selection() {
    using namespace procglass::nvidia::rm;
    std::array<Card, 4> cards{};
    cards[0] = Card{.valid = 1, .bus = 26, .slot = 2, .function = 3, .vendor = 0x10de, .minor = 1};
    cards[3] = cards[0];
    cards[3].domain = 2;
    cards[3].minor = 7;
    constexpr auto address = "0002:1a:02.3";
    if (selectCard(cards, address) != &cards[3] || selectCard(cards, "0002:1a:02.0") ||
        selectCard(cards, "0002:1a:02.3/") || selectCard(cards, "0002:1a:03.3"))
        return false;
    cards[1] = cards[3];
    if (selectCard(cards, address))
        return false;
    cards[1].vendor = 0x8086;
    cards[3].valid = 0;
    return !selectCard(cards, address) && matchesField("Video BIOS: \t 01.af", "Video BIOS:", "01.AF") &&
           matchesField("GPU UUID: GPU-test", "GPU UUID:", "GPU-test") &&
           !matchesField("GPU UUID: GPU-test", "GPU UUID:", "test") &&
           !matchesField("GPU UUID: GPU-test", "GPU UUID:", "GPU-other");
}
#endif
using Record = std::array<Packet, 94>;
Record makeRecord() {
    Record packets{};
    std::size_t n = 0;
    for (unsigned group = 0; group < 7; ++group)
        for (unsigned lane = 2; lane <= 13; ++lane) {
            if (group < 2 && (lane == 2 || lane == 8))
                continue;
            const auto tag = 0x0a0100u + 32 * group + lane;
            packets[n++] = {0, tag << 8, 100, 0, 0, 0, 1};
        }
    for (unsigned i = 0; i < 12; ++i) {
        const auto tag = 0x0c0102u + 32 * (i / 2) + (i % 2);
        packets[n++] = {0, tag << 8, 20, 10, 0, 0, 1};
    }
    packets[n++] = {0, 0x08010e00, 0, 0, 0, 0, 1};
    packets[n] = {0, 0x0e00ff00, 0, 0, 1, 0, 100'000'000};
    return packets;
}
// Two SMs on a sparse physical group, a single memory partition and a timestamp.
// A second layout adds another partition so a trigger straddles the ring end.
struct SparseRing {
    Sources sources;
    std::array<std::byte, CounterRing::capacity> bytes{};
    std::size_t offset{};

    explicit SparseRing(bool extra = false)
        : sources{{0, (1ull << 3) | (1ull << 9)}, extra ? 9u : 8u, extra ? 5u : 4u} {}

    void write(unsigned seq, uint64_t ns) {
        constexpr auto first = 2 * 32 + 3;
        const std::array<Packet, 5> rows{{{0, (0x0a0100u + first) << 8, 50, 0, 0, 0, seq},
                                          {0, (0x0a0100u + first + 6) << 8, 50, 0, 0, 0, seq},
                                          {0, 0x0c012300, 10, 15, 0, 0, seq},
                                          {0, 0x0e00ff00, 0, 0, seq, 0, uint32_t(ns), uint32_t(ns >> 32)},
                                          {0, 0x0c010200, 15, 10, 0, 0, seq}}};
        for (auto byte : std::as_bytes(std::span(rows).first(sources.packets))) {
            bytes[offset++] = byte;
            offset %= bytes.size();
        }
    }
};

bool replay(bool extra) {
    SparseRing ring(extra);
    CounterRing reader({17ms, 0ns}, ring.sources, 256000, 128000);
    for (unsigned seq = 1; seq <= 3001; ++seq) {
        const auto now = 17ms + seq * 100ms;
        if (seq == 10) {
            const auto partial = reader.drain(now, ring.bytes);
            if (!partial || !partial->empty())
                return false;
        }
        const auto offset = ring.offset;
        ring.write(seq, seq * 100'000'000ull);
        if (seq == 20) {
            // Corrupt the tag and wait for the next trigger. A new baseline is required.
            ring.bytes[(offset + 5) % ring.bytes.size()] ^= std::byte{1};
            continue;
        }
        const auto result = reader.drain(now, ring.bytes);
        if (!result)
            return false;
        if (seq == 1 || seq == 21) {
            if (!result->empty())
                return false;
        } else if (result->size() != 1 || result->front().begin != now - 100ms || result->front().end != now ||
                   result->front().execution != .5 || result->front().bandwidth != (extra ? .5 : .25))
            return false;
    }
    return !reader.drain(310s, ring.bytes);
}
// The observed 82 ms phase and 10.58 ppm skew crossed the old reader's
// one-trigger grace period after about three hours. Also run a faster GPU.
bool drift(int direction, Milliseconds poll) {
    constexpr ClockPair start{82ms, 1'798'490'000s};
    SparseRing ring;
    CounterRing reader(start, ring.sources, 256000, 128000);
    Milliseconds last{};
    unsigned generated{}, intervals{};
    for (auto now = poll; now <= 5h; now += poll) {
        const auto age = now - 82ms;
        const auto elapsed = age + direction * nanoseconds(age.count() * 1058 / 100);
        if (reader.needsCalibration(now) && !reader.calibrate({now, start.gpu + elapsed}))
            return false;
        while ((generated + 1) * 100ms <= elapsed) {
            ++generated;
            ring.write(generated, (start.gpu + generated * 100ms).count());
        }
        const auto result = reader.drain(now, ring.bytes);
        if (!result)
            return false;
        for (const auto& row : *result) {
            ++intervals;
            const auto mapped = now - (elapsed - (intervals + 1) * 100ms);
            if ((intervals > 1 && row.begin != last) || row.end > now || std::chrono::abs(mapped - row.end) > 1100us ||
                std::chrono::abs(row.end - row.begin - 100ms) > 1ms || row.execution != .5 || row.bandwidth != .25)
                return false;
            last = row.end;
        }
    }
    return intervals + 1 == generated;
}

bool discontinuities() {
    SparseRing ring;
    CounterRing reader({0ns, 1s}, ring.sources, 256000, 128000);
    if (reader.calibrate({1s, 900ms}) || reader.calibrate({1s, 1500ms}) || reader.calibrate({1s, 2010ms}) ||
        !reader.calibrate({1s, 2s}) || reader.calibrate({900ms, 2100ms}))
        return false;
    CounterRing stalled({0ns, 1s}, ring.sources, 256000, 128000);
    if (!stalled.drain(300ms, ring.bytes) || stalled.drain(400ms, ring.bytes))
        return false;
    CounterRing reset({0ns, 1s}, ring.sources, 256000, 128000);
    ring.write(1, UINT64_MAX);
    return !reset.drain(100ms, ring.bytes);
}

struct FakeSampler {
    DeviceNames names{"", "", {{"GPU", true, "board"}}};
    bool available = true;
    const DeviceNames& devices() const {
        return names;
    }
    bool canProfile(std::size_t slot) const {
        return available && slot == 0;
    }
};
struct FakeSession {
    unsigned attempts{};
    bool acquired{}, denied{}, lost{};
    GpuCounterInterval row{};
    bool running() const {
        return acquired;
    }
    bool start(std::string_view bus, Milliseconds origin) {
        ++attempts;
        acquired = !denied && bus == "board" && origin == 30s;
        return acquired;
    }
    void stop() {
        acquired = false;
    }
    std::span<const GpuCounterInterval> read(Milliseconds now) {
        if (lost) {
            stop();
            return {};
        }
        row = {now - 100ms, now, .5, .25};
        return {&row, 1};
    }
};

bool recovery() {
    FakeSampler sampler;
    FakeSession session;
    NvidiaCapture capture(30s);
    HardwareHistory history(16);
    NvidiaCapture::Mask tracked{1};
    const auto poll = [&](Milliseconds now, bool changed = false, Milliseconds suspend = 0ms) {
        auto rows = capture.poll(session, sampler, tracked, changed, now, now - suspend);
        history.observeGpuCounters(capture.activeSlot(), rows);
        return history.usingGpuCounters(0);
    };

    // No repeated permission requests on startup.
    session.denied = true;
    if (poll(0ms) || poll(1s) || session.attempts != 1 || capture.deadline() != Milliseconds::max())
        return false;
    session.denied = false;
    if (poll(2s, true) || !session.running() || !poll(2200ms))
        return false;
    session.lost = true;
    if (poll(2300ms) || capture.deadline() != 3300ms || poll(3299ms) || session.attempts != 2)
        return false;
    // A competing profiler can delay reopening. Stay on busy time until
    // the new session actually delivers a complete interval.
    session.lost = false;
    session.denied = true;
    if (poll(3300ms) || session.attempts != 3 || capture.deadline() != 5300ms)
        return false;
    session.denied = false;
    if (poll(5300ms) || !session.running() || !poll(5500ms) || session.attempts != 4 ||
        history.valueAt(Metric::gpuExecution, 2150ms, 0) != .5 ||
        !std::isnan(history.valueAt(Metric::gpuExecution, 4s, 0)) ||
        history.valueAt(Metric::gpuBandwidth, 5450ms, 0) != .25)
        return false;

    // Suspend breaks continuity. A valid interval reset the delay to one second.
    if (poll(6s, false, 300ms) || session.running() || capture.deadline() != 7s)
        return false;
    sampler.available = false;
    for (auto delay : {2s, 4s, 8s, 16s, 32s, 60s, 60s}) {
        const auto due = capture.deadline();
        if (poll(due, false, 300ms) || capture.deadline() != due + delay || session.attempts != 4)
            return false;
    }
    const auto retryAt = capture.deadline();
    tracked.reset();
    if (poll(retryAt - 1s, true) || capture.deadline() != Milliseconds::max())
        return false;
    sampler.available = true;
    if (poll(retryAt) || session.attempts != 4)
        return false;
    tracked.set(0);
    if (poll(retryAt + 1s, true) || !session.running() || !poll(retryAt + 2s))
        return false;
    sampler.available = false;
    if (poll(retryAt + 3s) || session.running() || capture.deadline() != retryAt + 4s)
        return false;
    tracked.reset();
    return !poll(retryAt + 4s, true) && capture.deadline() == Milliseconds::max();
}

// Explicit hardware check only. No driver access during the ordinary CTest.
bool live(std::string_view bus, unsigned triggers) {
    using namespace std::chrono;
    const auto boot = [] {
        timespec t{};
        clock_gettime(CLOCK_BOOTTIME, &t);
        return duration_cast<milliseconds>(seconds(t.tv_sec) + nanoseconds(t.tv_nsec));
    };
    NvidiaCounters session, contender;
    const auto origin = boot();
    for (unsigned length : {triggers, 35u}) {
        if (!session.start(bus, origin) || contender.start(bus, origin))
            return false;
        const auto start = steady_clock::now();
        milliseconds last{};
        unsigned count{};
        double execution{}, bandwidth{};
        for (unsigned i = 1; i <= length; ++i) {
            std::this_thread::sleep_until(start + i * 100ms + 15ms);
            counting = true;
            const auto intervals = session.read(boot() - origin);
            counting = false;
            if (!session.running() || allocations)
                return false;
            for (const auto& interval : intervals) {
                if (std::chrono::abs(interval.end - interval.begin - 100ms) > 2ms ||
                    (count && interval.begin != last) || !std::isfinite(interval.execution) ||
                    !std::isfinite(interval.bandwidth))
                    return false;
                last = interval.end;
                ++count;
                execution = std::max(execution, interval.execution);
                bandwidth = std::max(bandwidth, interval.bandwidth);
            }
            if (i % 100 == 0 || i == length) {
                std::printf("%u intervals, peak execution %.3f%%, peak DRAM BW %.3f%%\n", count, execution * 100,
                            bandwidth * 100);
                std::fflush(stdout);
            }
        }
        session.stop();
        if (count < length - 1)
            return false;
    }
    return true;
}
} // namespace

int main(int argc, char** argv) {
    if (argc == 3 && std::string_view(argv[1]) == "--live")
        return !live(argv[2], 35);
    if (argc == 3 && std::string_view(argv[1]) == "--sustained")
        return !live(argv[2], 3001);
    if (argc != 1)
        return 2;
#ifdef PROCGLASS_LINUX_AMPERE
    if (!selection())
        return 1;
#endif
    const auto packets = makeRecord();
    const auto first = decode(packets);
    if (!first || first->instructions != 80 * 100 * 128 || first->dramBytes != 12 * 30 * 128)
        return 1;
    auto changed = packets;
    std::ranges::reverse(changed);
    if (decode(changed) != first)
        return 1;
    for (const auto index : {0, 80, 92, 93}) {
        changed = packets;
        changed[index] = packets[1];
        if (decode(changed))
            return 1;
        changed = packets;
        changed[index][index == 93 ? 4 : 6] = 2;
        if (decode(changed))
            return 1;
    }
    Decoder stream{10240. * 2'100'000'000., 912'096'000'000.};
    if (stream.push(*first, 223ms))
        return 1;
    auto interval = stream.push({2, 200'000'000, 1'075'200'000'000, 22'802'400'000}, 323ms);
    if (!interval || interval->begin != 223ms || interval->end != 323ms || std::abs(interval->execution - .5) > 1e-8 ||
        std::abs(interval->bandwidth - .25) > 1e-8)
        return 1;
    if (stream.push({4, 400'000'000, 0, 0}, 523ms) || stream.push({5, 500'000'001, 0, 0}, 623ms) ||
        stream.push({6, 600'000'000, 0, 0}, 723ms))
        return 1;
    auto zero = stream.push({7, 700'000'000, 0, 0}, 823ms);
    if (!zero || zero->execution != 0 || zero->bandwidth != 0)
        return 1;
    counting = true;
    const bool passed = replay(false) && replay(true) && drift(-1, 100ms) && drift(1, 1s) && discontinuities();
    counting = false;
    if (!passed || allocations || !recovery())
        return 1;
    NvidiaCounters session;
    if (session.start("invalid", 0ms) || session.running() || !session.read(1s).empty())
        return 1;
    session.stop();
}
