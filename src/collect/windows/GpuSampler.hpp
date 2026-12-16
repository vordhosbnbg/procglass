#pragma once
#include "collect/CounterValues.hpp"
#include "collect/windows/CaptureClock.hpp"
#include <memory>

namespace procglass::windows {
class GpuSampler {
  public:
    explicit GpuSampler(std::vector<GpuAdapter>& adapters);
    ~GpuSampler();
    GpuSampler(const GpuSampler&) = delete;
    GpuSampler& operator=(const GpuSampler&) = delete;
    [[nodiscard]] std::optional<std::size_t> pciAdapter(unsigned bus, unsigned device, unsigned function) const;
    [[nodiscard]] Temperatures temperatures(const TrackingSources& sources) const;
    void read(const TrackingSources& sources, const CaptureClock& clock, std::uint64_t generation, VramReadings& memory,
              Milliseconds period);
    // The returned intervals borrow the current poll. Consume before reading again.
    [[nodiscard]] std::span<const GaugeInterval> busy(std::size_t slot) const;

  private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace procglass::windows
