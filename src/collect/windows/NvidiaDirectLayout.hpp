#pragma once
#include "collect/windows/NvidiaDirectDriver.hpp"

#include <bit>

namespace procglass::windows::detail::direct::topology {
// NV2080 GET controls and inline parameter sizes from ctrl2080mc.h,
// ctrl2080gr.h, ctrl2080grmgr.h and ctrl2080fb.h. The WDDM envelope must be compatible.
constexpr Word subdevice = 0xff030000;
constexpr Word grInfo = 0x20801228, gpcMask = 0x2080122a, tpcMask = 0x2080122b, smMap = 0x2080120f;
constexpr Word grLayout = 0x20803801, chipletGpcMap = 2;
constexpr Word fbInfo = 0x20801303, fbLayout = 0x20801346;
constexpr Word fbpaQuery = 4, subpartitionQuery = 10;
constexpr Word maxGpcs = 7, maxTpcs = 6, maxFbps = 6, smsPerTpc = 2;
// The largest response holds 512 pairs, a count, padding and a 16-byte route.
using Query = DriverRequest<1030>;
static_assert(sizeof(Query) == 4188 && offsetof(Query, payload) == 68);

template <Word Groups> struct PhysicalLayout {
    static_assert(Groups > 0 && Groups < 32 && Groups * maxTpcs * smsPerTpc <= 512);
    Word gpcs{}, fbps{}, smCount{};
    std::array<Word, Groups> tpcs{};
    std::array<Word, maxFbps> fbpas{}, subpartitions{};
    // Indexed by SM ID. Store the physical GPC and the local logical TPC ordinal.
    std::array<std::array<Word, 2>, Groups * maxTpcs * smsPerTpc> mapping{};
    bool operator==(const PhysicalLayout&) const = default;
};

// Keep the cached and live GA10x type at its original size. Wider
// layouts are confined to offline diagnostics.
using Layout = PhysicalLayout<maxGpcs>;

// Offline Ada candidates and read-only discovery only. Implementation IDs follow
// NV2080_CTRL_MC_ARCH_INFO for AD102, AD103, AD104, AD106 and AD107.
constexpr Word adaGroups = 12;
constexpr bool adaChip(Word architecture, Word implementation) {
    return architecture == 0x190 && (implementation == 2 || implementation == 3 || implementation == 4 ||
                                     implementation == 6 || implementation == 7);
}

inline Query query(Word command, Word bytes) {
    return {.bytes = 68 + bytes, .operation = control, .fields = {0, subdevice, command, bytes}};
}

template <class Transport> bool read(Transport& device, Query& q) {
    const auto fields = q.fields;
    const auto bytes = q.bytes;
    return device.submit(q) && q.received == 1 && q.status == 1 && q.operation == control && q.bytes == bytes &&
           q.fields == fields; // Also checks the RM result in fields[4].
}

// These implementations share the GA102 HWPM target, including the
// six-slot spacing of the two SM sweeps even on narrower GPCs.
constexpr Word ampere = 0x170, ga102Implementation = 2;
struct Limits {
    Word groups, tpcs, fbps;
};
constexpr Limits limits(Word implementation) {
    switch (implementation) {
    case ga102Implementation:
        return {maxGpcs, maxTpcs, maxFbps};
    case 4: // GA104
        return {6, 4, 4};
    case 6: // GA106
        return {3, 5, 3};
    case 7: // GA107
        return {2, 6, 2};
    default:
        return {};
    }
}
constexpr bool supportedChip(Word architecture, Word implementation) {
    return architecture == ampere && limits(implementation).groups != 0;
}

inline bool fits(const Layout& layout, Word implementation) {
    const auto chip = limits(implementation);
    return chip.groups && layout.gpcs < (1u << chip.groups) && layout.fbps < (1u << chip.fbps) &&
           std::ranges::all_of(layout.tpcs, [&](Word mask) { return std::popcount(mask) <= int(chip.tpcs); });
}
template <class Transport> bool readChip(Transport& device, Word& architecture, Word& implementation) {
    auto chip = query(0x20801701, 16); // NV2080_CTRL_CMD_MC_GET_ARCH_INFO
    if (!read(device, chip))
        return false;
    architecture = chip.payload[0];
    implementation = chip.payload[1];
    return true;
}

template <class Transport, size_t N> bool info(Transport& device, Query& q, const std::array<Word, N>& keys) {
    q.payload[0] = static_cast<Word>(N);
    for (size_t i = 0; i < N; ++i)
        q.payload[1 + i * 2] = keys[i];
    if (!read(device, q) || q.payload[0] != N)
        return false;
    for (size_t i = 0; i < N; ++i)
        if (q.payload[1 + i * 2] != keys[i])
            return false;
    return true;
}

// GR_GET_TPC_MASK is addressed by physical GPC, but SM order carries
// logical GPC IDs. Ask for the complete map even when the mask is dense.
// A matching population cannot distinguish permutations of equal-size GPCs.
template <class Transport, size_t N> bool readGroupMap(Transport& device, Word active, std::array<Word, N>& physical) {
    constexpr Word header = 2, stride = 5, maxQueries = 96;
    static_assert(N <= maxQueries);
    auto fs = query(grLayout, (header + stride * maxQueries) * sizeof(Word));
    const auto count = static_cast<Word>(std::popcount(active));
    if (!count || count > N)
        return false;
    fs.payload[0] = count;
    for (Word logical = 0; logical < count; ++logical) {
        auto* row = &fs.payload[header + stride * logical];
        row[0] = chipletGpcMap;
        row[2] = logical;
    }
    if (!read(device, fs) || fs.payload[0] != count || fs.payload[1])
        return false;
    Word remaining = active;
    for (Word logical = 0; logical < count; ++logical) {
        const auto* row = &fs.payload[header + stride * logical];
        const Word group = row[3];
        if (row[0] != chipletGpcMap || row[1] || row[2] != logical || group >= N || !(remaining & (1u << group)))
            return false;
        remaining &= ~(1u << group);
        physical[logical] = group;
    }
    return !remaining;
}

template <class Transport, Word Groups>
bool graphics(Transport& device, PhysicalLayout<Groups>& layout, Word implementation = ga102Implementation) {
    auto gr = query(grInfo, 528);
    if (!info(device, gr, std::array{0x14u, 0x17u, 0x20u}) || gr.payload[6] != smsPerTpc)
        return false;
    const auto groups = gr.payload[2], lanes = gr.payload[4];
    if (!groups || groups > Groups || !lanes || lanes > maxTpcs)
        return false;
    if constexpr (Groups == maxGpcs) {
        // The driver describes the addressable slots. Fused-off TPCs can
        // leave holes, so check the enabled population separately in fits().
        const auto chip = limits(implementation);
        if (groups != chip.groups || (implementation == ga102Implementation && lanes != maxTpcs))
            return false;
    }
    auto gpc = query(gpcMask, 24);
    if (!read(device, gpc) || !gpc.payload[4] || gpc.payload[4] >= (1u << groups))
        return false;
    layout.gpcs = gpc.payload[4];
    Word count{};
    for (Word i = 0; i < groups; ++i) {
        if (!(layout.gpcs & (1u << i)))
            continue;
        auto tpc = query(tpcMask, 24);
        tpc.payload[4] = i;
        if (!read(device, tpc) || tpc.payload[4] != i || !tpc.payload[5] || tpc.payload[5] >= (1u << lanes))
            return false;
        layout.tpcs[i] = tpc.payload[5];
        count += static_cast<Word>(std::popcount(layout.tpcs[i])) * smsPerTpc;
    }
    std::array<Word, Groups> physical{};
    if (!readGroupMap(device, layout.gpcs, physical))
        return false;
    const auto logicalGroups = static_cast<Word>(std::popcount(layout.gpcs));
    auto map = query(smMap, 4120);
    if (!read(device, map) || map.payload[1024] != count)
        return false;
    layout.smCount = count;
    for (Word i = 0; i < count; ++i) {
        const auto logical = map.payload[2 * i];
        if (logical >= logicalGroups)
            return false;
        layout.mapping[i] = {physical[logical], map.payload[2 * i + 1]};
    }
    return true;
}

template <class Transport, Word Groups> bool memory(Transport& device, PhysicalLayout<Groups>& layout) {
    auto fb = query(fbInfo, 1028);
    if (!info(device, fb, std::array{0x19u, 0x1au, 4u, 0x14u}) || !fb.payload[4] || fb.payload[4] >= (1u << maxFbps) ||
        fb.payload[8] != fb.payload[4] || fb.payload[2] != static_cast<Word>(std::popcount(fb.payload[4])) ||
        fb.payload[6] != fb.payload[2])
        return false;
    layout.fbps = fb.payload[4];
    // The FS_INFO table has status per row. Its dense row order must
    // preserve the physical (possibly sparse) FBP IDs sent in each request.
    auto fs = query(fbLayout, 3848);
    Word entries{};
    std::array<Word, maxFbps * 2> groups{};
    for (Word group = 0; group < maxFbps; ++group) {
        if (!(layout.fbps & (1u << group)))
            continue;
        for (auto type : {fbpaQuery, subpartitionQuery}) {
            auto* row = &fs.payload[2 + 8 * entries];
            row[0] = type;
            row[2] = group;
            groups[entries++] = group;
        }
    }
    fs.payload[0] = entries;
    if (!read(device, fs) || fs.payload[0] != entries)
        return false;
    for (Word i = 0; i < entries; ++i) {
        const auto* row = &fs.payload[2 + 8 * i];
        if (row[0] != (i % 2 ? subpartitionQuery : fbpaQuery) || row[1] || row[2] != groups[i])
            return false;
        (i % 2 ? layout.subpartitions : layout.fbpas)[groups[i]] = row[3];
    }
    return true;
}

template <Word Groups> bool valid(const PhysicalLayout<Groups>& layout) {
    if (!layout.gpcs || layout.gpcs >= (1u << Groups) || !layout.fbps || layout.fbps >= (1u << maxFbps))
        return false;
    Word count{};
    for (Word g = 0; g < Groups; ++g) {
        const Word mask = layout.tpcs[g];
        if (mask >= (1u << maxTpcs) || bool(mask) != bool(layout.gpcs & (1u << g)))
            return false;
        count += static_cast<Word>(std::popcount(mask)) * smsPerTpc;
    }
    if (layout.smCount != count)
        return false;
    // Each logical pair must occupy a distinct ordinal among the enabled
    // TPCs of its own GPC. Counts alone cannot validate a route table.
    std::array<Word, Groups> seen{};
    for (Word i = 0; i < count; i += smsPerTpc) {
        const auto [group, ordinal] = layout.mapping[i];
        if (group >= Groups || ordinal >= static_cast<Word>(std::popcount(layout.tpcs[group])) ||
            layout.mapping[i] != layout.mapping[i + 1] || (seen[group] & (1u << ordinal)))
            return false;
        seen[group] |= 1u << ordinal;
    }
    for (Word g = 0; g < maxFbps; ++g) {
        const bool active = layout.fbps & (1u << g);
        if (layout.fbpas[g] != Word(active) || layout.subpartitions[g] > 3 || bool(layout.subpartitions[g]) != active)
            return false;
    }
    return true;
}

template <class Transport, Word Groups>
bool discover(Transport& device, PhysicalLayout<Groups>& result, Word implementation = ga102Implementation) {
    PhysicalLayout<Groups> layout{};
    if (!graphics(device, layout, implementation) || !memory(device, layout) || !valid(layout))
        return false;
    if constexpr (Groups == maxGpcs)
        if (!fits(layout, implementation))
            return false;
    result = layout;
    return true;
}

// Validate the full logical-to-physical mapping. A device with the same
// number of units can still use different physical counter slots.
template <class Transport> bool matches(Transport& device, const Layout& expected) {
    Layout observed{};
    return discover(device, observed) && observed == expected;
}

#if defined(PROCGLASS_DIRECT_PROFILE) && defined(PROCGLASS_WINDOWS_GENERATED)
#include "WindowsCounterLayout.inc"
#endif
} // namespace procglass::windows::detail::direct::topology
