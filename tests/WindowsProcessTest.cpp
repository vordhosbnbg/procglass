#include "collect/AttributionCapture.hpp"
#include "collect/windows/NativeHandle.hpp"
#include "collect/windows/NativeText.hpp"
#include "collect/windows/ProcessScan.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cstdio>
#include <cstdlib>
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
bool checkProcesses() {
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
    windows::ProcessScan scan;
    if (!scan.sample())
        return false;
    const auto* child = find(scan, process.dwProcessId);
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!child || !GetProcessTimes(fixture.process.get(), &created, &exited, &kernel, &user) ||
        child->key.started != ticks(created) || child->cpuTicks > ticks(kernel) + ticks(user) ||
        !child->residentBytes || *child->residentBytes < 16 * 1024 * 1024 || child->command.empty() ||
        child->executable.find('\\') != std::string::npos || child->parent || child->io || !child->cgroup.empty() ||
        child->laneBoundary != LaneBoundary::root)
        return false;
    const auto key = child->key;
    const auto cpu = child->cpuTicks;
    AttributionCapture capture(10000000, 4, ProcessGrouping::explicitBoundaries);
    AttributionInput input{scan.processes(), scan.coverage().work};
    input.period = 500ms;
    capture.observe(0ms, 0ms, input);
    Sleep(150);
    if (!scan.sample() || !(child = find(scan, key.pid)) || child->key != key || child->cpuTicks <= cpu)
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
        if (!success)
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
    return textBoundaries() && checkProcesses() ? 0 : 1;
}
