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

struct CgroupMember {
    std::uint64_t id{};
    std::uint32_t pid{};
};
struct ResolvedCgroupPath {
    std::uint64_t id{};
    std::string path;
};
[[nodiscard]] bool readCgroupPath(CgroupMember member, std::string& path, const char* procRoot = "/proc",
                                  const char* cgroupRoot = "/sys/fs/cgroup");

class CgroupScan {
  public:
    static constexpr unsigned limit = 1024;
    static constexpr unsigned descriptorLimit = 256;
    explicit CgroupScan(const char* root = "/sys/fs/cgroup");
    ~CgroupScan();
    CgroupScan(const CgroupScan&) = delete;
    CgroupScan& operator=(const CgroupScan&) = delete;
    [[nodiscard]] bool sample(std::optional<std::uint64_t> disk, std::span<const TrackedDisk> others = {});
    [[nodiscard]] bool sampleCached(std::optional<std::uint64_t> disk, std::span<const TrackedDisk> others,
                                    bool reconcile);
    [[nodiscard]] std::span<const CgroupObservation> groups() const {
        return {slots_.data(), used_};
    }
    [[nodiscard]] ScanCoverage coverage() const {
        return coverage_;
    }
    [[nodiscard]] std::uint64_t topologyRevision() const {
        return topologyRevision_;
    }

  private:
    void setDisks(std::optional<std::uint64_t> disk, std::span<const TrackedDisk> others);
    [[nodiscard]] bool walk(bool cache);
    void visit(int fd, std::uint64_t parent, unsigned depth, bool cache);
    void readCounters(CgroupObservation& node, int directory);
    void closeCachedDirectories();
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
    std::array<int, descriptorLimit> cachedDirectories_;
    int cachedRoot_{-1};
    std::uint64_t topologyRevision_{};
    ScanCoverage coverage_{}, topologyCoverage_{};
};
} // namespace procglass
