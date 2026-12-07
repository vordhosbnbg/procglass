#include "core/CpuStackHistory.hpp"

using namespace procglass;
using namespace std::chrono_literals;

int main() {
    constexpr auto off = CpuStackHistory::offline;
    constexpr std::uint8_t full = CpuStackHistory::full;
    CpuStackHistory producer{3}, reader{3};
    const std::uint8_t oneBusy[]{full, 0, 0, 0}, spread[]{50, 50, 50, 50}, sparse[]{0, off, full};
    if (!producer.append(0ms, 100ms, oneBusy) || !producer.append(100ms, 200ms, spread))
        return 1;
    reader.syncFrom(producer);
    for (const auto time : {0ms, 100ms}) {
        const auto* f = reader.at(time);
        if (!f || f->online != 4 || f->machineFraction() != .25)
            return 1;
    }
    if (!std::ranges::equal(reader.values(*reader.at(0ms)), oneBusy) ||
        !std::ranges::equal(reader.values(*reader.at(100ms)), spread))
        return 1;
    if (!producer.append(300ms, 400ms, sparse) || producer.at(200ms) || producer.at(300ms)->online != 2 ||
        producer.at(300ms)->machineFraction() != .5 || producer.append(350ms, 450ms, sparse))
        return 1;
    const std::uint8_t fifth[]{0, off, full, off, 100};
    if (!producer.append(400ms, 500ms, fifth) || producer.at(0ms) ||
        !std::ranges::equal(producer.values(*producer.at(300ms)), sparse) ||
        !std::ranges::equal(reader.values(*reader.at(0ms)), oneBusy))
        return 1;
    for (int i = 5; i < 10; ++i)
        if (!producer.append(i * 100ms, (i + 1) * 100ms, fifth))
            return 1;
    reader.syncFrom(producer);
    if (reader.at(400ms) || !std::ranges::equal(reader.values(*reader.at(700ms)), fifth))
        return 1;
    producer.discardBefore(825ms);
    reader.syncFrom(producer);
    if (reader.at(824ms) || reader.at(825ms)->begin != 825ms)
        return 1;
    const std::uint8_t missing[]{off}, invalid[]{251};
    if (producer.append(1s, 2s, missing) || producer.append(1s, 2s, invalid) || producer.append(1s, 2s, {}))
        return 1;
    producer.discardBefore(10min);
    reader.syncFrom(producer);
    if (reader.at(825ms))
        return 1;
    CpuStackHistory replacement{3};
    if (!replacement.append(0ms, 100ms, oneBusy))
        return 1;
    reader.syncFrom(replacement);
    if (!replacement.append(100ms, 200ms, spread) || !replacement.append(200ms, 300ms, fifth))
        return 1;
    reader.syncFrom(replacement);
    if (!reader.at(100ms) || !std::ranges::equal(reader.values(*reader.at(100ms)), spread) ||
        !std::ranges::equal(reader.values(*reader.at(200ms)), fifth))
        return 1;
    CpuStackHistory sameSerials{3};
    for (int i = 0; i < 3; ++i)
        if (!sameSerials.append(i * 100ms, (i + 1) * 100ms, sparse))
            return 1;
    reader.syncFrom(sameSerials);
    if (!std::ranges::equal(reader.values(*reader.at(200ms)), sparse))
        return 1;
    CpuStackHistory retained;
    for (int i = 0; i < 3600; ++i) {
        auto end = (i + 1) * 100ms;
        if (!retained.append(end - 100ms, end, sparse))
            return 1;
        retained.discardBefore(end - 5min);
    }
    return retained.at(59999ms) || !retained.at(60s) || !retained.at(359999ms) || retained.at(360s);
}
