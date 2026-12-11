#pragma once
#include "collect/WorkloadValues.hpp"
#include <memory>

namespace procglass::windows {
struct ProcessCoverage {
    WorkCoverage work{.source = WorkloadCounterSource::windows};
    unsigned discovered{};
    bool enumerationTruncated{};
};
class ProcessScan {
  public:
    static constexpr unsigned limit = ProcessObservation::limit;
    ProcessScan();
    ~ProcessScan();
    ProcessScan(const ProcessScan&) = delete;
    ProcessScan& operator=(const ProcessScan&) = delete;
    [[nodiscard]] bool sample();
    // Borrowed until the next sample; callers must publish owned capture data.
    [[nodiscard]] std::span<const ProcessObservation> processes() const;
    [[nodiscard]] ProcessCoverage coverage() const;

  private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace procglass::windows
