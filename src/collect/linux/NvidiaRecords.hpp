#pragma once
#include "collect/Ga102Packets.hpp"
#include "core/HardwareHistory.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <expected>
#include <optional>

namespace procglass::ga102 {
using namespace std::chrono_literals;
using std::chrono::nanoseconds;

// Boot time is relative to the recorder origin. GPU time is in the same
// domain as the timestamp packets and has an unrelated epoch.
struct ClockPair {
    nanoseconds boot, gpu;
};

// The first trigger supplies only a boundary. A gap requires a fresh pair.
class Decoder {
  public:
    using Time = std::chrono::milliseconds;
    static constexpr auto period = 100ms;
    Decoder(double executionRate, double bandwidthRate)
        : maxInstructions_(executionRate * .1), maxBytes_(bandwidthRate * .1) {}
    [[nodiscard]] std::optional<GpuCounterInterval> push(const Reading& current, Time end) {
        const auto previous = previous_;
        const auto begin = previousEnd_;
        previous_ = current;
        previousEnd_ = end;
        if (!previous.sequence || current.sequence != previous.sequence + 1 || current.endNs <= previous.endNs ||
            current.endNs - previous.endNs != 100'000'000 || std::chrono::abs(end - begin - period) > 2ms)
            return {};
        // Share the already published boundary across calibrations. Only the
        // placement in history changes, the GPU still measured exactly 100 ms.
        return GpuCounterInterval{begin, end, current.instructions / maxInstructions_, current.dramBytes / maxBytes_};
    }

  private:
    double maxInstructions_, maxBytes_;
    Reading previous_{};
    Time previousEnd_{};
};

// The 64 KiB DMA ring holds at least 21 complete triggers even at 84 SMs
// and 12 partitions. Leave one trigger for the producer during the copy.
class CounterRing {
  public:
    using Time = Decoder::Time;
    using Batch = std::span<const GpuCounterInterval>;
    static constexpr std::size_t capacity = 65536, maxPackets = 84 + 12 + 1;
    static constexpr std::size_t maxPending = capacity / (maxPackets * sizeof(Packet)) - 1;

    CounterRing(ClockPair start, Sources sources, double executionRate, double bandwidthRate)
        : origin_(start.gpu), clock_(start), sources_(sources), decoder_(executionRate, bandwidthRate) {}

    [[nodiscard]] bool needsCalibration(Time now) const {
        return now - std::chrono::duration_cast<Time>(clock_.boot) >= 1s;
    }
    [[nodiscard]] bool calibrate(ClockPair next) {
        if (next.boot <= clock_.boot || next.gpu <= clock_.gpu ||
            std::chrono::abs((next.boot - clock_.boot) - (next.gpu - clock_.gpu)) > 2ms)
            return false;
        clock_ = next;
        return true;
    }

    // Empty span means the producer has no new interval yet. Errors end
    // the lease. A successful span is borrowed until the next poll.
    [[nodiscard]] std::expected<Batch, const char*> drain(Time now, std::span<const std::byte> ring) {
        // Estimate progress from the last clock pair, never extrapolate the
        // host clock over the entire session. The host poll has ms precision.
        const auto elapsed = (clock_.gpu - origin_) + (now - clock_.boot);
        const auto due = (elapsed + 1ms) / Decoder::period;
        const auto packets = sources_.packets;
        if (ring.size() != capacity || packets < 4 || packets > maxPackets)
            return std::unexpected("invalid ring layout");
        if (due >= UINT32_MAX || due - next_ >= static_cast<std::int64_t>(maxPending))
            return std::unexpected("counter ring overrun");
        std::size_t count{};
        for (; next_ <= due; ++next_) {
            std::array<Packet, maxPackets> first, second;
            const auto record = std::span(first).first(packets);
            snapshot(ring, record);
            std::atomic_thread_fence(std::memory_order_acquire);
            snapshot(ring, std::span(second).first(packets));
            const auto reading = decode(record, sources_);
            if (!reading || reading->sequence != next_ || !std::equal(record.begin(), record.end(), second.begin())) {
                if (next_ == due)
                    break; // DMA can still be writing this trigger. Retry on the next poll.
                if (++misses_ >= 3)
                    return std::unexpected("missing or inconsistent counter records");
            } else {
                misses_ = 0;
                // The initial clock query follows arming by less than a trigger.
                // Reject an unrelated timestamp before converting to signed time.
                if (reading->endNs > INT64_MAX || nanoseconds(reading->endNs) < origin_)
                    return std::unexpected("invalid GPU timestamp");
                const auto stamp = nanoseconds(reading->endNs);
                if (std::chrono::abs((stamp - origin_) - Decoder::period * next_) >= Decoder::period)
                    return std::unexpected("GPU timestamp discontinuity");
                const auto end = std::chrono::duration_cast<Time>(clock_.boot + (stamp - clock_.gpu));
                if (end > now)
                    break;
                if (const auto interval = decoder_.push(*reading, end)) {
                    batch_[count++] = *interval;
                    badTimes_ = 0;
                } else if (next_ > 1 && ++badTimes_ >= 3) {
                    return std::unexpected("invalid GPU intervals");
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

    nanoseconds origin_;
    ClockPair clock_;
    Sources sources_;
    Decoder decoder_;
    std::array<GpuCounterInterval, maxPending> batch_{};
    std::size_t offset_{};
    unsigned next_{1}, misses_{}, badTimes_{};
};
} // namespace procglass::ga102
