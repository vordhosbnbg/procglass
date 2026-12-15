#pragma once
#include "collect/CounterValues.hpp"
#include <memory>

namespace procglass::windows {
struct IoDiscoveryCoverage {
    bool diskCountersAvailable{}, interfacesDiscovered{};
    unsigned missedDisks{}, omittedDisks{}, omittedInterfaces{};
};
class IoSampler {
  public:
    explicit IoSampler(DeviceNames& devices);
    ~IoSampler();
    IoSampler(const IoSampler&) = delete;
    IoSampler& operator=(const IoSampler&) = delete;
    void read(const TrackingSources& sources, IoCounters& disks, IoCounters& interfaces);
    [[nodiscard]] IoDiscoveryCoverage coverage() const;
    // Use only for a valid counter sample, together with its binding generation.
    [[nodiscard]] std::optional<unsigned> diskNumberAt(std::size_t slot) const;

  private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace procglass::windows
