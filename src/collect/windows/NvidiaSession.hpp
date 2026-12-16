#pragma once
#include "collect/windows/CaptureClock.hpp"
#include "core/HardwareHistory.hpp"

#include <filesystem>
#include <functional>
#include <span>

namespace procglass::windows::detail {
// Runs on the optional counter thread. Publish borrows a bounded batch
// synchronously and returns false to release the session.
using PmPublish = std::function<bool(std::span<const GpuCounterInterval>)>;
// Returns true if the driver started a session before collection ended.
[[nodiscard]] bool runNvidiaSession(const CaptureClock& clock, std::uint64_t luid,
                                    const std::filesystem::path& profileCache, const PmPublish& publish);
} // namespace procglass::windows::detail
