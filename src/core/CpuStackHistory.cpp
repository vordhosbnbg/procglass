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
    if (source.capacity_ != capacity_ || serial_ > source.serial_) {
        *this = source;
        return;
    }
    const auto parts = source.intervals();
    // A gap can evict or clip the oldest frame without publishing another row.
    frames_.discardBefore(parts[0].empty() ? Milliseconds::max() : parts[0].front().begin);
    for (const auto part : parts) {
        const auto first =
            std::partition_point(part.begin(), part.end(), [&](const auto& f) { return f.serial <= serial_; });
        for (const auto& frame : std::span(first, part.end())) {
            ensureWidth(frame.width);
            (void)frames_.append(frame);
            std::ranges::copy(source.values(frame), values_.begin() + (frame.serial % capacity_) * stride_);
        }
    }
    serial_ = source.serial_;
}
} // namespace procglass
