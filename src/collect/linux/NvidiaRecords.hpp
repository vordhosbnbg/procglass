#pragma once
#include "collect/Ga102Packets.hpp"
#include "core/HardwareHistory.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>

namespace procglass::ga102 {
using namespace std::chrono_literals;

// The first trigger supplies only a boundary. A gap requires a fresh pair.
// Anchor the device clock to the session start on CLOCK_BOOTTIME, never to the poll time.
class Decoder {
  public:
    using Time = std::chrono::milliseconds;
    static constexpr auto period = 100ms;
    Decoder(Time start, double executionRate, double bandwidthRate)
        : start_(start), maxInstructions_(executionRate * .1), maxBytes_(bandwidthRate * .1) {}
    [[nodiscard]] std::optional<GpuCounterInterval> push(const Reading& current) {
        const auto previous = previous_;
        previous_ = current;
        if (!previous.sequence || current.sequence != previous.sequence + 1 || current.endNs <= previous.endNs ||
            current.endNs - previous.endNs != 100'000'000)
            return {};
        const auto end = start_ + period * current.sequence;
        return GpuCounterInterval{end - period, end, current.instructions / maxInstructions_,
                                  current.dramBytes / maxBytes_};
    }

  private:
    Time start_;
    double maxInstructions_, maxBytes_;
    Reading previous_{};
};

// The 64 KiB DMA ring holds at least 21 complete triggers even at 84 SMs
// and 12 partitions. Leave one trigger for the producer during the copy.
class CounterRing {
  public:
    using Time = Decoder::Time;
    using Batch = std::span<const GpuCounterInterval>;
    static constexpr std::size_t capacity = 65536, maxPackets = 84 + 12 + 1;
    static constexpr std::size_t maxPending = capacity / (maxPackets * sizeof(Packet)) - 1;

    CounterRing(Time start, Sources sources, double executionRate, double bandwidthRate, bool reference = false)
        : start_(start), sources_(sources), reference_(reference), decoder_(start, executionRate, bandwidthRate) {}

    // Empty span means the producer has no new interval yet. A missing
    // result ends the lease. A successful span is borrowed until the next poll.
    [[nodiscard]] std::optional<Batch> drain(Time now, std::span<const std::byte> ring) {
        const auto due = (now - start_) / Decoder::period;
        const auto packets = sources_.packets + std::size_t(reference_);
        if (ring.size() != capacity || sources_.packets < 4 || packets > maxPackets || due >= UINT32_MAX ||
            due - next_ >= static_cast<std::int64_t>(maxPending))
            return {};
        std::size_t count{};
        for (; next_ <= due; ++next_) {
            std::array<Packet, maxPackets> first, second;
            const auto record = std::span(first).first(packets);
            snapshot(ring, record);
            std::atomic_thread_fence(std::memory_order_acquire);
            snapshot(ring, std::span(second).first(packets));
            const auto reading = decode(record, sources_, reference_);
            if (!reading || reading->sequence != next_ || !std::equal(record.begin(), record.end(), second.begin())) {
                if (next_ == due)
                    break; // DMA can still be writing this trigger. Retry on the next poll.
                if (++misses_ >= 3)
                    return {};
            } else {
                misses_ = 0;
                if (const auto interval = decoder_.push(*reading)) {
                    batch_[count++] = *interval;
                    badTimes_ = 0;
                } else if (next_ > 1 && ++badTimes_ >= 3) {
                    return {};
                }
            }
            offset_ = (offset_ + record.size_bytes()) % capacity;
        }
        return Batch(batch_).first(count);
    }

  private:
    void snapshot(std::span<const std::byte> ring, std::span<Packet> record) const {
        auto bytes = std::as_writable_bytes(record);
        const auto first = std::min(capacity - offset_, bytes.size());
        std::memcpy(bytes.data(), ring.data() + offset_, first);
        if (first < bytes.size())
            std::memcpy(bytes.data() + first, ring.data(), bytes.size() - first);
    }

    Time start_;
    Sources sources_;
    bool reference_;
    Decoder decoder_;
    std::array<GpuCounterInterval, maxPending> batch_{};
    std::size_t offset_{};
    unsigned next_{1}, misses_{}, badTimes_{};
};
} // namespace procglass::ga102
