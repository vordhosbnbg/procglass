#include "collect/windows/ProcessScan.hpp"
#include "collect/windows/NativeHandle.hpp"
#include "collect/windows/NativeText.hpp"
#include "collect/windows/ProcessSnapshot.hpp"

#include <psapi.h>
#include <realtimeapiset.h>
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
struct Stamp {
    std::uint64_t wall{}, boot{};
};
Stamp timestamp() {
    FILETIME wall{};
    ULONGLONG boot{};
    GetSystemTimePreciseAsFileTime(&wall);
    QueryInterruptTimePrecise(&boot);
    return {ticks(wall), boot};
}
bool stableClock(Stamp begin, Stamp end) {
    if (!begin.wall || end.wall < begin.wall || end.boot < begin.boot)
        return false;
    const auto wall = end.wall - begin.wall, boot = end.boot - begin.boot;
    return std::max(wall, boot) - std::min(wall, boot) <= 20000; // 2 ms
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
    std::array<DWORD, 16384> pids;
    std::array<Entry, 16384> entries;
    std::array<wchar_t, 32768> image;
    std::vector<ProcessObservation> current, previous;
    ProcessReader reader;
    detail::ProcessSnapshot systemSnapshot;
    const unsigned build = detail::systemBuild();
    // The snapshot offset was verified against QueryProcessCycleTime on this build.
    const bool cyclesSupported = build == 26200;
    std::vector<detail::ProcessCharges> priorCharges, totals;
    std::vector<ProcessDiskCharge> deltas;
    std::array<detail::SnapshotProcess, limit> records;
    std::array<ProcessKey, limit> discoveries;
    struct Retained {
        ProcessKey key;
        detail::NativeHandle handle;
        std::uint64_t since{};
    };
    std::array<Retained, exitLimit> retained;
    std::array<ProcessExit, exitLimit> exits;
    unsigned exitCount{};
    Stamp lastQuery;
    std::size_t count{}, newCount{};
    ProcessCoverage coverage;
    explicit State(ProcessReader reader) : reader(reader) {
        current.reserve(limit);
        previous.reserve(limit);
        if (reader == ProcessReader::snapshot) {
            priorCharges.reserve(limit);
            totals.reserve(limit);
            deltas.reserve(limit);
        }
    }
    std::span<ProcessObservation> beginScan() {
        current.swap(previous);
        const auto old = std::span(previous).first(count);
        count = 0;
        coverage.work.processScan = true;
        return old;
    }
    ProcessObservation& append(ProcessKey key, std::span<ProcessObservation> old) {
        // Keep constructed slots through subsequent scans, including debug iterator bookkeeping.
        if (count == current.size())
            current.emplace_back();
        auto& out = current[count++];
        out.key = key;
        out.cpuFromBirth = false;
        out.cpuCycles.reset();
        const auto it = std::ranges::lower_bound(old, key, {}, &ProcessObservation::key);
        if (it != old.end() && it->key == key) {
            out.parent = it->parent;
            out.laneBoundary = it->laneBoundary;
            out.command.swap(it->command);
            out.executable.swap(it->executable);
            out.executableClipped = it->executableClipped;
        } else {
            out.laneBoundary.reset();
            out.command.clear();
            out.executable.clear();
            out.executableClipped = false;
        }
        return out;
    }
    void finishScan() {
        detail::assignJobBoundaries(std::span(current).first(count));
        if (previous.size() < count)
            previous.resize(count);
    }
    void collectExits(Stamp before, bool continuous) {
        const auto live = std::span(current).first(count);
        for (auto& item : retained) {
            if (!item.handle)
                continue;
            if (!continuous) {
                item.handle.reset();
                continue;
            }
            if (std::ranges::binary_search(live, item.key, {}, &ProcessObservation::key)) {
                if (before.boot - item.since < 20000000) { // Only pin short workers for up to two seconds.
                    ++coverage.retainedHandles;
                    continue;
                }
            } else {
                FILETIME created{}, exited{}, kernel{}, user{};
                if (WaitForSingleObject(item.handle.get(), 0) == WAIT_OBJECT_0 &&
                    GetProcessTimes(item.handle.get(), &created, &exited, &kernel, &user) &&
                    ticks(created) == item.key.started && ticks(exited) >= lastQuery.wall &&
                    ticks(exited) <= before.wall &&
                    ticks(user) <= std::numeric_limits<std::uint64_t>::max() - ticks(kernel)) {
                    auto& exit = exits[exitCount++];
                    exit = {item.key, ticks(kernel) + ticks(user)};
                    ULONG64 cycles{};
                    if (cyclesSupported && QueryProcessCycleTime(item.handle.get(), &cycles))
                        exit.cpuCycles = cycles;
                } else
                    ++coverage.exitOmitted;
            }
            item.handle.reset();
        }
        std::ranges::sort(std::span(exits).first(exitCount), {}, &ProcessExit::key);
        if (!continuous)
            return;
        auto slot = retained.begin();
        unsigned attempts{};
        for (const auto key : std::span(discoveries).first(newCount)) {
            while (slot != retained.end() && slot->handle)
                ++slot;
            if (slot == retained.end() || attempts == exitLimit) {
                ++coverage.exitOmitted;
                continue;
            }
            ++attempts;
            auto handle =
                detail::ownHandle(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, key.pid));
            if (!handle && GetLastError() == ERROR_ACCESS_DENIED)
                ++coverage.exitDenied;
            FILETIME created{}, exited{}, kernel{}, user{};
            if (!handle || !GetProcessTimes(handle.get(), &created, &exited, &kernel, &user) ||
                ticks(created) != key.started) {
                ++coverage.exitOmitted;
                continue;
            }
            *slot++ = {key, std::move(handle), before.boot};
            ++coverage.retainedHandles;
        }
    }
    bool sampleSnapshot() {
        const auto before = timestamp();
        const auto total = systemSnapshot.read(records);
        const auto after = timestamp();
        coverage.queryBegin = before.wall;
        coverage.queryEnd = after.wall;
        if (!total) {
            lastQuery = {};
            totals.clear();
            for (auto& item : retained)
                item.handle.reset();
            return false;
        }
        const bool continuous = stableClock(lastQuery, before) && stableClock(before, after);
        const auto old = beginScan();
        coverage.snapshot = true;
        coverage.discovered = *total;
        const auto kept = std::min(*total, limit);
        coverage.work.omitted = *total - kept;
        coverage.enumerationTruncated = *total > kept;
        priorCharges.swap(totals);
        totals.clear();
        auto prior = priorCharges.begin();
        for (const auto& record : std::span(records).first(kept)) {
            auto& out = append(record.key, old);
            out.cpuTicks = record.cpuTicks;
            if (cyclesSupported)
                out.cpuCycles = record.cycles;
            out.residentBytes = record.workingSet;
            if (const auto charge = record.charges(build)) {
                totals.push_back(*charge);
                while (prior != priorCharges.end() && prior->key < record.key)
                    ++prior;
                if (prior != priorCharges.end() && prior->key == record.key)
                    if (const auto delta = detail::chargeDelta(*prior, *charge))
                        deltas.push_back({record.key, {delta->read, delta->written}});
            }
            if (!out.laneBoundary) {
                discoveries[newCount++] = record.key;
                out.cpuFromBirth =
                    continuous && record.key.started > lastQuery.wall && record.key.started < before.wall;
                out.parent = record.parent;
                if (!record.image.empty()) {
                    // The basename is already part of this snapshot. No per-PID name queries.
                    const auto units = std::min<std::size_t>(64, record.image.size() / sizeof(wchar_t));
                    std::memcpy(image.data(), record.image.data(), units * sizeof(wchar_t));
                    detail::assignUtf8<63>(out.command, {image.data(), units});
                }
            }
            if (out.command.empty())
                ++coverage.work.unlabeledTasks;
        }
        finishScan();
        collectExits(before, continuous);
        lastQuery = after;
        return true;
    }
    std::span<const Entry> readParents() {
        auto snapshot = detail::ownHandle(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
        PROCESSENTRY32W entry{};
        entry.dwSize = sizeof(entry);
        if (!snapshot || !Process32FirstW(snapshot.get(), &entry))
            return {};
        std::size_t used{};
        do {
            if (used == entries.size())
                break;
            entries[used++] = {entry.th32ProcessID, entry.th32ParentProcessID};
        } while (Process32NextW(snapshot.get(), &entry));
        auto rows = std::span(entries).first(used);
        std::ranges::sort(rows, {}, &Entry::pid);
        return rows;
    }
};

namespace {
void readImage(HANDLE handle, ProcessObservation& out, std::span<wchar_t> image) {
    DWORD units = static_cast<DWORD>(image.size());
    if (!QueryFullProcessImageNameW(handle, 0, image.data(), &units))
        return;
    const auto path = std::wstring_view(image.data(), units);
    out.executableClipped = detail::assignUtf8<512>(out.executable, path);
    std::ranges::replace(out.executable, '\\', '/');
    const auto separator = path.find_last_of(L"/\\");
    detail::assignUtf8<63>(out.command, separator == path.npos ? path : path.substr(separator + 1));
}
} // namespace

void detail::readProcessPath(ProcessKey key, ProcessObservation& result) {
    result.key = key;
    result.executable.clear();
    result.command.clear();
    result.invocationObserved.reset();
    const auto handle = ownHandle(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, key.pid));
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!handle || !GetProcessTimes(handle.get(), &created, &exited, &kernel, &user) || ticks(created) != key.started)
        return;
    std::array<wchar_t, 32768> image;
    readImage(handle.get(), result, image);
}

ProcessScan::ProcessScan(ProcessReader reader) : state_(std::make_unique<State>(reader)) {}
ProcessScan::~ProcessScan() = default;
std::span<const ProcessObservation> ProcessScan::processes() const {
    return state_->coverage.work.processScan ? std::span(state_->current).first(state_->count)
                                             : std::span<const ProcessObservation>{};
}
ProcessCoverage ProcessScan::coverage() const {
    return state_->coverage;
}
std::span<const ProcessKey> ProcessScan::discoveries() const {
    return std::span(state_->discoveries).first(state_->newCount);
}
std::span<const ProcessExit> ProcessScan::exits() const {
    return std::span(state_->exits).first(state_->exitCount);
}
std::span<const ProcessDiskCharge> ProcessScan::diskCharges() const {
    return state_->deltas;
}
bool ProcessScan::sample() {
    auto& state = *state_;
    state.coverage = {};
    state.newCount = 0;
    state.exitCount = 0;
    state.deltas.clear();
    if (state.reader == ProcessReader::snapshot && state.sampleSnapshot())
        return true;
    auto& coverage = state.coverage;
    FILETIME before{};
    GetSystemTimePreciseAsFileTime(&before);
    std::optional<std::span<const State::Entry>> parents;
    DWORD bytes{};
    if (!K32EnumProcesses(state.pids.data(), sizeof(state.pids), &bytes) || bytes > sizeof(state.pids))
        return false;
    const auto previous = state.beginScan();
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
        if (!handle && GetLastError() == ERROR_ACCESS_DENIED)
            ++coverage.accessDenied;
        FILETIME created{}, exited{}, kernel{}, user{};
        if (!handle || WaitForSingleObject(handle.get(), 0) != WAIT_TIMEOUT ||
            !GetProcessTimes(handle.get(), &created, &exited, &kernel, &user) ||
            // A PID reused after enumeration must not inherit the previous process's parent.
            ticks(created) > ticks(before) || ticks(user) > std::numeric_limits<std::uint64_t>::max() - ticks(kernel)) {
            ++coverage.work.missedProcesses;
            continue;
        }
        const ProcessKey key{pid, ticks(created)};
        auto& out = state.append(key, previous);
        if (!out.laneBoundary) {
            // A stable population needs only the numeric PID enumeration. Snapshot the tree
            // once on discovery, with this handle pinning the first new lifetime.
            if (!parents)
                parents = state.readParents();
            const auto row = std::ranges::lower_bound(*parents, pid, {}, &State::Entry::pid);
            out.parent = row != parents->end() && row->pid == pid ? row->parent : 0;
            readImage(handle.get(), out, state.image);
        }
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
    state.finishScan();
    return true;
}
} // namespace procglass::windows
