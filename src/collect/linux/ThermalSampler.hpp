#pragma once
#include "collect/linux/IoSampler.hpp"

namespace procglass {
[[nodiscard]] float readTemperature(const std::filesystem::path& input);
[[nodiscard]] std::filesystem::path findTemperature(const std::filesystem::path& device, std::string_view driver);

class ThermalSampler {
  public:
    void bind(const DeviceNames& devices, const std::filesystem::path& sysClass = "/sys/class");
    void read(const TrackingSources& sources, const IoCounters& disks, Temperatures& result);

  private:
    static constexpr std::size_t cpuSensorLimit = 64;
    struct DriveSensor {
        std::filesystem::path input, power;
        bool ata{};
        std::optional<DeviceCounters> previous;
    };
    std::vector<std::filesystem::path> cpu_;
    std::array<DriveSensor, DeviceNames::maxIoDevices> disks_;
};
} // namespace procglass
