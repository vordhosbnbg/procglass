#pragma once
#include "collect/linux/IntelSample.hpp"
#include "core/HardwareHistory.hpp"
#include <filesystem>
#include <memory>

namespace procglass {
// Each consumer owns its baseline, including when several use the same event descriptors.
class IntelRates {
  public:
    [[nodiscard]] GpuActivity observe(const IntelSample& sample);

  private:
    IntelSample previous_;
};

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
    [[nodiscard]] IntelSample sample(bool suspended);
    [[nodiscard]] GpuActivity read(bool suspended) {
        return rates_.observe(sample(suspended));
    }

  private:
    struct Event {
        unsigned type{};
        std::uint64_t config{};
        int cpu{}, fd{-1};
        double scale{};
        void bind(const std::filesystem::path& pmu, const char* event, std::string_view unit, OpenEvent openEvent);
        void closeEvent();
    };
    explicit IntelGpu(int directory, OpenEvent openEvent);
    int directory_;
    OpenEvent openEvent_;
    std::array<Event, 6> counters_;
    IntelRates rates_;
    bool running_{true};
};
} // namespace procglass
