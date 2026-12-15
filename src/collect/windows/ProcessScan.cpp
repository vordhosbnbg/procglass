#include "collect/windows/ProcessScan.hpp"
#include "collect/windows/NativeHandle.hpp"
#include "collect/windows/NativeText.hpp"

#include <psapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>

namespace procglass::windows {
namespace {
std::uint64_t ticks(FILETIME value) {
    return (std::uint64_t{value.dwHighDateTime} << 32) | value.dwLowDateTime;
}
bool launcher(const std::string& name) {
    constexpr const char* names[]{
        "explorer.exe", "cmd.exe",     "powershell.exe", "pwsh.exe",      "WindowsTerminal.exe",
        "services.exe", "svchost.exe", "wininit.exe",    "taskhostw.exe", "devenv.exe",
        "Code.exe",     "bash.exe",    "sh.exe"};
    return std::ranges::any_of(names, [&](const char* entry) { return _stricmp(name.c_str(), entry) == 0; });
}
bool buildDriver(const std::string& name) {
    constexpr const char* names[]{"cmake.exe", "ninja.exe", "msbuild.exe", "make.exe", "nmake.exe"};
    return std::ranges::any_of(names, [&](const char* entry) { return _stricmp(name.c_str(), entry) == 0; });
}
} // namespace

void detail::assignJobBoundaries(std::span<ProcessObservation> processes) {
    const auto parentOf = [processes](const ProcessObservation& child) -> const ProcessObservation* {
        const auto it = std::ranges::lower_bound(processes, child.parent, {}, [](const auto& p) { return p.key.pid; });
        if (it == processes.end() || it->key.pid != child.parent || !it->key.started ||
            it->key.started >= child.key.started)
            return nullptr;
        return &*it;
    };
    for (auto& child : processes) {
        if (child.laneBoundary)
            continue;
        const auto* parent = parentOf(child);
        if (!parent || parent->command.empty()) {
            child.parent = 0;
            child.laneBoundary = LaneBoundary::root;
            continue;
        }
        bool split = launcher(parent->command) || buildDriver(child.command);
        // A build can launch compilers through cmd.exe and invoke other build tools.
        // Keep those workers together, but separate sibling builds from the same shell.
        for (auto* p = parent; split && p; p = parentOf(*p)) {
            if (buildDriver(p->command))
                split = false;
            if (!launcher(p->command))
                break;
        }
        child.laneBoundary = split ? LaneBoundary::root : LaneBoundary::inherited;
    }
}

struct ProcessScan::State {
    struct Entry {
        DWORD pid, parent;
    };
    std::array<Entry, 16384> entries;
    std::array<wchar_t, 32768> image;
    std::vector<ProcessObservation> current, previous;
    std::size_t count{};
    ProcessCoverage coverage;
    State() {
        current.reserve(limit);
        previous.reserve(limit);
    }
    void readImage(HANDLE handle, ProcessObservation& out) {
        DWORD units = static_cast<DWORD>(image.size());
        if (!QueryFullProcessImageNameW(handle, 0, image.data(), &units))
            return;
        const auto path = std::wstring_view(image.data(), units);
        out.executableClipped = detail::assignUtf8<512>(out.executable, path);
        std::ranges::replace(out.executable, '\\', '/');
        const auto separator = path.find_last_of(L"/\\");
        detail::assignUtf8<63>(out.command, separator == path.npos ? path : path.substr(separator + 1));
    }
};

ProcessScan::ProcessScan() : state_(std::make_unique<State>()) {}
ProcessScan::~ProcessScan() = default;
std::span<const ProcessObservation> ProcessScan::processes() const {
    return state_->coverage.work.processScan ? std::span(state_->current).first(state_->count)
                                             : std::span<const ProcessObservation>{};
}
ProcessCoverage ProcessScan::coverage() const {
    return state_->coverage;
}
bool ProcessScan::sample() {
    auto& state = *state_;
    state.coverage = {};
    auto& coverage = state.coverage;
    FILETIME before{};
    GetSystemTimePreciseAsFileTime(&before);
    auto snapshot = detail::ownHandle(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (!snapshot || !Process32FirstW(snapshot.get(), &entry))
        return false;
    std::size_t count{};
    do {
        if (count == state.entries.size()) {
            coverage.enumerationTruncated = true;
            ++coverage.work.omitted;
            break;
        }
        state.entries[count++] = {entry.th32ProcessID, entry.th32ParentProcessID};
    } while (Process32NextW(snapshot.get(), &entry));
    if (!coverage.enumerationTruncated && GetLastError() != ERROR_NO_MORE_FILES)
        return false;
    snapshot.reset();
    state.current.swap(state.previous);
    const auto previous = std::span(state.previous).first(state.count);
    state.count = 0;
    coverage.work.processScan = true;
    auto entries = std::span(state.entries).first(count);
    std::ranges::sort(entries, {}, &State::Entry::pid);
    for (const auto [pid, parent] : entries) {
        if (!pid)
            continue; // Idle is already represented by machine CPU counters.
        ++coverage.discovered;
        if (state.count == limit) {
            ++coverage.work.omitted;
            continue;
        }
        const auto handle = detail::ownHandle(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid));
        FILETIME created{}, exited{}, kernel{}, user{};
        if (!handle || WaitForSingleObject(handle.get(), 0) != WAIT_TIMEOUT ||
            !GetProcessTimes(handle.get(), &created, &exited, &kernel, &user) ||
            // A PID reused after enumeration must not inherit the previous process's parent.
            ticks(created) > ticks(before) || ticks(user) > std::numeric_limits<std::uint64_t>::max() - ticks(kernel)) {
            ++coverage.work.missedProcesses;
            continue;
        }
        const ProcessKey key{pid, ticks(created)};
        const auto old = std::ranges::lower_bound(previous, pid, {},
                                                  [](const ProcessObservation& process) { return process.key.pid; });
        // Keep constructed slots through subsequent scans. Even empty standard-library strings can hold
        // iterator bookkeeping in a debug build.
        if (state.count == state.current.size())
            state.current.emplace_back();
        auto& out = state.current[state.count++];
        const bool known = old != previous.end() && old->key == key;
        if (known) {
            out.parent = old->parent;
            out.laneBoundary = old->laneBoundary;
            out.command.swap(old->command);
            out.executable.swap(old->executable);
            out.executableClipped = old->executableClipped;
        } else {
            out.parent = parent;
            out.laneBoundary.reset();
            out.command.clear();
            out.executable.clear();
            out.executableClipped = false;
            state.readImage(handle.get(), out);
        }
        out.key = key;
        out.cpuTicks = ticks(kernel) + ticks(user);
        if (out.command.empty())
            ++coverage.work.unlabeledTasks;
        PROCESS_MEMORY_COUNTERS memory{};
        memory.cb = sizeof(memory);
        out.residentBytes.reset();
        if (K32GetProcessMemoryInfo(handle.get(), &memory, sizeof(memory)))
            out.residentBytes = memory.WorkingSetSize;
        else
            ++coverage.work.missingTaskMemory;
    }
    detail::assignJobBoundaries(std::span(state.current).first(state.count));
    if (state.previous.size() < state.count)
        state.previous.resize(state.count);
    return true;
}
} // namespace procglass::windows
