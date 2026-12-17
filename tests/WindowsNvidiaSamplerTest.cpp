#include "collect/windows/NvidiaSampler.hpp"
#include "collect/windows/NvidiaTask.hpp"
#include <chrono>
#include <cstdio>
#include <limits>
#include <sddl.h>
#include <string>
#include <thread>

namespace {
using namespace procglass;
using namespace procglass::windows;
using namespace procglass::windows::detail;
using namespace procglass::windows::detail::sampler;
using namespace std::chrono_literals;

constexpr PmAdapter adapter{42, "nvml:GPU-01234567-abcd-0123-abcd-0123456789ab"};

bool safeRegistration() {
    const auto trusted = [](const wchar_t* text) {
        PSECURITY_DESCRIPTOR descriptor{};
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(text, SDDL_REVISION_1, &descriptor, nullptr))
            return false;
        const std::unique_ptr<void, decltype(&LocalFree)> storage(descriptor, LocalFree);
        PSID owner{};
        PACL acl{};
        BOOL present{}, defaulted{};
        return GetSecurityDescriptorOwner(descriptor, &owner, &defaulted) &&
               GetSecurityDescriptorDacl(descriptor, &present, &acl, &defaulted) && present &&
               task::protectedAcl(owner, acl);
    };
    const auto id = task::identity();
    return id.sid.starts_with(L"S-1-") && id.sampler == id.folder + L"\\procglass-nvidia-sampler.exe" &&
           !task::peer(GetCurrentProcess(), id, false) && !task::peer(GetCurrentProcess(), id, true) &&
           task::inspect() == NvidiaTask::unavailable && !task::run() &&
           trusted(L"O:BAG:BAD:P(A;;FA;;;SY)(A;;FA;;;BA)(A;;FRFX;;;BU)") && !trusted(L"O:BUG:BAD:P(A;;FRFX;;;BU)") &&
           !trusted(L"O:BAG:BAD:P(A;;FW;;;BU)") && !trusted(L"O:SYG:BAD:P(A;;WD;;;WD)") &&
           !trusted(L"O:BAG:BAD:P(A;;GA;;;AU)");
}

bool validate() {
    unsigned accepted{};
    const auto publish = [&](std::span<const GpuCounterInterval> batch) {
        ++accepted;
        return batch.size() == 2 && batch.front().begin == 100ms && batch.back().end == 300ms &&
               batch.back().bandwidth == 0.75;
    };
    Packet packet{.count = 2, .luid = 42, .rows = {Interval{100, 200, .5, .75}, Interval{200, 300, .5, .75}}};
    Receiver reader(42, 100ms);
    const auto reject = [&](Packet bad) { return reader.accept(bad, 310ms, publish) == NvidiaIssue::helperStopped; };
    for (unsigned i = 0; i < 11; ++i) {
        auto bad = packet;
        switch (i) {
        case 0:
            ++bad.version;
            break;
        case 1:
            ++bad.luid;
            break;
        case 2:
            ++bad.sequence;
            break;
        case 3:
            bad.count = 5;
            break;
        case 4:
            bad.rows[1].execution = std::numeric_limits<double>::quiet_NaN();
            break;
        case 5:
            bad.rows[1].bandwidth = 1.01;
            break;
        case 6:
            bad.rows[1].begin = 199;
            break;
        case 7:
            bad.rows[1].end = 2999;
            break;
        case 8:
            bad.rows[1].end = 275;
            break;
        case 9:
            ++bad.issue;
            break;
        case 10:
            ++bad.reserved;
            break;
        }
        if (!reject(bad))
            return false;
    }
    if (reader.accept(packet, 801ms, publish) != NvidiaIssue::helperStopped || accepted ||
        reader.accept(packet, 310ms, publish) != NvidiaIssue::none || !reject(packet) || accepted != 1)
        return false;
    auto end = Packet{.luid = 42, .sequence = 1, .issue = static_cast<unsigned>(NvidiaIssue::interrupted)};
    if (reader.accept(end, 310ms, publish) != NvidiaIssue::helperStopped)
        return false;
    Receiver startup(42, 100ms);
    end.sequence = 0;
    end.issue = static_cast<unsigned>(NvidiaIssue::inUse);
    return startup.accept(end, 310ms, publish) == NvidiaIssue::inUse;
}

bool observedClose{};
NvidiaIssue simulate(const CaptureClock& clock, PmAdapter gpu, const std::filesystem::path& cache,
                     const PmPublish& publish) {
    if (gpu.id != adapter.id || gpu.luid != adapter.luid || !cache.empty() || clock.now().boot < 120ms)
        return NvidiaIssue::startupFailed;
    const auto begin = clock.now().boot;
    std::this_thread::sleep_for(105ms);
    const std::array rows{GpuCounterInterval{begin, begin + 100ms, .25, .5}};
    if (!publish(rows))
        return NvidiaIssue::startupFailed;
    for (unsigned i = 0; i < 100; ++i) {
        std::this_thread::sleep_for(10ms);
        if (!publish({})) {
            observedClose = true;
            break;
        }
    }
    return NvidiaIssue::interrupted;
}

NativeHandle child;
LaunchResult spawn(const wchar_t* exe, const wchar_t* parameters) {
    auto command = std::wstring(L"\"") + exe + L"\" " + parameters;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(exe, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup,
                        &process))
        return std::unexpected(NvidiaIssue::elevationFailed);
    CloseHandle(process.hThread);
    child = ownHandle(OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process.dwProcessId));
    return ownHandle(process.hProcess);
}
bool transfer() {
    CaptureClock clock;
    unsigned rows{};
    const auto publish = [&](std::span<const GpuCounterInterval> batch) {
        if (batch.empty())
            return rows == 0;
        if (batch.size() != 1 || batch[0].begin < 120ms || batch[0].end > clock.now().boot ||
            batch[0].execution != .25 || batch[0].bandwidth != .5)
            return false;
        ++rows;
        return true;
    };
    const auto decline = [](const wchar_t*, const wchar_t*) -> LaunchResult {
        return std::unexpected(NvidiaIssue::elevationCancelled);
    };
    if (receive(clock, adapter, publish, decline) != NvidiaIssue::elevationCancelled ||
        receive(
            clock, adapter, [](auto) { return false; }, decline) != NvidiaIssue::elevationFailed ||
        serve("1", "../other", simulate) != 2)
        return false;
    std::this_thread::sleep_for(125ms);
    const auto issue = receive(clock, adapter, publish, spawn);
    DWORD code{};
    if (issue != NvidiaIssue::helperStopped || rows != 1 || !child ||
        WaitForSingleObject(child.get(), 3000) != WAIT_OBJECT_0 || !GetExitCodeProcess(child.get(), &code) ||
        code != 0) {
        std::fprintf(stderr, "sampler issue=%u received=%u\n", static_cast<unsigned>(issue), rows);
        return false;
    }
    return true;
}
} // namespace

int main(int argc, char** argv) {
    if (argc == 4 && std::string_view(argv[1]) == "--nvidia-sampler")
        return serve(argv[2], argv[3], simulate) == 0 && observedClose ? 0 : 1;
    return argc == 1 && safeRegistration() && validate() && transfer() ? 0 : 1;
}
