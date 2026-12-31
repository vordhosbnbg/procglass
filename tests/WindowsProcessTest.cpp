#include "app/ContributorName.hpp"
#include "app/TrayReadings.hpp"
#include "collect/AttributionCapture.hpp"
#include "collect/windows/CaptureClock.hpp"
#include "collect/windows/NativeHandle.hpp"
#include "collect/windows/NativeText.hpp"
#include "collect/windows/NetworkScan.hpp"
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
#include <thread>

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
NativeHandle eventHandle(std::string_view value) {
    std::uintptr_t address{};
    const auto end = value.data() + value.size();
    const auto parsed = std::from_chars(value.data(), end, address);
    if (parsed.ec != std::errc{} || parsed.ptr != end)
        return {};
    return ownHandle(reinterpret_cast<HANDLE>(address));
}
constexpr unsigned pulseDurations[]{2, 8, 16, 32};
int worker(const char* readyText, const char* stopText, const char* runText, bool pulse = false) {
    auto ready = eventHandle(readyText), stop = eventHandle(stopText);
    auto run = runText ? eventHandle(runText) : NativeHandle{};
    if (!ready || !stop || (runText && !run))
        return 2;
    if (pulse) {
        if (!run)
            return 2;
        const HANDLE events[]{stop.get(), run.get()};
        for (unsigned i = 0;; ++i) {
            SetEvent(ready.get());
            if (WaitForMultipleObjects(2, events, FALSE, 5000) != WAIT_OBJECT_0 + 1)
                return 0;
            const auto deadline =
                std::chrono::steady_clock::now() + Milliseconds{pulseDurations[i % std::size(pulseDurations)]};
            while (std::chrono::steady_clock::now() < deadline)
                YieldProcessor();
        }
    }
    constexpr std::size_t bytes = 32 * 1024 * 1024;
    for (;;) {
        if (run) {
            SetEvent(ready.get());
            const HANDLE events[]{stop.get(), run.get()};
            if (WaitForMultipleObjects(2, events, FALSE, 5000) != WAIT_OBJECT_0 + 1)
                return 0;
        }
        auto* memory = static_cast<volatile unsigned char*>(
            VirtualAlloc(nullptr, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        if (!memory)
            return 2;
        for (std::size_t i = 0; i < bytes; i += 4096)
            memory[i] = 1;
        SetEvent(ready.get());
        const auto deadline = GetTickCount64() + 10000;
        while (WaitForSingleObject(stop.get(), 0) == WAIT_TIMEOUT && GetTickCount64() < deadline &&
               (!run || WaitForSingleObject(run.get(), 0) == WAIT_OBJECT_0))
            for (std::size_t i = 0; i < bytes; i += 4096)
                memory[i] = static_cast<unsigned char>(memory[i] + 1);
        VirtualFree(const_cast<unsigned char*>(memory), 0, MEM_RELEASE);
        if (!run || GetTickCount64() >= deadline)
            return 0;
    }
}
struct Fixture {
    NativeHandle process, stop, ready, run;
    DWORD pid{};
    bool launch(bool alternate = false, bool pulse = false) {
        SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
        ready = ownHandle(CreateEventW(&security, FALSE, FALSE, nullptr));
        stop = ownHandle(CreateEventW(&security, TRUE, FALSE, nullptr));
        if (alternate)
            run = ownHandle(CreateEventW(&security, !pulse, FALSE, nullptr));
        std::array<wchar_t, 32768> path;
        const auto length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (!ready || !stop || (alternate && !run) || !length || length == path.size())
            return false;
        auto command = L"\"" + std::wstring(path.data(), length) + (pulse ? L"\" --cycle-fixture" : L"\" --fixture");
        for (auto handle : {ready.get(), stop.get(), run.get()})
            if (handle)
                command += L" " + std::to_wstring(reinterpret_cast<std::uintptr_t>(handle));
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION child{};
        if (!CreateProcessW(path.data(), command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr,
                            &startup, &child))
            return false;
        process = ownHandle(child.hProcess);
        const auto thread = ownHandle(child.hThread);
        pid = child.dwProcessId;
        return WaitForSingleObject(ready.get(), 5000) == WAIT_OBJECT_0;
    }
    bool activate(bool active) {
        return (active ? SetEvent(run.get()) : ResetEvent(run.get())) &&
               WaitForSingleObject(ready.get(), 5000) == WAIT_OBJECT_0;
    }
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
    put(8, std::uint64_t{100});          // private working set
    put(24, std::uint64_t{90000000001}); // Thread cycles, independent of CPU time.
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
        rows[1].cycles != 90000000001 || rows[0].cycles || rows[1].workingSet != 9000000000 ||
        rows[1].image.size() != 8 || std::memcmp(rows[1].image.data(), L"test", 8) ||
        decodeProcessSnapshot(bytes, std::span(rows).first(1)) != 2u)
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
bool checkLifetimeEdges() {
    ProcessObservation task;
    task.key = {17, 100};
    task.command = "sample.exe";
    task.cpuTicks = 4000000;
    task.cpuCycles = 5000000000;
    task.residentBytes = 5000;
    task.laneBoundary = LaneBoundary::root;
    AttributionCapture capture(10000000, 8, ProcessGrouping::explicitBoundaries);
    AttributionInput input{std::span(&task, 1), {.processScan = true, .source = WorkloadCounterSource::windows}};
    input.period = 100ms;
    capture.observe(0ms, 0ms, input);
    const auto& history = capture.history();
    if (std::isfinite(history.frame(0).samples.front().cpuCores))
        return false;
    // A previous process exits and its PID is reused in the same interval.
    const ProcessExit final{task.key, 4250000, 10000000001};
    input.exits = std::span(&final, 1);
    task.key.started = 200;
    task.cpuTicks = 500000;
    task.cpuCycles = 9000000;
    task.cpuFromBirth = true;
    capture.observe(100ms, 100ms, input);
    WorkloadHistory saved;
    history.publishTo(saved);
    const auto* edge = saved.at(50ms);
    if (!edge || edge->liveSamples().size() != 1 || edge->samples.size() != 2 ||
        saved.metadata(edge->samples.back().subject).process != final.key ||
        saved.metadata(edge->samples.front().subject).process != task.key || edge->samples.front().cpuCores != .5 ||
        edge->samples.front().cpuCycles(WorkloadCounterSource::windows) != 9000000 ||
        edge->samples.back().cpuCycles(WorkloadCounterSource::windows) != 5000000001 ||
        edge->samples.back().cpuCores != .25 || std::isfinite(edge->samples.back().residentBytes))
        return false;
    // Stale final counters cannot add work to another lifetime or bridge a suspend.
    task.cpuFromBirth = false;
    capture.observe(200ms, 200ms, input);
    if (history.at(150ms)->samples.size() != 1 || history.at(150ms)->samples.front().cpuCores != 0 ||
        history.at(150ms)->samples.front().cpuCycles(WorkloadCounterSource::windows) != 0)
        return false;
    ProcessExit last{task.key, 499999};
    input.exits = std::span(&last, 1);
    input.processes = {};
    capture.observe(300ms, 300ms, input);
    if (!history.at(250ms)->samples.empty())
        return false;
    input.processes = std::span(&task, 1);
    capture.observe(400ms, 400ms, input);
    last.cpuTicks = 1000000;
    input.processes = {};
    capture.observe(500ms, 400ms, input);
    return !history.at(450ms) && history.frame(history.frameCount() - 1).samples.empty();
}
bool checkProcesses(windows::ProcessReader reader) {
    Fixture fixture;
    windows::ProcessScan scan(reader);
    const bool snapshot = reader == windows::ProcessReader::snapshot;
    if (!scan.sample() || scan.coverage().retainedHandles || !scan.diskCharges().empty() ||
        std::ranges::any_of(scan.processes(), &ProcessObservation::cpuFromBirth))
        return false;
    Sleep(20);
    if (!fixture.launch())
        return false;
    if (!scan.sample() || scan.coverage().snapshot != snapshot)
        return false;
    const auto* child = find(scan, fixture.pid);
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!child || !GetProcessTimes(fixture.process.get(), &created, &exited, &kernel, &user) ||
        child->key.started != ticks(created) || child->cpuTicks > ticks(kernel) + ticks(user) ||
        !child->residentBytes || *child->residentBytes < 16 * 1024 * 1024 || child->command.empty() ||
        child->executable.find('\\') != std::string::npos || child->parent != GetCurrentProcessId() || child->io ||
        !child->cgroup.empty() || child->laneBoundary != LaneBoundary::inherited)
        return false;
    const auto key = child->key;
    const auto cpu = child->cpuTicks;
    const auto baseline = child->cpuCycles;
    const bool qualified = snapshot && windows::detail::systemBuild() == 26200;
    if (baseline.has_value() != qualified)
        return false;
    if (std::ranges::contains(scan.discoveries(), key) != snapshot || child->cpuFromBirth != snapshot ||
        scan.coverage().retainedHandles > windows::ProcessScan::exitLimit)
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
        std::ranges::contains(scan.discoveries(), key) || child->cpuFromBirth)
        return false;
    input.processes = scan.processes();
    input.coverage = scan.coverage().work;
    input.diskCharges = scan.diskCharges();
    const bool charges = qualified;
    if (std::ranges::contains(input.diskCharges, key, &ProcessDiskCharge::key) != charges)
        return false;
    capture.observe(150ms, 150ms, input);
    const auto* frame = capture.history().at(75ms);
    bool found{};
    if (!frame)
        return false;
    for (const auto& sample : frame->samples)
        if (capture.history().metadata(sample.subject).process == key) {
            if (sample.cpuCycles(WorkloadCounterSource::windows).has_value() != qualified ||
                (qualified && (!child->cpuCycles || *child->cpuCycles <= *baseline ||
                               *child->cpuCycles - *baseline != sample.cpuCycles(WorkloadCounterSource::windows))))
                return false;
            found = sample.cpuCores > 0 && sample.residentBytes >= 16 * 1024 * 1024 &&
                    std::isfinite(sample.readRate) == charges && std::isfinite(sample.writeRate) == charges;
        }
    if (!found)
        return false;

    windows::NetworkScan network;
    const auto totals = network.read(scan.processes(), 150ms);
    if (network.coverage().supported && !std::ranges::contains(totals, key, &NetworkTotal::key))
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
        const auto readings = network.read(scan.processes(), 250ms + attempt * 100ms);
        countAllocations = false;
        if (!success || scan.coverage().snapshot != snapshot)
            return false;
        const auto current = scan.processes();
        const auto stats = network.coverage();
        if (stats.retained > windows::NetworkScan::handleLimit ||
            readings.size() + stats.denied + stats.missing + stats.exitedDuringScan != current.size() ||
            network.exits().size() > windows::NetworkScan::handleLimit ||
            !std::ranges::is_sorted(network.exits(), {}, &NetworkTotal::key))
            return false;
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
    windows::NetworkScan held, racing;
    ProcessObservation target;
    target.key = key;
    const auto single = std::span(&target, 1);
    const auto readable = held.read(single, 3s).size() == 1;
    if ((racing.read(single, 3s).size() == 1) != readable || !held.exits().empty())
        return false;
    Sleep(30);
    SetEvent(fixture.stop.get());
    if (WaitForSingleObject(fixture.process.get(), 5000) != WAIT_OBJECT_0 ||
        std::ranges::contains(network.read(scan.processes(), 4s), key, &NetworkTotal::key) || !scan.sample() ||
        find(scan, key.pid) || !GetProcessTimes(fixture.process.get(), &created, &exited, &kernel, &user))
        return false;
    // One scan sees the disappearance. The other still has a process
    // snapshot from before the same exit. No second handle is opened.
    allocations = 0;
    countAllocations = true;
    const bool empty = held.read({}, 4s).empty() && racing.read(single, 4s).empty();
    countAllocations = false;
    if (!empty || allocations || held.coverage().retained || racing.coverage().retained || held.coverage().opened ||
        racing.coverage().opened)
        return false;
    if (readable) {
        const auto reference = windows::detail::readNetworkCounters(fixture.process.get());
        if (!reference || racing.coverage().exitedDuringScan != 1 || held.coverage().exitedDuringScan)
            return false;
        for (const auto& source : {held.exits(), racing.exits()})
            if (source.size() != 1 || source[0].key != key || source[0].bytes != *reference)
                return false;
    }
    if (!held.read({}, 5s).empty() || !held.exits().empty() || !racing.read({}, 5s).empty() || !racing.exits().empty())
        return false;
    const auto exits = scan.exits();
    const auto last = std::ranges::find(exits, key, &ProcessExit::key);
    if (!snapshot)
        return last == exits.end();
    ULONG64 cycles{};
    if (last == exits.end() || last->cpuCycles.has_value() != qualified ||
        (qualified && (!QueryProcessCycleTime(fixture.process.get(), &cycles) || last->cpuCycles != cycles)))
        return false;
    return last->cpuTicks == ticks(kernel) + ticks(user) && scan.sample() &&
           !std::ranges::contains(scan.exits(), key, &ProcessExit::key);
}
// Compare the raw snapshot field against both held process handles while
// the two workers are waiting. One idle interval follows every four pairs.
bool checkCycles(Milliseconds period) {
    std::array<Fixture, 2> workers;
    if (!workers[0].launch(true, true) || !workers[1].launch(true, true))
        return false;
    windows::detail::ProcessSnapshot snapshot;
    std::array<windows::detail::SnapshotProcess, windows::ProcessScan::limit> rows;
    struct Reading {
        std::uint64_t ticks{}, cycles{}, reference{};
    };
    using Pair = std::array<Reading, 2>;
    const auto observe = [&](Pair& values) {
        const auto count = snapshot.read(rows);
        if (!count || *count > rows.size())
            return false;
        const auto records = std::span(rows).first(*count);
        for (unsigned i = 0; i < workers.size(); ++i) {
            const auto& child = workers[i];
            const auto item = std::ranges::find(records, child.pid, [](const auto& r) { return r.key.pid; });
            FILETIME created{}, exited{}, kernel{}, user{};
            ULONG64 cycles{};
            if (item == records.end() || !GetProcessTimes(child.process.get(), &created, &exited, &kernel, &user) ||
                item->key.started != ticks(created) || !QueryProcessCycleTime(child.process.get(), &cycles))
                return false;
            values[i] = {item->cpuTicks, item->cycles, cycles};
        }
        return true;
    };
    Pair previous{};
    if (!observe(previous))
        return false;
    const auto stamp = [] {
        LARGE_INTEGER qpc{};
        QueryPerformanceCounter(&qpc);
        return qpc.QuadPart;
    };
    LARGE_INTEGER hz{};
    QueryPerformanceFrequency(&hz);
    const auto start = std::chrono::steady_clock::now();
    bool valid = true;
    std::puts("period_ms,step,active,pulse_ms,qpc_hz,issued,finished,before,after,ticks_a,ticks_b,cycles_a,cycles_b,"
              "reference_a,reference_b");
    const auto count = period == 100ms ? 90 : 45;
    for (int step = 0; step < count; ++step) {
        const auto index = step % 9;
        const auto active = index == 8 ? -1 : index % 2;
        const auto issued = stamp();
        if (active >= 0 && !workers[active].activate(true))
            return false;
        const auto finished = stamp();
        std::this_thread::sleep_until(start + (step + 1) * period);
        Pair current{};
        const auto before = stamp();
        if (!observe(current))
            return false;
        const auto after = stamp();
        for (unsigned i = 0; i < 2; ++i) {
            auto& x = current[i];
            const auto& y = previous[i];
            if (x.ticks < y.ticks || x.cycles < y.cycles || x.reference < y.reference)
                return false;
            valid &= x.cycles == x.reference && y.cycles == y.reference;
        }
        const auto a = current[0].cycles - previous[0].cycles;
        const auto b = current[1].cycles - previous[1].cycles;
        valid &= active < 0 ? (!a && !b) : active == 0 ? (a > b) : (b > a);
        std::printf("%lld,%d,%d,%u,%lld,%lld,%lld,%lld,%lld,%llu,%llu,%llu,%llu,%llu,%llu\n", period.count(), step,
                    active, active < 0 ? 0 : pulseDurations[index / 2], hz.QuadPart, issued, finished, before, after,
                    current[0].ticks - previous[0].ticks, current[1].ticks - previous[1].ticks, a, b,
                    current[0].reference - previous[0].reference, current[1].reference - previous[1].reference);
        previous = current;
    }
    return valid;
}

// Opt-in native trial. Check the actual capture intervals without imposing a timing threshold on CI.
bool checkBursts() {
    std::array<Fixture, 2> workers;
    if (!workers[0].launch(true) || !workers[1].launch(true))
        return false;
    windows::ProcessScan scan(windows::ProcessReader::snapshot);
    AttributionCapture capture(10000000, 32, ProcessGrouping::explicitBoundaries);
    windows::CaptureClock clock;
    const auto observe = [&] {
        const auto before = clock.now();
        if (!scan.sample() || !scan.coverage().snapshot)
            return false;
        const auto after = clock.now();
        AttributionInput input{scan.processes(), scan.coverage().work};
        input.period = 100ms;
        capture.observe(before.boot + (after.boot - before.boot) / 2, before.awake + (after.awake - before.awake) / 2,
                        input);
        return true;
    };
    const auto& history = capture.history();
    const auto start = std::chrono::steady_clock::now();
    if (!observe())
        return false;
    SubjectRef job;
    for (const auto& sample : history.frame(0).samples) {
        const auto& meta = history.metadata(sample.subject);
        if (meta.process.pid == GetCurrentProcessId())
            job = history.metadata(meta.lane).ref;
    }
    if (!history.contains(job))
        return false;
    HoverContributors hover;
    constexpr unsigned count = 20;
    const auto winner = [&](const WorkFrame& frame, Resource resource, DWORD pid) {
        const auto& list = hover.prepare(history, frame, {resource, job});
        if (!list.count)
            return false;
        const auto& meta = history.metadata(list.ranked[0].subject.slot);
        return meta.process.pid == pid && meta.parentPid == GetCurrentProcessId() && meta.lane == job.slot;
    };
    for (unsigned i = 0; i <= count; ++i) {
        auto& worker = workers[i % 2];
        if (i < count && !worker.activate(true))
            return false;
        std::this_thread::sleep_until(start + (i + 1) * 100ms);
        if (!observe() || (i < count && !worker.activate(false)))
            return false;
        const auto& frame = history.frame(i + 1);
        // CPU is the delta ending at this scan. Resident bytes are the gauge
        // observed at the beginning of the next retained interval.
        if (frame.begin == frame.end || (i < count && !winner(frame, Resource::cpu, worker.pid)) ||
            (i && !winner(frame, Resource::memory, workers[(i - 1) % 2].pid)))
            return false;
        std::printf("begin_ms=%lld end_ms=%lld cpu_pid=%lu resident_pid=%lu\n", frame.begin.count(), frame.end.count(),
                    i < count ? worker.pid : 0ul, i ? workers[(i - 1) % 2].pid : 0ul);
    }
    return true;
}
} // namespace
int main(int argc, char** argv) {
    if ((argc == 4 || argc == 5) && std::string_view(argv[1]) == "--fixture")
        return worker(argv[2], argv[3], argc == 5 ? argv[4] : nullptr);
    if (argc == 5 && std::string_view(argv[1]) == "--cycle-fixture")
        return worker(argv[2], argv[3], argv[4], true);
    if (argc == 3 && std::string_view(argv[1]) == "--cycles") {
        const std::string_view period = argv[2];
        if (period != "100" && period != "500")
            return 2;
        return checkCycles(period == "100" ? 100ms : 500ms) ? 0 : 1;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--bursts")
        return checkBursts() ? 0 : 1;
    if (!checkJobs() || !checkDelayedPaths() || !checkLifetimeEdges()) {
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
