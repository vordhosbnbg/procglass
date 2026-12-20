#pragma once
#include "collect/BackgroundReads.hpp"
#include "collect/linux/IoSampler.hpp"

namespace procglass {
[[nodiscard]] float readTemperature(const std::filesystem::path& input);
[[nodiscard]] std::filesystem::path findTemperature(const std::filesystem::path& device, std::string_view driver);

class ThermalSampler {
  public:
    void bind(const DeviceNames& devices, const std::filesystem::path& sysClass = "/sys/class");
    [[nodiscard]] float readCpu() const;
    struct DiskReading {
        std::size_t slot{};
        Milliseconds boot{}, awake{}, period{};
        float value{static_cast<float>(noReading)};
    };
    void retainDisks(const TrackingSources& sources);
    // Returned readings are valid until the next poll. Times use the two absolute Linux clocks.
    std::span<const DiskReading> pollDisks(const TrackingSources& sources, const IoCounters& disks,
                                           Milliseconds period);

  private:
    static constexpr std::size_t cpuSensorLimit = 64;
    struct PackageSensor {
        explicit PackageSensor(const std::filesystem::path& input);
        PackageSensor(PackageSensor&& other) noexcept;
        ~PackageSensor();
        int fd;
    };
    struct DriveSensor {
        std::filesystem::path input, power;
        bool ata{};
        std::optional<DeviceCounters> previous;
    };
    std::vector<PackageSensor> packages_;
    std::vector<std::filesystem::path> cpu_;
    static constexpr auto limit = DeviceNames::maxIoDevices;
    std::array<DriveSensor, limit> disks_;
    struct Request {
        const DriveSensor* sensor{};
        std::size_t slot{};
        bool active{};
    };
    static void readDisk(Request request, DiskReading& result);
    std::array<DiskReading, limit> completed_;
    std::bitset<limit> eligible_;
    Milliseconds requestedBoot_{}, requestedAwake_{}, requestedPeriod_{};
    // Joined before the immutable sensor paths are released or rebound.
    std::optional<BackgroundReads<Request, DiskReading, limit>> worker_;
};
} // namespace procglass
