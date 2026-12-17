#pragma once
#include "collect/windows/NativeHandle.hpp"
#include "collect/windows/NvidiaIssue.hpp"
#include <string>
#include <string_view>

namespace procglass::windows::detail::task {
inline constexpr wchar_t namePrefix[] = L"ProcGlass NVIDIA Sampler ";
struct Identity {
    std::wstring sid, folder, desktop, sampler, pipe;
};

// A scheduled process accepts no command-line data. Both ends derive this
// identity from the Windows known folder, their own user and logon session.
[[nodiscard]] Identity identity();
[[nodiscard]] bool trustedFiles(const Identity& id);
[[nodiscard]] bool peer(HANDLE process, const Identity& id, bool sampler);
[[nodiscard]] bool protectedAcl(PSID owner, PACL acl);
[[nodiscard]] NvidiaTask inspect();
[[nodiscard]] bool run();
[[nodiscard]] NvidiaTaskResult configure(NvidiaTaskAction action);
[[nodiscard]] int apply(NvidiaTaskAction action, std::string_view expectedSid);
[[nodiscard]] int uninstall();
} // namespace procglass::windows::detail::task
