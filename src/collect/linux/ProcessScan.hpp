#pragma once

#include "core/ProcessKey.hpp"
#include <chrono>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace procglass {
struct ProcessStat {
    ProcessKey key;
    std::uint32_t parent{}, group{}, session{};
    std::int64_t terminal{};
    std::uint64_t cpuTicks{};
    std::int64_t residentPages{};
    std::string_view command; // Borrowed from the stat row.
};
struct ProcessIo {
    std::uint64_t readBytes{}, writtenBytes{};
};
[[nodiscard]] std::optional<ProcessStat> parseProcessStat(std::string_view row);
[[nodiscard]] std::optional<ProcessIo> parseProcessIo(std::string_view rows);
[[nodiscard]] std::string_view unifiedCgroup(std::string_view rows);

struct ProcessObservation {
    ProcessKey key;
    std::uint32_t parent{}, group{}, session{};
    std::int64_t terminal{};
    std::uint64_t cpuTicks{};
    std::optional<std::uint64_t> residentBytes;
    std::optional<ProcessIo> io;
    std::string command, executable, arguments, cgroup;
    bool executableClipped{}, argumentsClipped{};
    std::optional<std::uint64_t> cpuNanoseconds;
    std::uint64_t cgroupId{};
    std::optional<std::chrono::milliseconds> invocationObserved;
};
[[nodiscard]] bool readProcessInvocation(ProcessKey key, bool readMembership, ProcessObservation& target,
                                         const char* procRoot = "/proc");
struct ScanCoverage {
    unsigned discovered{}, missed{}, overflow{}, missingIo{}, missingGroup{};
};

enum class ProcessRead { all, cpuOnly };

class ProcessScan {
  public:
    static constexpr unsigned limit = 2048;
    explicit ProcessScan(const char* root = "/proc");
    [[nodiscard]] bool sample(ProcessRead read = ProcessRead::all);
    [[nodiscard]] std::span<const ProcessObservation> processes() const {
        return {slots_.data(), used_};
    }
    [[nodiscard]] ScanCoverage coverage() const {
        return coverage_;
    }

  private:
    std::string root_;
    long pageSize_{};
    std::vector<ProcessObservation> slots_;
    std::size_t used_{};
    ScanCoverage coverage_{};
};
} // namespace procglass
