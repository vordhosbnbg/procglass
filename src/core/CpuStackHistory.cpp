#include "core/CpuStackHistory.hpp"

namespace procglass {
double CpuStackFrame::machineFraction() const {
    return double(totalUnits) / (online * CpuStackHistory::full);
}

CpuStackHistory::CpuStackHistory(unsigned capacity) : capacity_(std::min(capacity, maxFrames)), frames_(capacity_) {}

std::span<const std::uint8_t> CpuStackHistory::values(const CpuStackFrame& frame) const {
    return std::span{values_}.subspan((frame.serial % capacity_) * stride_, frame.width);
}

void CpuStackHistory::ensureWidth(unsigned width) {
    if (width <= stride_)
        return;
    std::vector<std::uint8_t> wider(std::size_t(capacity_) * width);
    for (const auto part : intervals())
        for (const auto& frame : part) {
            const auto row = values(frame);
            std::ranges::copy(row, wider.begin() + (frame.serial % capacity_) * width);
        }
    values_.swap(wider);
    stride_ = width;
}

bool CpuStackHistory::append(Milliseconds begin, Milliseconds end, std::span<const std::uint8_t> units) {
    if (!capacity_ || units.empty() || units.size() > maxWidth)
        return false;
    CpuStackFrame frame{begin, end, serial_ + 1, 0, static_cast<std::uint16_t>(units.size()), 0};
    for (const auto value : units) {
        if (value == offline)
            continue;
        if (value > full)
            return false;
        frame.totalUnits += value;
        ++frame.online;
    }
    if (!frame.online)
        return false;
    ensureWidth(frame.width);
    if (!frames_.append(frame))
        return false;
    serial_ = frame.serial;
    std::ranges::copy(units, values_.begin() + (serial_ % capacity_) * stride_);
    return true;
}

void CpuStackHistory::syncFrom(const CpuStackHistory& source) {
    if (this == &source)
        return;
    if (!frames_.canUpdateFrom(source.frames_)) {
        *this = source;
        return;
    }
    ensureWidth(source.stride_);
    for (const auto part : source.intervals())
        for (const auto& frame : stackFramesAfter(part, serial_))
            std::ranges::copy(source.values(frame), values_.begin() + (frame.serial % capacity_) * stride_);
    frames_ = source.frames_;
    serial_ = source.serial_;
}
} // namespace procglass
