#pragma once
#include "core/HardwareHistory.hpp"
#include <filesystem>
#include <memory>

namespace procglass {
// The unqualified i915 PMU and package GT counters belong to the integrated GPU.
// Never attach them by enumeration order or share them with a discrete adapter.
class IntelGpu {
  public:
    using OpenEvent = int (*)(unsigned type, std::uint64_t config, int cpu);
    static std::unique_ptr<IntelGpu> discover(const std::filesystem::path& pci, GpuAdapter& adapter,
                                              const std::filesystem::path& events, OpenEvent openEvent = nullptr);
    ~IntelGpu();
    IntelGpu(const IntelGpu&) = delete;
    IntelGpu& operator=(const IntelGpu&) = delete;

    void stop();
    [[nodiscard]] GpuActivity read(bool suspended);

  private:
    struct Counts {
        std::uint64_t value, enabled, running;
    };
    struct Event {
        unsigned type{};
        std::uint64_t config{};
        int cpu{}, fd{-1};
        double scale{};
        std::optional<Counts> previous;
        void bind(const std::filesystem::path& pmu, const char* event, std::string_view unit, OpenEvent openEvent);
        void closeEvent();
        float readRate(bool busy);
    };
    explicit IntelGpu(int directory, OpenEvent openEvent);
    int directory_;
    OpenEvent openEvent_;
    std::array<Event, 6> counters_;
    struct SleepReading {
        std::uint64_t ms;
        std::chrono::steady_clock::time_point time;
    };
    std::optional<SleepReading> sleep_;
    bool running_{true};
};
} // namespace procglass
