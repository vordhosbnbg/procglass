#include "app/ContributorName.hpp"
#include "app/TrayReadings.hpp"
#include "collect/AttributionCapture.hpp"
#include "collect/windows/NativeHandle.hpp"
#include "collect/windows/NativeText.hpp"
#include "collect/windows/ProcessScan.hpp"
#include "collect/windows/ProcessSnapshot.hpp"
#include "core/WorkloadTracks.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string_view>

namespace {
std::atomic<unsigned> allocations{};
bool countAllocations{};
} // namespace
void* operator new(std::size_t size) {
    if (countAllocations)
        ++allocations;
    if (auto* memory = std::malloc(size ? size : 1))
        return memory;
    throw std::bad_alloc();
}
void operator delete(void* memory) noexcept {
    std::free(memory);
}
void* operator new[](std::size_t size) {
    return ::operator new(size);
}
void operator delete[](void* memory) noexcept {
    ::operator delete(memory);
}
void operator delete(void* memory, std::size_t) noexcept {
    ::operator delete(memory);
}
void operator delete[](void* memory, std::size_t) noexcept {
    ::operator delete(memory);
}

namespace {
using namespace procglass;
using namespace std::chrono_literals;
using windows::detail::NativeHandle;
using windows::detail::ownHandle;

std::uint64_t ticks(FILETIME value) {
    return (std::uint64_t{value.dwHighDateTime} << 32) | value.dwLowDateTime;
}
const ProcessObservation* find(const windows::ProcessScan& scan, DWORD pid) {
    const auto rows = scan.processes();
    const auto it = std::ranges::find(rows, pid, [](const auto& row) { return row.key.pid; });
    return it == rows.end() ? nullptr : &*it;
}
int worker(std::string_view readyText, std::string_view stopText) {
    std::uintptr_t readyValue{}, stopValue{};
    if (std::from_chars(readyText.data(), readyText.data() + readyText.size(), readyValue).ec != std::errc{} ||
        std::from_chars(stopText.data(), stopText.data() + stopText.size(), stopValue).ec != std::errc{})
        return 2;
    auto ready = ownHandle(reinterpret_cast<HANDLE>(readyValue)), stop = ownHandle(reinterpret_cast<HANDLE>(stopValue));
    constexpr std::size_t bytes = 32 * 1024 * 1024;
    auto* memory =
        static_cast<volatile unsigned char*>(VirtualAlloc(nullptr, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!memory)
        return 2;
    for (std::size_t i = 0; i < bytes; i += 4096)
        memory[i] = 1;
    SetEvent(ready.get());
    const auto deadline = GetTickCount64() + 10000;
    while (WaitForSingleObject(stop.get(), 0) == WAIT_TIMEOUT && GetTickCount64() < deadline)
        for (std::size_t i = 0; i < bytes; i += 4096)
            memory[i] = static_cast<unsigned char>(memory[i] + 1);
    VirtualFree(const_cast<unsigned char*>(memory), 0, MEM_RELEASE);
    return 0;
}
struct Fixture {
    NativeHandle process, stop;
    ~Fixture() {
        if (process) {
            SetEvent(stop.get());
            if (WaitForSingleObject(process.get(), 5000) != WAIT_OBJECT_0) {
                TerminateProcess(process.get(), 2);
                WaitForSingleObject(process.get(), 5000);
            }
        }
    }
};
bool textBoundaries() {
    std::string text;
    if (!windows::detail::assignUtf8<4>(text, L"abc\u0436") || text != "abc")
        return false;
    if (windows::detail::assignUtf8<4>(text, L"\U0001F50D") || text != "\xF0\x9F\x94\x8D")
        return false;
    if (!windows::detail::assignUtf8<3>(text, L"\U0001F50D") || !text.empty())
        return false;
    const wchar_t invalid[]{static_cast<wchar_t>(0xD800), L'a'};
    return windows::detail::assignUtf8<63>(text, {invalid, 2}) && text.empty();
}
bool checkJobs() {
    // Two builds in one shell, one with an intermediate command interpreter. The PID order
    // deliberately differs from the creation order.
    std::array<ProcessObservation, 10> rows;
    const auto set = [&](unsigned index, unsigned started, unsigned parent, const char* name) {
        auto& row = rows[index];
        row.key = {index + 1, started};
        row.parent = parent;
        row.command = name;
        row.residentBytes = 1024;
    };
    set(0, 40, 4, "clang.exe");
    set(1, 10, 0, "PWSH.EXE");
    set(2, 20, 2, "cmake.exe");
    set(3, 30, 7, "cmd.exe");
    set(4, 21, 2, "cmake.exe");
    set(5, 41, 5, "clang.exe");
    set(6, 25, 3, "ninja.exe");
    set(7, 45, 99, "orphan.exe");
    set(8, 15, 5, "older.exe");
    set(9, 21, 5, "ambiguous.exe");
    windows::detail::assignJobBoundaries(rows);
    if (rows[7].parent || rows[8].parent || rows[9].parent)
        return false;
    AttributionCapture capture(10000000, 3, ProcessGrouping::explicitBoundaries);
    AttributionInput input{rows, {.processScan = true, .source = WorkloadCounterSource::windows}};
    input.period = 500ms;
    capture.observe(0ms, 0ms, input);
    rows[0].cpuTicks = 4000000;
    rows[2].cpuTicks = 1000000;
    rows[5].cpuTicks = 3000000;
    capture.observe(500ms, 500ms, input);
    const auto& work = capture.history();
    const auto* frame = work.at(250ms);
    if (!frame || !work.hasWindowsProcesses())
        return false;
    HoverContributors hover, tray;
    const auto& ranked = hover.prepare(work, *frame, {Resource::cpu});
    const auto* tooltip = trayContributors(tray, work, {Resource::cpu}, 500ms);
    if (ranked.count != 2 || !tooltip || tooltip->count != 2)
        return false;
    const auto job = ranked.ranked[0].subject;
    const auto worker = work.metadata(hover.busiestMember(job.slot)).ref;
    ContributorName label;
    if (work.metadata(job.slot).process.pid != 3 || work.metadata(worker.slot).process.pid != 1 ||
        work.metadata(ranked.ranked[1].subject.slot).process.pid != 5 || ranked.ranked[0].amount != 1 ||
        ranked.ranked[1].amount != .6 || tooltip->ranked[0].subject != job ||
        label.format(work, tray, job.slot) != "cmake.exe → ninja.exe → cmd.exe → clang.exe")
        return false;
    WorkloadTracks tracks;
    tracks.prepare(work, job);
    const auto* total = tracks.at(250ms);
    if (!total || (*total)[WorkMetric::resident].sum != 4096 || (*total)[WorkMetric::cpu].sum != 1)
        return false;
    tracks.prepare(work, job, worker);
    const auto* individual = tracks.at(250ms);
    if (!individual || (*individual)[WorkMetric::resident].sum != 1024 || (*individual)[WorkMetric::cpu].sum != .8)
        return false;
    WorkloadHistory saved;
    work.publishTo(saved);
    // The parent exits and its PID is reused by an unrelated process. The surviving worker
    // must keep its original root even after all parent observations have wrapped.
    input.processes = std::span(rows).first(1);
    capture.observe(1000ms, 1000ms, input);
    rows[3].key.started = 55;
    rows[3].parent = 0;
    rows[3].laneBoundary = LaneBoundary::root;
    input.processes = std::span(rows).first(4);
    for (auto time : {1500ms, 2000ms, 2500ms, 3000ms}) {
        rows[0].cpuTicks += 5000000;
        capture.observe(time, time, input);
    }
    const auto* latest = trayContributors(tray, work, {Resource::cpu}, 3000ms);
    if (!latest || latest->count != 1 || latest->ranked[0].subject != job)
        return false;
    input.processes = {};
    capture.observe(3500ms, 3500ms, input);
    rows[0].parent = 0;
    rows[0].laneBoundary = LaneBoundary::root;
    input.processes = std::span(rows).first(1);
    capture.observe(4000ms, 4000ms, input);
    capture.observe(4500ms, 4500ms, input);
    return work.contains(worker) && work.at(4250ms)->samples.front().subject == worker.slot &&
           work.metadata(work.metadata(worker.slot).parent).process.started == 30 && !work.at(250ms) &&
           saved.at(250ms) && saved.contains(worker) && saved.metadata(worker.slot).lane == job.slot;
}
bool checkSnapshot() {
    using windows::detail::decodeProcessSnapshot;
    using windows::detail::SnapshotProcess;
    // Two x64 records, deliberately out of PID order. One thread, no extension,
    // and a counted, non-null-terminated UTF-16 name on the first process.
    constexpr unsigned size = 256 + 80 + 8;
    std::array<std::byte, size + 256> bytes{};
    const auto put = [&](unsigned offset, auto value) { std::memcpy(bytes.data() + offset, &value, sizeof(value)); };
    put(0, size);
    put(4, 1u);
    put(8, std::uint64_t{100}); // private working set
    put(32, std::uint64_t{50});
    put(40, std::uint64_t{5000000010});
    put(48, std::uint64_t{3000});
    put(56, std::uint16_t{8});
    put(58, std::uint16_t{8});
    put(64, reinterpret_cast<std::uintptr_t>(bytes.data() + 336));
    put(80, std::uint64_t{81});
    put(88, std::uint64_t{42});
    put(144, std::uint64_t{9000000000}); // total working set
    std::memcpy(bytes.data() + 336, L"test", 8);
    put(size + 32, std::uint64_t{21});
    put(size + 80, std::uint64_t{42});
    std::array<SnapshotProcess, 2> rows;
    if (decodeProcessSnapshot(bytes, rows) != 2u || rows[0].key != ProcessKey{42, 21} ||
        rows[1].key != ProcessKey{81, 50} || rows[1].parent != 42 || rows[1].cpuTicks != 5000003010 ||
        rows[1].workingSet != 9000000000 || rows[1].image.size() != 8 ||
        std::memcmp(rows[1].image.data(), L"test", 8) || decodeProcessSnapshot(bytes, std::span(rows).first(1)) != 2u)
        return false;
    const auto valid = bytes;
    const auto rejects = [&](unsigned offset, auto value) {
        bytes = valid;
        put(offset, value);
        return !decodeProcessSnapshot(bytes, rows);
    };
    const auto base = reinterpret_cast<std::uintptr_t>(bytes.data());
    if (decodeProcessSnapshot({}, rows) || decodeProcessSnapshot(std::span(bytes).first(size), rows) ||
        decodeProcessSnapshot(std::span(bytes).first(size + 255), rows) || !rejects(0, 248u) || !rejects(0, 345u) ||
        !rejects(0, 1024u) || !rejects(4, 0xffffffffu) || !rejects(32, 0ull) || !rejects(40, -1ll) ||
        !rejects(48, -1ll) || !rejects(56, std::uint16_t{7}) || !rejects(58, std::uint16_t{6}) ||
        !rejects(58, std::uint16_t{16}) || !rejects(64, base - 8) || !rejects(64, base + 256) ||
        !rejects(64, base + size) || !rejects(80, 1ull << 32) || !rejects(88, 1ull << 32) || !rejects(size + 80, 81ull))
        return false;
    bytes = valid;
    put(size + 4, 1u);
    return !decodeProcessSnapshot(bytes, std::span(rows).first(1));
}
bool checkDelayedPaths() {
    ProcessObservation task;
    task.key = {17, 100};
    task.command = "sample.exe";
    task.laneBoundary = LaneBoundary::root;
    AttributionCapture capture(10000000, 5, ProcessGrouping::explicitBoundaries);
    AttributionInput input{std::span(&task, 1), {.processScan = true, .source = WorkloadCounterSource::windows}};
    input.period = 100ms;
    capture.observe(0ms, 0ms, input);
    capture.observe(100ms, 100ms, input);
    const auto& history = capture.history();
    const auto worker = history.at(50ms)->samples.front().subject;
    const auto original = history.metadata(worker).ref;
    WorkloadHistory saved;
    history.publishTo(saved);
    auto resolved = task;
    resolved.executable = "C:/first/sample.exe";
    resolved.invocationObserved = 155ms;
    const ProcessObservation* results[]{&resolved};
    input.resolvedInvocations = results;
    capture.observe(200ms, 200ms, input);
    input.resolvedInvocations = {};
    capture.observe(300ms, 300ms, input);
    if (!saved.metadata(worker).executable.empty() || !history.contains(original) ||
        history.at(250ms)->samples.front().subject != worker ||
        history.metadata(worker).executable != resolved.executable ||
        history.metadata(worker).invocationObserved != 155ms)
        return false;
    task.key.started = 200;
    capture.observe(400ms, 400ms, input);
    const auto next = history.at(350ms)->samples.front().subject;
    resolved.key = task.key;
    resolved.executable = "C:/second/sample.exe";
    resolved.invocationObserved = 430ms;
    task.key.started = 300;
    input.resolvedInvocations = results;
    capture.observe(500ms, 500ms, input);
    const auto last = history.at(450ms)->samples.front().subject;
    return history.metadata(worker).executable == "C:/first/sample.exe" &&
           history.metadata(next).executable == "C:/second/sample.exe" && history.metadata(last).executable.empty() &&
           !std::isfinite(history.at(450ms)->samples.front().cpuCores);
}
bool checkProcesses(windows::ProcessReader reader) {
    Fixture fixture;
    SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    auto ready = ownHandle(CreateEventW(&security, TRUE, FALSE, nullptr));
    fixture.stop = ownHandle(CreateEventW(&security, TRUE, FALSE, nullptr));
    std::array<wchar_t, 32768> path;
    const auto length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (!ready || !fixture.stop || !length || length == path.size())
        return false;
    auto command = L"\"" + std::wstring(path.data(), length) + L"\" --fixture " +
                   std::to_wstring(reinterpret_cast<std::uintptr_t>(ready.get())) + L" " +
                   std::to_wstring(reinterpret_cast<std::uintptr_t>(fixture.stop.get()));
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(path.data(), command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr,
                        &startup, &process))
        return false;
    fixture.process = ownHandle(process.hProcess);
    const auto thread = ownHandle(process.hThread);
    if (WaitForSingleObject(ready.get(), 5000) != WAIT_OBJECT_0)
        return false;
    windows::ProcessScan scan(reader);
    const bool snapshot = reader == windows::ProcessReader::snapshot;
    if (!scan.sample() || scan.coverage().snapshot != snapshot)
        return false;
    const auto* child = find(scan, process.dwProcessId);
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!child || !GetProcessTimes(fixture.process.get(), &created, &exited, &kernel, &user) ||
        child->key.started != ticks(created) || child->cpuTicks > ticks(kernel) + ticks(user) ||
        !child->residentBytes || *child->residentBytes < 16 * 1024 * 1024 || child->command.empty() ||
        child->executable.find('\\') != std::string::npos || child->parent != GetCurrentProcessId() || child->io ||
        !child->cgroup.empty() || child->laneBoundary != LaneBoundary::inherited)
        return false;
    const auto key = child->key;
    const auto cpu = child->cpuTicks;
    if (std::ranges::contains(scan.discoveries(), key) != snapshot)
        return false;
    ProcessObservation pathResult;
    windows::detail::readProcessPath(key, pathResult);
    if (pathResult.executable.empty() || pathResult.executable.find('\\') != std::string::npos)
        return false;
    windows::detail::readProcessPath({key.pid, key.started + 1}, pathResult);
    if (!pathResult.executable.empty() || !pathResult.command.empty())
        return false;
    AttributionCapture capture(10000000, 4, ProcessGrouping::explicitBoundaries);
    AttributionInput input{scan.processes(), scan.coverage().work};
    input.period = 500ms;
    capture.observe(0ms, 0ms, input);
    Sleep(150);
    if (!scan.sample() || !(child = find(scan, key.pid)) || child->key != key || child->cpuTicks <= cpu ||
        std::ranges::contains(scan.discoveries(), key))
        return false;
    input.processes = scan.processes();
    input.coverage = scan.coverage().work;
    capture.observe(150ms, 150ms, input);
    const auto* frame = capture.history().at(75ms);
    bool found{};
    if (!frame)
        return false;
    for (const auto& sample : frame->samples)
        if (capture.history().metadata(sample.subject).process == key) {
            found = sample.cpuCores > 0 && sample.residentBytes >= 16 * 1024 * 1024 &&
                    !std::isfinite(sample.readRate) && !std::isfinite(sample.writeRate);
        }
    if (!found)
        return false;

    std::array<ProcessKey, windows::ProcessScan::limit> previousKeys{};
    unsigned stableChecks{};
    for (unsigned attempt = 0; attempt < 32 && stableChecks < 3; ++attempt) {
        const auto rows = scan.processes();
        const auto oldSize = rows.size();
        for (std::size_t i = 0; i < oldSize; ++i) {
            previousKeys[i] = rows[i].key;
        }
        allocations = 0;
        countAllocations = true;
        const auto success = scan.sample();
        countAllocations = false;
        if (!success || scan.coverage().snapshot != snapshot)
            return false;
        const auto current = scan.processes();
        if (current.size() == oldSize && std::ranges::equal(std::span(previousKeys).first(oldSize), current, {},
                                                            std::identity{}, &ProcessObservation::key)) {
            if (allocations != 0) {
                std::fprintf(stderr, "Stable process scan allocated %u C++ buffers\n", allocations.load());
                return false;
            }
            ++stableChecks;
        }
    }
    if (stableChecks != 3) {
        std::fputs("Could not observe three stable process scans\n", stderr);
        return false;
    }
    const auto coverage = scan.coverage();
    std::printf(
        "Native processes: %zu/%u, missed=%u, omitted=%u, missing working sets=%u, stable allocation checks=%u\n",
        scan.processes().size(), coverage.discovered, coverage.work.missedProcesses, coverage.work.omitted,
        coverage.work.missingTaskMemory, stableChecks);
    SetEvent(fixture.stop.get());
    if (WaitForSingleObject(fixture.process.get(), 5000) != WAIT_OBJECT_0 || !scan.sample() || find(scan, key.pid))
        return false;
    return true;
}
} // namespace
int main(int argc, char** argv) {
    if (argc == 4 && std::string_view(argv[1]) == "--fixture")
        return worker(argv[2], argv[3]);
    if (!checkJobs() || !checkDelayedPaths()) {
        std::fputs("Windows job grouping or retained ancestry failed\n", stderr);
        return 1;
    }
    if (!checkSnapshot()) {
        std::fputs("Windows process snapshot validation failed\n", stderr);
        return 1;
    }
    return textBoundaries() && checkProcesses(windows::ProcessReader::handles) &&
                   checkProcesses(windows::ProcessReader::snapshot)
               ? 0
               : 1;
}
