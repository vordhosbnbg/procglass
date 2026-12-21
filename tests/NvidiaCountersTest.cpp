#include "collect/linux/NvidiaCounters.hpp"
#include "AllocationCounter.hpp"
#include "collect/linux/NvidiaRecords.hpp"
#include <algorithm>
#include <cmath>

using namespace procglass;
using namespace procglass::ga102;

namespace {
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
bool replay(bool extra) {
    constexpr auto first = 2 * 32 + 3;
    Sources sources{{0, (1ull << 3) | (1ull << 9)}, extra ? 9u : 8u, extra ? 5u : 4u};
    CounterRing reader(17ms, sources, 256000, 128000);
    std::array<std::byte, CounterRing::capacity> ring{};
    std::size_t offset{};
    for (unsigned seq = 1; seq <= 3001; ++seq) {
        const uint64_t ns = seq * 100'000'000ull;
        const std::array<Packet, 5> rows{{{0, (0x0a0100u + first) << 8, 50, 0, 0, 0, seq},
                                          {0, (0x0a0100u + first + 6) << 8, 50, 0, 0, 0, seq},
                                          {0, 0x0c012300, 10, 15, 0, 0, seq},
                                          {0, 0x0e00ff00, 0, 0, seq, 0, uint32_t(ns), uint32_t(ns >> 32)},
                                          {0, 0x0c010200, 15, 10, 0, 0, seq}}};
        const auto now = 17ms + seq * 100ms;
        if (seq == 10) {
            const auto partial = reader.drain(now, ring);
            if (!partial || !partial->empty())
                return false;
        }
        for (auto byte : std::as_bytes(std::span(rows).first(sources.packets))) {
            ring[offset++] = byte;
            offset %= ring.size();
        }
        if (seq == 20)
            continue; // Lose a complete trigger and require a new baseline.
        if (seq == 21)
            ring[(offset + ring.size() - 2 * sources.packets * sizeof(Packet) + 5) % ring.size()] ^= std::byte{1};
        const auto result = reader.drain(now, ring);
        if (!result)
            return false;
        if (seq == 1 || seq == 21) {
            if (!result->empty())
                return false;
        } else if (result->size() != 1 || result->front().begin != now - 100ms || result->front().end != now ||
                   result->front().execution != .5 || result->front().bandwidth != (extra ? .5 : .25))
            return false;
    }
    return !reader.drain(310s, ring);
}
} // namespace

int main() {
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
    Decoder stream{123ms, 10240. * 2'100'000'000., 912'096'000'000.};
    if (stream.push(*first))
        return 1;
    auto interval = stream.push({2, 200'000'000, 1'075'200'000'000, 22'802'400'000});
    if (!interval || interval->begin != 223ms || interval->end != 323ms || std::abs(interval->execution - .5) > 1e-8 ||
        std::abs(interval->bandwidth - .25) > 1e-8)
        return 1;
    if (stream.push({4, 400'000'000, 0, 0}) || stream.push({5, 500'000'001, 0, 0}) ||
        stream.push({6, 600'000'000, 0, 0}))
        return 1;
    auto zero = stream.push({7, 700'000'000, 0, 0});
    if (!zero || zero->execution != 0 || zero->bandwidth != 0)
        return 1;
    counting = true;
    const bool wrapped = replay(false) && replay(true);
    counting = false;
    if (!wrapped || allocations)
        return 1;
    NvidiaCounters session;
    if (session.start("invalid", 0ms) || session.running() || !session.read(1s).empty())
        return 1;
    session.stop();
}
