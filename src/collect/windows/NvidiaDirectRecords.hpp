#pragma once
#include "collect/Ga102Packets.hpp"
#include "collect/windows/NvidiaPm.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <span>

namespace procglass::windows::detail {
struct Calibration {
    std::uint64_t gpuNs, qpcNs;
};

// One decoder per profiling lease. A bad packet, lost sequence, stalled
// stream or unbracketed clock ends the lease. Never guess a time from the poll.
template <class Format> class CounterStream {
  public:
    using Packet = typename Format::Packet;
    using Sources = typename Format::Sources;
    static constexpr size_t maxPackets = Format::maxPackets;
    static constexpr std::uint64_t period = 100'000'000;
    CounterStream(ClockReading origin, Calibration first, NvidiaPm::Rates rates, const Sources& sources)
        : mapper_(origin, first.qpcNs, rates), sources_(sources), clocks_{first}, lastQpc_(first.qpcNs) {}

    [[nodiscard]] bool atBoundary() const {
        return used_ == 0;
    }

    // The returned view borrows the batch until the next call.
    using Batch = std::span<const GpuCounterInterval>;
    [[nodiscard]] std::optional<Batch> drain(ClockReading now, Calibration next, std::span<const unsigned char> bytes) {
        if (sources_.packets < 4 || sources_.packets > maxPackets)
            return {};
        const size_t triggerSize = sources_.packets * sizeof(Packet);
        const auto prev = clocks_[0];
        if (!prev.gpuNs || !prev.qpcNs || next.gpuNs <= prev.gpuNs || next.qpcNs <= prev.qpcNs ||
            next.gpuNs - prev.gpuNs > period || next.qpcNs - prev.qpcNs > period + 1'000'000)
            return {};
        std::shift_right(clocks_.begin(), clocks_.end(), 1);
        clocks_[0] = next;
        size_t count{};
        while (!bytes.empty()) {
            const auto part = std::min(bytes.size(), triggerSize - used_);
            std::memcpy(reinterpret_cast<unsigned char*>(&partial_) + used_, bytes.data(), part);
            used_ += part;
            bytes = bytes.subspan(part);
            if (used_ != triggerSize)
                break;
            used_ = 0;
            const auto trigger = Format::decode(std::span(partial_).first(sources_.packets), sources_);
            if (!trigger || trigger->sequence != sequence_ + 1 ||
                (sequence_ && (trigger->endNs <= lastGpu_ || trigger->endNs - lastGpu_ != period)))
                return {};
            const auto end = map(trigger->endNs);
            if (end <= lastQpc_ || next.qpcNs - end > 3 * period)
                return {};
            if (sequence_) {
                const PmReading raw{lastQpc_, end, static_cast<double>(trigger->instructions),
                                    static_cast<double>(trigger->dramBytes)};
                const auto row = mapper_.accept(now, next.qpcNs, raw, period);
                if (!row || count == rows_.size())
                    return {};
                rows_[count++] = *row;
            }
            sequence_ = trigger->sequence;
            lastGpu_ = trigger->endNs;
            lastQpc_ = end;
        }
        if (next.qpcNs - lastQpc_ > 3 * period)
            return {};
        return Batch(rows_).first(count);
    }

  private:
    // The hardware can finish a trigger in the next drain, including
    // across a physical ring wrap. Retain several brackets for this case.
    std::uint64_t map(std::uint64_t gpu) const {
        for (size_t i = 1; i < clocks_.size(); ++i) {
            const auto left = clocks_[i], right = clocks_[i - 1];
            if (!left.gpuNs || gpu > right.gpuNs)
                break;
            if (gpu <= left.gpuNs)
                continue;
            const auto span = right.gpuNs - left.gpuNs;
            const auto scaled = (gpu - left.gpuNs) * (right.qpcNs - left.qpcNs);
            return left.qpcNs + (scaled + span / 2) / span;
        }
        return 0;
    }
    NvidiaPm mapper_;
    Sources sources_;
    std::array<Calibration, 8> clocks_;
    std::uint64_t lastQpc_, lastGpu_{};
    std::uint32_t sequence_{};
    std::array<Packet, maxPackets> partial_{};
    size_t used_{};
    std::array<GpuCounterInterval, 4> rows_{};
};

struct Ga102Format {
    using Packet = ga102::Packet;
    using Sources = ga102::Sources;
    static constexpr size_t maxPackets = 84 + 12 + 1;
    static auto decode(std::span<const Packet> packets, const Sources& sources) {
        return ga102::decode(packets, sources);
    }
};
class DirectDecoder : public CounterStream<Ga102Format> {
  public:
    using Record = std::array<ga102::Packet, 93>;
    DirectDecoder(ClockReading origin, Calibration first, NvidiaPm::Rates rates = NvidiaPm::reference,
                  ga102::Sources sources = ga102::referenceSources)
        : CounterStream(origin, first, rates, sources) {}
};
} // namespace procglass::windows::detail
