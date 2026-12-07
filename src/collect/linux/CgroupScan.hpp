#pragma once
#include "collect/linux/ProcessScan.hpp"
#include "core/HardwareHistory.hpp"
#include <array>

namespace procglass {
struct TrackedDisk {
    unsigned slot{};
    std::uint64_t identity{}, generation{};
    bool operator==(const TrackedDisk&) const = default;
};
struct GroupDiskIo {
    unsigned slot{};
    ProcessIo io;
};
struct CgroupObservation {
    std::uint64_t id{}, parent{};
    std::string path;
    std::optional<std::uint64_t> cpuMicros;
    std::optional<ProcessIo> deviceIo;
    std::vector<GroupDiskIo> otherDisks{};
};
[[nodiscard]] std::optional<std::uint64_t> cgroupCpuMicros(std::string_view text);
[[nodiscard]] std::optional<ProcessIo> cgroupDeviceIo(std::string_view text, std::string_view device);

class CgroupScan {
  public:
    static constexpr unsigned limit = 1024;
    explicit CgroupScan(const char* root = "/sys/fs/cgroup");
    [[nodiscard]] bool sample(std::optional<std::uint64_t> disk, std::span<const TrackedDisk> others = {});
    [[nodiscard]] std::span<const CgroupObservation> groups() const {
        return {slots_.data(), used_};
    }
    [[nodiscard]] ScanCoverage coverage() const {
        return coverage_;
    }

  private:
    void visit(int fd, std::uint64_t parent, unsigned depth);
    std::string root_, path_;
    std::array<char, 32> device_{};
    struct DiskKey {
        unsigned slot{};
        std::array<char, 32> name{};
    };
    std::array<DiskKey, DeviceNames::maxIoDevices> extraKeys_{};
    std::size_t extraCount_{};
    std::array<char, 16385> scratch_;
    std::vector<CgroupObservation> slots_;
    std::size_t used_{};
    ScanCoverage coverage_{};
};
} // namespace procglass
