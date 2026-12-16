#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace procglass::ga102 {
using std::uint32_t;
using std::uint64_t;
// Each enabled SM and memory partition contributes a packet. The static
// Windows and Linux recordings have 80 SMs and 12 partitions.
// Arrival order can vary within a trigger.
using Packet = std::array<uint32_t, 8>;
struct Reading {
    uint32_t sequence;
    uint64_t endNs;
    uint64_t instructions;
    uint64_t dramBytes;
    bool operator==(const Reading&) const = default;
};
constexpr auto expectedIds = [] {
    std::array<uint64_t, 4> mask{};
    for (unsigned group = 0; group < 7; ++group) {
        for (unsigned lane = 2; lane <= 13; ++lane) {
            if (group < 2 && (lane == 2 || lane == 8))
                continue;
            unsigned id = group * 32 + lane;
            mask[id / 64] |= 1ull << (id % 64);
        }
    }
    return mask;
}();
struct Sources {
    std::array<uint64_t, 4> ids{};
    unsigned partitions{};
    unsigned packets{}; // Includes the timestamp.
};
constexpr Sources referenceSources{expectedIds, 4095, 93};

inline std::optional<Reading> decode(std::span<const Packet> record, const Sources& expected, bool reference = false) {
    if (!expected.partitions || record.size() != expected.packets + unsigned(reference))
        return {};
    std::array<uint64_t, 4> seen{};
    Reading result{};
    unsigned partitions = 0;
    bool hadTime = false, hadReference = false;
    uint32_t seq = 0;
    for (auto& p : record) {
        const auto tag = p[1] >> 8;
        if (p[5] || (p[3] && (tag >> 8) != 0x0c01))
            return {};
        const bool time = tag == 0x0e00ff;
        const auto current = time ? p[4] : p[6];
        if (!current || (seq && seq != current))
            return {};
        seq = current;
        if (time) {
            if (hadTime || p[2])
                return {};
            hadTime = true;
            result.endNs = static_cast<uint64_t>(p[7]) << 32 | p[6];
            continue;
        }
        if (p[4] || p[7])
            return {};
        if (tag == 0x08010e) {
            if (hadReference)
                return {};
            hadReference = true;
            continue;
        }
        if ((tag >> 8) == 0x0c01) {
            const auto id = tag & 255;
            const auto group = id / 32;
            const auto sub = id % 32;
            if (group >= 6 || (sub != 2 && sub != 3))
                return {};
            const unsigned bit = 1u << (2 * group + sub - 2);
            if (partitions & bit)
                return {};
            partitions |= bit;
            result.dramBytes += (uint64_t(p[2]) + p[3]) * 128;
            continue;
        }
        if ((tag >> 8) != 0x0a01)
            return {};
        unsigned id = tag & 255;
        const uint64_t bit = 1ull << (id % 64);
        auto& mask = seen[id / 64];
        if (mask & bit)
            return {};
        mask |= bit;
        result.instructions += uint64_t(p[2]) * 128;
    }
    if (partitions != expected.partitions || !hadTime || hadReference != reference || !result.endNs ||
        seen != expected.ids)
        return {};
    result.sequence = seq;
    return result;
}

// Retain the original fixed-layout contract for Linux and static replay.
template <std::size_t N>
    requires(N == 93 || N == 94)
inline std::optional<Reading> decode(const std::array<Packet, N>& record) {
    return decode(record, referenceSources, N == 94);
}
} // namespace procglass::ga102
