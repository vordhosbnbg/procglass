#pragma once
#include <array>
#include <chrono>
#include <cstdint>
#include <optional>

namespace procglass::ga102 {
using std::uint32_t;
using std::uint64_t;
using namespace std::chrono_literals;
// One validated GA102 configuration, 80 SMs and 12 memory partitions.
// A trigger contains 94 packets. Their arrival order can vary within a trigger.
using Packet = std::array<uint32_t, 8>;
using Record = std::array<Packet, 94>;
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
inline std::optional<Reading> decode(const Record& record) {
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
    if (partitions != 4095 || !hadTime || !hadReference || !result.endNs || seen != expectedIds)
        return {};
    result.sequence = seq;
    return result;
}

struct Interval {
    std::chrono::milliseconds begin, end;
    double execution, bandwidth;
};

// The first trigger supplies only a boundary. A gap requires a fresh pair.
// Anchor the device clock to the session start on CLOCK_BOOTTIME, never to the poll time.
class Decoder {
  public:
    static constexpr auto period = 100ms;
    explicit Decoder(std::chrono::milliseconds start) : start_(start) {}
    [[nodiscard]] std::optional<Interval> push(const Reading& current) {
        const auto previous = previous_;
        previous_ = current;
        if (!previous.sequence || current.sequence != previous.sequence + 1 || current.endNs <= previous.endNs ||
            current.endNs - previous.endNs != 100'000'000)
            return {};
        const auto end = start_ + period * current.sequence;
        // Fixed peak rates for this profile, independent of the current power state.
        constexpr double maxInstructions = 10240. * 2'100'000'000. * .1;
        constexpr double maxBytes = 912'096'000'000. * .1;
        return Interval{end - period, end, current.instructions / maxInstructions, current.dramBytes / maxBytes};
    }

  private:
    std::chrono::milliseconds start_;
    Reading previous_{};
};
} // namespace procglass::ga102
