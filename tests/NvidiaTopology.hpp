#pragma once
#include "collect/nvidia/Topology.hpp"

namespace procglass::nvidia::topology::test {
// Deliberately put the missing pair in a different position than on the host.
struct Fixture {
    Word failAt{}, calls{};
    bool sparse{};
    Word groups{maxGpcs}, lanes{maxTpcs}, partitions{maxFbps};
    enum class Fault {
        none,
        driver,
        shortReply,
        duplicate,
        mismatch,
        oversize,
        partial,
        reordered,
        highMask,
        mapSize,
        mapType,
        mapError,
        mapIndex,
        mapDuplicate,
        mapOutside,
        mapInactive,
        permuted,
        badLogical
    } fault{};
    bool submit(Query& q) {
        if (++calls == failAt)
            return false;
        auto& p = q.payload;
        switch (q.command) {
        case grInfo:
            if (fault == Fault::driver)
                return false;
            p[2] = groups;
            p[4] = lanes;
            p[6] = 2;
            return q.bytes == 528;
        case gpcMask:
            p[4] = (1u << groups) - 1;
            if (sparse)
                p[4] &= ~(1u << 3);
            if (fault == Fault::highMask)
                p[4] |= 1u << groups;
            return q.bytes == 24;
        case tpcMask:
            if (sparse && p[4] == 3)
                return false;
            p[5] = groups == maxGpcs && p[4] < 2 ? 0x3b : (1u << lanes) - 1;
            return q.bytes == 24;
        case grLayout: {
            const Word count = groups - Word(sparse);
            if (q.bytes != 1928 || p[0] != count || p[1])
                return false;
            for (Word logical = 0; logical < count; ++logical) {
                auto* row = &p[2 + logical * 5];
                if (row[0] != 2 || row[1] || row[2] != logical || row[3] || row[4])
                    return false;
                row[3] = logical + Word(sparse && logical >= 3);
            }
            switch (fault) {
            case Fault::mapSize:
                --p[0];
                break;
            case Fault::mapType:
                ++p[2];
                break;
            case Fault::mapError:
                p[3] = 0x1b;
                break;
            case Fault::mapIndex:
                ++p[4];
                break;
            case Fault::mapDuplicate:
                p[5] = p[10];
                break;
            case Fault::mapOutside:
                p[5] = UINT32_MAX;
                break;
            case Fault::mapInactive:
                p[5] = 3;
                break;
            case Fault::permuted:
                std::swap(p[5], p[10]);
                break;
            default:
                break;
            }
            return true;
        }
        case smMap:
            if (fault == Fault::shortReply)
                q.bytes -= 4;
            if (groups != maxGpcs) {
                for (Word g = 0; g < groups - Word(sparse); ++g) {
                    for (Word sm = 0; sm < 2 * lanes; ++sm) {
                        const auto i = p[1024]++;
                        p[2 * i] = (fault == Fault::badLogical && i < 2) ? groups - Word(sparse) : g;
                        p[2 * i + 1] = sm / 2;
                    }
                }
                return q.bytes == 4120;
            }
            for (Word i = 0; i < 80; ++i) {
                p[2 * i] = i < 20 ? i / 10 : 2 + (i - 20) / 12;
                p[2 * i + 1] = (i < 20 ? i % 10 : (i - 20) % 12) / 2;
            }
            p[1024] = fault == Fault::oversize ? 513 : sparse ? 68 : 80;
            if (fault == Fault::duplicate)
                p[5] = p[7] = 0;
            if (fault == Fault::mismatch)
                p[3] = 1;
            return q.bytes == 4120;
        case fbInfo:
            p[2] = p[6] = partitions - Word(sparse);
            p[4] = p[8] = ((1u << partitions) - 1) & ~(Word(sparse) << 1);
            return q.bytes == 1028;
        case fbLayout:
            if (p[0] != 2 * (partitions - Word(sparse)) || q.bytes != 3848)
                return false;
            for (Word i = 0; i < p[0]; ++i) {
                auto* row = &p[2 + 8 * i];
                if (row[0] != (i % 2 ? 10u : 4u) || row[2] != i / 2 + (sparse && i >= 2))
                    return false;
                row[3] = i % 2 ? 3 : 1;
            }
            if (fault == Fault::partial)
                p[2 + 8 * 11 + 1] = 0x56;
            if (fault == Fault::reordered)
                p[2 + 8 * 11 + 2] = 0;
            return true;
        default:
            return false;
        }
    }
};

inline bool adaTest() {
    using AdaLayout = PhysicalLayout<adaGroups>;
    for (Word id : {2u, 3u, 4u, 6u, 7u})
        if (!adaChip(0x190, id) || supportedChip(0x190, id))
            return false;
    if (adaChip(0x190, 5) || adaChip(ampere, 2))
        return false;
    AdaLayout layout{};
    Fixture full{.groups = 12};
    if (!discover(full, layout) || layout.smCount != 144 || layout.mapping[143] != std::array{11u, 5u})
        return false;
    Fixture sparse{.sparse = true, .groups = 12};
    if (!discover(sparse, layout) || layout.smCount != 132 || layout.tpcs[3] || layout.tpcs[11] != 63 ||
        layout.mapping[131] != std::array{11u, 5u} || layout.subpartitions[1])
        return false;
    Fixture smaller{.groups = 5};
    if (!discover(smaller, layout) || layout.smCount != 60 || layout.tpcs[5])
        return false;
    using enum Fixture::Fault;
    Fixture swapped{.groups = 5, .fault = permuted};
    if (!discover(swapped, layout) || layout.mapping[0][0] != 1 || layout.mapping[12][0] != 0)
        return false;
    const auto previous = layout;
    for (auto fault : {mapSize, mapType, mapError, mapIndex, mapDuplicate, mapOutside, mapInactive, badLogical}) {
        Fixture bad{.sparse = true, .groups = 12, .fault = fault};
        if (discover(bad, layout) || layout != previous)
            return false;
    }
    Fixture tooWide{.groups = 13}, badMask{.groups = 5, .fault = Fixture::Fault::highMask};
    if (discover(tooWide, layout) || discover(badMask, layout) || layout != previous)
        return false;
    // The small desktop layout still rejects different physical maxima.
    Layout live{};
    return !discover(full, live) && !discover(smaller, live) && live == Layout{};
}

inline bool selfTest() {
    Fixture sparse{.sparse = true};
    Layout reduced{};
    if (!discover(sparse, reduced) || reduced.smCount != 68 || reduced.tpcs[3] || reduced.subpartitions[1] ||
        reduced.subpartitions[5] != 3 || reduced.mapping[67][0] != 6)
        return false;
    Fixture good;
    Layout result{};
    if (!discover(good, result) || good.calls != 13 || result.smCount != 80 || result.tpcs[1] != 0x3b ||
        result.mapping[79] != std::array{6u, 5u} || result.subpartitions[5] != 3)
        return false;
    auto accepts = [](const Layout& expected) {
        Fixture device;
        return matches(device, expected);
    };
    if (!accepts(result))
        return false;
    auto changed = result;
    changed.tpcs[0] = 0x3e;
    if (accepts(changed))
        return false;
    changed = result;
    std::swap(changed.mapping[0], changed.mapping[2]);
    std::swap(changed.mapping[1], changed.mapping[3]);
    if (accepts(changed))
        return false;
    changed = result;
    changed.subpartitions[5] = 1;
    if (accepts(changed))
        return false;
    auto rejected = [](Fixture fake) {
        Layout empty{};
        return !discover(fake, empty) && !empty.smCount && !empty.fbps && !empty.gpcs;
    };
    for (Word i = 1; i <= good.calls; ++i)
        if (!rejected(Fixture{.failAt = i}))
            return false;
    using enum Fixture::Fault;
    for (auto fault : {driver, shortReply, duplicate, mismatch, oversize, partial, reordered})
        if (!rejected(Fixture{.fault = fault}))
            return false;
    for (auto [id, groups, lanes, fbps] :
         {std::array{4u, 6u, 4u, 4u}, std::array{6u, 3u, 5u, 3u}, std::array{7u, 2u, 5u, 2u}}) {
        Fixture device{.groups = groups, .lanes = lanes, .partitions = fbps, .fault = permuted};
        Layout observed{};
        if (!supportedChip(ampere, id) || !discover(device, observed, id) || observed.smCount != groups * lanes * 2 ||
            observed.mapping[0][0] != 1 || observed.subpartitions[fbps - 1] != 3 || observed.subpartitions[fbps])
            return false;
        const auto saved = observed;
        ++device.partitions;
        if (discover(device, observed, id) || observed != saved)
            return false;
        --device.partitions;
        ++device.groups;
        if (discover(device, observed, id) || observed != saved)
            return false;
    }
    return !supportedChip(ampere, 0) && !supportedChip(ampere, 3) && adaTest();
}

} // namespace procglass::nvidia::topology::test
