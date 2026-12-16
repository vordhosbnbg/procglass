#pragma once
#include "core/ProcessKey.hpp"
#include <cstddef>
#include <optional>
#include <span>
#include <vector>

namespace procglass::windows::detail {
struct DiskCharges {
    std::uint64_t read{}, written{}, reads{}, writes{}, flushes{};
    bool operator==(const DiskCharges&) const = default;
};
struct ProcessCharges {
    ProcessKey key;
    DiskCharges total;
};
[[nodiscard]] unsigned systemBuild();
[[nodiscard]] std::optional<DiskCharges> chargeDelta(const ProcessCharges& before, const ProcessCharges& after);
// Views into one system query. Consume before the buffer is reused.
struct SnapshotProcess {
    ProcessKey key;
    std::uint32_t parent{};
    std::uint64_t cpuTicks{}, workingSet{}, cycles{};
    std::span<const std::byte> image;
    std::span<const std::byte> extension;
    [[nodiscard]] std::optional<ProcessCharges> charges(unsigned build) const;
};

// Returns the total non-idle population, validating even records beyond the output limit.
[[nodiscard]] std::optional<unsigned> decodeProcessSnapshot(std::span<const std::byte> bytes,
                                                            std::span<SnapshotProcess> output);

class ProcessSnapshot {
  public:
    [[nodiscard]] std::optional<unsigned> read(std::span<SnapshotProcess> output);

  private:
    std::vector<std::byte> buffer_;
};
} // namespace procglass::windows::detail
