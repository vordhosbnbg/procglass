#pragma once

#include "core/IntervalRing.hpp"

#include <cstdint>

namespace procglass {
// A frame owns one simultaneous measurement across the online logical CPUs.
// Position in its packed row is the Linux CPU number, including holes.
struct CpuStackFrame {
    Milliseconds begin, end;
    std::uint64_t serial;
    std::uint32_t totalUnits;
    std::uint16_t width, online;
    [[nodiscard]] double machineFraction() const;
};

// Accepted observations have consecutive serials, including across capture-time gaps.
inline std::span<const CpuStackFrame> stackFramesAfter(std::span<const CpuStackFrame> part, std::uint64_t serial) {
    if (part.empty() || part.back().serial <= serial)
        return {};
    if (part.front().serial > serial)
        return part;
    return part.subspan(serial - part.front().serial + 1);
}

class CpuStackHistory {
  public:
    static constexpr std::uint8_t full = 200, offline = 255;
    static constexpr unsigned maxWidth = 8192;
    static constexpr unsigned maxFrames = 3001;
    explicit CpuStackHistory(unsigned capacity = maxFrames);
    [[nodiscard]] bool append(Milliseconds begin, Milliseconds end, std::span<const std::uint8_t> units);
    void discardBefore(Milliseconds cutoff) {
        frames_.discardBefore(cutoff);
    }
    [[nodiscard]] auto intervals() const {
        return frames_.intervals();
    }
    [[nodiscard]] unsigned capacity() const {
        return capacity_;
    }
    [[nodiscard]] std::uint64_t identity() const {
        return frames_.identity();
    }
    [[nodiscard]] auto intervals(Milliseconds begin, Milliseconds end) const {
        return frames_.intervals(begin, end);
    }
    [[nodiscard]] const CpuStackFrame* at(Milliseconds time) const {
        return frames_.at(time);
    }
    // Borrowed from this history for the lifetime of the current read.
    [[nodiscard]] std::span<const std::uint8_t> values(const CpuStackFrame& frame) const;
    // Incremental publication from a single producer. A reader can skip any number of frames.
    void syncFrom(const CpuStackHistory& source);

  private:
    void ensureWidth(unsigned width);
    unsigned capacity_, stride_{};
    IntervalRing<CpuStackFrame> frames_;
    std::vector<std::uint8_t> values_;
    std::uint64_t serial_{};
};
} // namespace procglass
