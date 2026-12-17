#pragma once
#include "collect/windows/CaptureClock.hpp"
#include "collect/windows/NvidiaIssue.hpp"
#include "core/HardwareHistory.hpp"

#include <filesystem>
#include <functional>
#include <span>
#include <string_view>

namespace procglass::windows::detail {
// Runs on the optional counter thread. Publish borrows a bounded batch
// synchronously and returns false to release the session.
using PmPublish = std::function<bool(std::span<const GpuCounterInterval>)>;
struct PmAdapter {
    std::uint64_t luid;
    std::string_view id;
};
#ifdef PROCGLASS_WINDOWS_GENERATED
[[nodiscard]] bool canGenerateProfile(PmAdapter adapter);
#endif
// Only interrupted sessions got past startup. The recorder discards the
// result if a settings change or shutdown cancelled this request.
[[nodiscard]] NvidiaIssue runNvidiaSession(const CaptureClock& clock, PmAdapter adapter,
                                           const std::filesystem::path& profileCache, const PmPublish& publish);
} // namespace procglass::windows::detail
