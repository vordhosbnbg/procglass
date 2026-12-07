#pragma once
#include "collect/linux/HardwareCounters.hpp"
#include "core/GraphLayout.hpp"
#include <filesystem>

namespace procglass {
using IoCounters = std::array<std::optional<DeviceCounters>, DeviceNames::maxIoDevices>;
class IoSampler {
  public:
    IoSampler() = default;
    ~IoSampler();
    IoSampler(const IoSampler&) = delete;
    IoSampler& operator=(const IoSampler&) = delete;
    void bind(const DeviceNames& devices, const std::filesystem::path& sysClass = "/sys/class");
    [[nodiscard]] std::optional<DeviceCounters> disk(std::size_t slot) const;
    void read(const TrackingSources& sources, IoCounters& disks, IoCounters& interfaces) const;

  private:
    struct Device {
        int fd{-1};
        std::uint64_t identity{}, generation{};
        bool partition{};
    };
    std::array<Device, DeviceNames::maxIoDevices> disks_, interfaces_;
    std::size_t diskCount_{}, interfaceCount_{};
};
} // namespace procglass
