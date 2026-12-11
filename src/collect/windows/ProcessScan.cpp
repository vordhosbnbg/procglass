#include "collect/windows/ProcessScan.hpp"
#include "collect/windows/NativeHandle.hpp"
#include "collect/windows/NativeText.hpp"

#include <psapi.h>

#include <algorithm>
#include <array>
#include <limits>

namespace procglass::windows {
namespace {
std::uint64_t ticks(FILETIME value) {
    return (std::uint64_t{value.dwHighDateTime} << 32) | value.dwLowDateTime;
}
} // namespace

struct ProcessScan::State {
    // Retained numeric discovery scratch is 64 KiB, independent of process churn.
    std::array<DWORD, 16384> pids;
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
    DWORD bytes{};
    if (!K32EnumProcesses(state.pids.data(), sizeof(state.pids), &bytes) || bytes > sizeof(state.pids))
        return false;
    state.current.swap(state.previous);
    const auto previous = std::span(state.previous).first(state.count);
    state.count = 0;
    coverage.work.processScan = true;
    coverage.enumerationTruncated = bytes == sizeof(state.pids);
    // A full enumeration buffer gives only a lower bound on omitted processes.
    coverage.work.omitted = coverage.enumerationTruncated ? 1 : 0;
    auto pids = std::span(state.pids).first(bytes / sizeof(DWORD));
    std::ranges::sort(pids);
    pids = pids.first(static_cast<std::size_t>(std::unique(pids.begin(), pids.end()) - pids.begin()));
    for (const auto pid : pids) {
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
            ticks(user) > std::numeric_limits<std::uint64_t>::max() - ticks(kernel)) {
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
            out.command.swap(old->command);
            out.executable.swap(old->executable);
            out.executableClipped = old->executableClipped;
        } else {
            out.command.clear();
            out.executable.clear();
            out.executableClipped = false;
            state.readImage(handle.get(), out);
        }
        out.key = key;
        out.cpuTicks = ticks(kernel) + ticks(user);
        out.laneBoundary = LaneBoundary::root;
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
    if (state.previous.size() < state.count)
        state.previous.resize(state.count);
    return true;
}
} // namespace procglass::windows
