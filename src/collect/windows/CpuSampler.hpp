#pragma once
#include "collect/CounterValues.hpp"
#include <memory>

namespace procglass::windows {
enum class CpuSource { unavailable, performanceCounters, systemTimes };

// Native cumulative 100 ns CPU times. A source change drops one observation.
class CpuSampler {
  public:
    static constexpr long ticksPerSecond = 10000000;
    CpuSampler();
    ~CpuSampler();
    CpuSampler(const CpuSampler&) = delete;
    CpuSampler& operator=(const CpuSampler&) = delete;
    bool read(CpuCounters& aggregate, LogicalCpuCounters* logical = nullptr);
    [[nodiscard]] CpuSource source() const;
    [[nodiscard]] std::optional<unsigned> readyThreads() const;

  private:
    struct State;
    std::unique_ptr<State> state_;
};

[[nodiscard]] std::optional<MemoryReading> readMemory();
} // namespace procglass::windows
