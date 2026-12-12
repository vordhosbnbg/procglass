#include "collect/linux/NvidiaCounters.hpp"
#include "collect/linux/NvidiaRecords.hpp"
#include <algorithm>
#include <cmath>

using namespace procglass;
using namespace procglass::ga102;

namespace {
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
    Decoder stream{123ms};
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
    NvidiaCounters session;
    if (session.start("invalid", 0ms) || session.running() || !session.read(1s).empty())
        return 1;
    session.stop();
}
