#pragma once
#include "collect/windows/NvidiaDirectRecords.hpp"

// Include the WDDM headers after DeviceKind to avoid the COM interface macro.
#include "collect/windows/NvidiaAdaProfile.hpp"

namespace procglass::windows::detail::direct::ada {
// A ProcGlass fixture, never a driver packet. Keep the entire programmed
// source ID so group 8 cannot alias group 0. Source zero carries GPU time.
struct FixtureFormat {
    static constexpr Word signature = 0x314d4953; // SIM1
    static constexpr Word maxPackets = maxGroups * topology::maxTpcs * 2 + topology::maxFbps * 2 + 1;
    struct Packet {
        Word magic{signature}, source{}, sequence{}, low{}, high{};
    };
    static_assert(sizeof(Packet) == 20);
    struct Sources {
        Word packets{};
        std::array<Word, maxGroups> graphics{}, smCredits{};
        std::array<Word, topology::maxFbps> memory{}, memoryCredits{};
    };
    // Exercise a one-credit-per-data-packet budget over one trigger.
    // The device's consumption and replenishment rules are still unknown.
    static std::optional<ga102::Reading> decode(std::span<const Packet> packets, Sources pending) {
        if (packets.size() != pending.packets || packets.size() > maxPackets)
            return {};
        ga102::Reading row{};
        for (const auto& p : packets) {
            if (p.magic != signature || !p.sequence || (row.sequence && p.sequence != row.sequence))
                return {};
            row.sequence = p.sequence;
            if (!p.source) {
                if (row.endNs || !(p.low | p.high))
                    return {};
                row.endNs = std::uint64_t(p.high) << 32 | p.low;
                continue;
            }
            const auto bit = 1u << (p.source % 32);
            const auto take = [&](Word base, auto& masks, auto& credits) {
                const auto group = (p.source - base) / 32;
                if (group >= masks.size() || !(masks[group] & bit) || !credits[group])
                    return false;
                masks[group] &= ~bit;
                --credits[group];
                return true;
            };
            // Use 128-count quanta for stress tests, including sums above 32 bits.
            if (p.source >= 0x600) {
                if (!take(0x600, pending.memory, pending.memoryCredits))
                    return {};
                row.dramBytes += (std::uint64_t(p.low) + p.high) * 128;
            } else {
                if (p.source < 0x400 || p.high || !take(0x400, pending.graphics, pending.smCredits))
                    return {};
                row.instructions += std::uint64_t(p.low) * 128;
            }
        }
        const auto missing = [](Word mask) { return mask != 0; };
        if (!row.endNs || std::ranges::any_of(pending.graphics, missing) ||
            std::ranges::any_of(pending.memory, missing))
            return {};
        return row;
    }
};

// Derive the expected set from the masks. Independently build the fixture
// from the source settings in the assembled program, in programming order.
struct Fixture {
    using Packet = FixtureFormat::Packet;
    FixtureFormat::Sources expected{};
    std::array<Packet, FixtureFormat::maxPackets> packets{};
    NvidiaPm::Rates rates{};

    static std::optional<Fixture> prepare(const Layout& layout, const Output& program, Word available) {
        if (available < requiredCredits || available > UINT16_MAX || !topology::valid(layout) ||
            !Builder(layout).verify(program))
            return {};
        Fixture result;
        auto& sources = result.expected;
        const auto& plan = program.plan;
        sources.smCredits = plan.graphics;
        sources.memoryCredits = plan.memory;
        for (size_t g = 0; g < layout.tpcs.size(); ++g)
            sources.graphics[g] = (layout.tpcs[g] << 2) | (layout.tpcs[g] << 8);
        Word partitions{};
        for (size_t g = 0; g < layout.subpartitions.size(); ++g) {
            sources.memory[g] = layout.subpartitions[g] << 2;
            partitions += std::popcount(layout.subpartitions[g]);
        }
        const auto units = layout.smCount + partitions;
        sources.packets = units + 1;
        // A per-unit value of 100 means 100% in a synthetic 100 ms interval.
        result.rates = {layout.smCount * 128000., partitions * 128000.};
        constexpr Word stride = 28;
        static_assert(std::size(assembly::seed::sm) == stride && std::size(assembly::seed::dram) == stride);
        const auto stop = plan.requests[plan.start].first;
        if (stop < units * stride || sources.packets > result.packets.size())
            return {};
        for (Word i = 0; i < units; ++i) {
            const auto& tag = program.operations[stop - (units - i) * stride + 26];
            if (tag.offset % 512 != 296 || !tag.value)
                return {};
            result.packets[i].source = tag.value;
        }
        if (!FixtureFormat::decode(result.trigger(1, 1, 0, 0), sources))
            return {};
        return result;
    }

    std::span<Packet> trigger(Word sequence, std::uint64_t endNs, Word execution, Word bandwidth) {
        auto record = std::span(packets).first(expected.packets);
        for (auto& p : record) {
            p.sequence = sequence;
            if (!p.source) {
                p.low = static_cast<Word>(endNs);
                p.high = static_cast<Word>(endNs >> 32);
            } else if (p.source >= 0x600) {
                p.low = bandwidth / 2;
                p.high = bandwidth - p.low;
            } else {
                p.low = execution;
                p.high = 0;
            }
        }
        return record;
    }
};

class ReplayDecoder {
    using Stream = CounterStream<FixtureFormat>;

  public:
    ReplayDecoder(ClockReading origin, Calibration first, const Fixture& fixture)
        : stream_(origin, first, fixture.rates, fixture.expected) {}

    // Loss invalidates the whole batch. Never reuse partial data or the old
    // clock boundary after an overflow. Recovery needs a new session.
    std::optional<Stream::Batch> drain(ClockReading now, Calibration next, std::span<const unsigned char> bytes,
                                       bool overflow = false) {
        if (failed_ || overflow || bytes.size() > 4 * Stream::maxPackets * sizeof(Fixture::Packet)) {
            failed_ = true;
            return {};
        }
        auto rows = stream_.drain(now, next, bytes);
        failed_ = !rows;
        return rows;
    }
    [[nodiscard]] bool complete() const {
        return !failed_ && stream_.atBoundary();
    }

  private:
    Stream stream_;
    bool failed_{};
};
} // namespace procglass::windows::detail::direct::ada
