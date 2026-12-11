#pragma once
#include "collect/CpuCapture.hpp"
#include "collect/WorkloadCaptureStatus.hpp"
#include "core/WorkloadHistory.hpp"
#include <expected>
#include <memory>

namespace procglass::windows {
class Recorder {
  public:
    static constexpr Milliseconds processPeriod{500};
    static constexpr unsigned processFrames = 1 + WorkloadHistory::retention / processPeriod;

    [[nodiscard]] static std::expected<std::unique_ptr<Recorder>, std::string>
    start(bool workloads, const GraphLayout& layout = {}, SamplingInterval interval = {});
    ~Recorder();
    Recorder(const Recorder&) = delete;
    Recorder& operator=(const Recorder&) = delete;
    [[nodiscard]] const DeviceNames& devices() const;
    [[nodiscard]] WorkloadCaptureStatus workloadCaptureStatus() const;
    // A borrowed, coalescing Win32 event handle. readLatest acknowledges it.
    [[nodiscard]] void* notification() const;
    void setSamplingInterval(SamplingInterval interval);
    void setGraphLayout(const GraphLayout& layout);
    [[nodiscard]] bool readLatest(CpuSnapshot& destination, bool includeHardware = true,
                                  WorkloadHistory* workloads = nullptr, bool includeTrayHardware = false);
    // The callback sees a borrowed view for the duration of this synchronous call.
    void inspectWorkloads(void* context, void (*inspect)(void*, const WorkloadHistory&));

  private:
    struct State;
    Recorder(bool workloads, const GraphLayout& layout, SamplingInterval interval);
    std::unique_ptr<State> state_;
};
} // namespace procglass::windows
