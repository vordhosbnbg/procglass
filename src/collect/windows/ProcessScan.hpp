#pragma once
#include "collect/WorkloadValues.hpp"
#include <memory>

namespace procglass::windows {
namespace detail {
// PID-sorted live processes. Previously classified lifetimes keep their original boundary.
void assignJobBoundaries(std::span<ProcessObservation> processes);
// For background discovery. Failed lookups and PID reuse leave the path empty.
void readProcessPath(ProcessKey key, ProcessObservation& result);
} // namespace detail

struct ProcessCoverage {
    WorkCoverage work{.source = WorkloadCounterSource::windows};
    unsigned discovered{}, accessDenied{};
    bool enumerationTruncated{}, snapshot{};
    std::uint64_t queryBegin{}, queryEnd{}; // FILETIME brackets for lifetime checks, never rate denominators.
    unsigned retainedHandles{}, exitDenied{}, exitOmitted{};
};
enum class ProcessReader { handles, snapshot };
class ProcessScan {
  public:
    static constexpr unsigned limit = ProcessObservation::limit;
    static constexpr unsigned exitLimit = 64;
    explicit ProcessScan(ProcessReader reader = ProcessReader::handles);
    ~ProcessScan();
    ProcessScan(const ProcessScan&) = delete;
    ProcessScan& operator=(const ProcessScan&) = delete;
    [[nodiscard]] bool sample();
    // Borrowed until the next sample; callers must publish owned capture data.
    [[nodiscard]] std::span<const ProcessObservation> processes() const;
    [[nodiscard]] std::span<const ProcessKey> discoveries() const;
    [[nodiscard]] std::span<const ProcessExit> exits() const;
    [[nodiscard]] std::span<const ProcessDiskCharge> diskCharges() const;
    [[nodiscard]] ProcessCoverage coverage() const;

  private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace procglass::windows
