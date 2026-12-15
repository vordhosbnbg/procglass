#pragma once
#include "collect/CounterValues.hpp"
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
    void read(const TrackingSources& sources, GpuPercentages& utilization, VramReadings& memory) const;

  private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace procglass::windows
