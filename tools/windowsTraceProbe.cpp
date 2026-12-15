// Optional ETW qualification only. No payloads, names, process IDs or event logs are retained.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include "collect/windows/CaptureClock.hpp"
#include <windows.h>

#include <evntrace.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <evntcons.h>
#include <objbase.h>
#include <psapi.h>
#include <string_view>
#include <system_error>
#include <thread>

namespace {
using namespace procglass;
using namespace procglass::windows;
using namespace std::chrono_literals;
constexpr ULONG budgetKiB = 4096;
constexpr GUID processId{0x3d6fa8d0, 0xfe05, 0x11d0, {0x9d, 0xda, 0x00, 0xc0, 0x4f, 0xd7, 0xba, 0x7c}};
constexpr GUID threadId{0x3d6fa8d1, 0xfe05, 0x11d0, {0x9d, 0xda, 0x00, 0xc0, 0x4f, 0xd7, 0xba, 0x7c}};
constexpr UCHAR contextSwitch = 36;
struct Anchor {
    ClockReading reading;
    LONGLONG qpc, width;
    double elapsedMs(LONGLONG value, LONGLONG frequency) const {
        return (value - qpc) * 1000. / frequency;
    }
    bool aligned(const Anchor& end, LONGLONG frequency) const {
        return remainedAwake(reading, end.reading) && width <= frequency / 1000 && end.width <= frequency / 1000 &&
               std::abs(elapsedMs(end.qpc, frequency) - (end.reading.boot - reading.boot).count()) <= 2.;
    }
};
Anchor calibrate(const CaptureClock& clock) {
    LARGE_INTEGER before{}, after{};
    QueryPerformanceCounter(&before);
    const auto reading = clock.now();
    QueryPerformanceCounter(&after);
    const auto width = after.QuadPart - before.QuadPart;
    return {reading, before.QuadPart + width / 2, width};
}
struct Volume {
    unsigned long long events{}, bytes{}, starts{}, ends{}, switches{}, threads{};
    LONGLONG first{}, last{};
};
void WINAPI countEvent(EVENT_RECORD* record) {
    auto& volume = *static_cast<Volume*>(record->UserContext);
    const auto& header = record->EventHeader;
    const auto qpc = header.TimeStamp.QuadPart;
    if (!volume.events || qpc < volume.first)
        volume.first = qpc;
    volume.last = std::max(volume.last, qpc);
    ++volume.events;
    volume.bytes += record->UserDataLength;
    const auto opcode = header.EventDescriptor.Opcode;
    if (header.ProviderId == processId) {
        volume.starts += opcode == EVENT_TRACE_TYPE_START;
        volume.ends += opcode == EVENT_TRACE_TYPE_END;
    } else if (header.ProviderId == threadId) {
        volume.switches += opcode == contextSwitch;
        volume.threads += opcode == EVENT_TRACE_TYPE_START || opcode == EVENT_TRACE_TYPE_END;
    }
}

struct Properties {
    EVENT_TRACE_PROPERTIES data{};
    wchar_t logger[1024]{}, file[1024]{};
    explicit Properties(GUID guid) {
        data.Wnode.BufferSize = sizeof(Properties);
        data.Wnode.Guid = guid;
        data.Wnode.Flags = WNODE_FLAG_TRACED_GUID;
        data.LoggerNameOffset = offsetof(Properties, logger);
        data.LogFileNameOffset = offsetof(Properties, file);
    }
};
struct Budget {
    unsigned long long peakKiB{};
    ULONG lost{}, buffers{};
    bool observe(const EVENT_TRACE_PROPERTIES& p) {
        peakKiB = std::max(peakKiB, static_cast<unsigned long long>(p.BufferSize) * p.NumberOfBuffers);
        lost = std::max(lost, p.EventsLost);
        buffers = std::max(buffers, p.RealTimeBuffersLost);
        return peakKiB <= budgetKiB && !lost && !buffers;
    }
};
// Only an acquired controller handle can stop a session. Never attach to a conflicting logger by name.
class Session {
    TRACEHANDLE handle_{};
    GUID guid_;
    bool active_{};
    decltype(&ControlTraceW) control_;

  public:
    explicit Session(GUID guid, decltype(&ControlTraceW) control = ControlTraceW) : guid_(guid), control_(control) {}
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    ~Session() {
        if (active_) {
            Budget unused;
            const auto code = inspect(unused, true);
            if (code)
                std::fprintf(stderr, "ETW cleanup failed (%lu)\n", code);
        }
    }
    ULONG start(const wchar_t* name, decltype(&StartTraceW) begin = StartTraceW) {
        Properties config(guid_);
        auto& p = config.data;
        p.LogFileNameOffset = 0;
        p.Wnode.ClientContext = 1; // QPC
        p.BufferSize = 64;
        p.MinimumBuffers = 32;
        p.MaximumBuffers = budgetKiB / p.BufferSize;
        p.FlushTimer = 1;
        p.LogFileMode = EVENT_TRACE_REAL_TIME_MODE | EVENT_TRACE_SYSTEM_LOGGER_MODE;
        p.EnableFlags = EVENT_TRACE_FLAG_PROCESS | EVENT_TRACE_FLAG_THREAD | EVENT_TRACE_FLAG_CSWITCH;
        auto code = begin(&handle_, name, &p);
        active_ = code == ERROR_SUCCESS;
        return code;
    }
    ULONG inspect(Budget& budget, bool stop = false) {
        Properties current(guid_);
        const auto code =
            control_(handle_, nullptr, &current.data, stop ? EVENT_TRACE_CONTROL_STOP : EVENT_TRACE_CONTROL_QUERY);
        if (stop && (!code || code == ERROR_MORE_DATA || code == ERROR_WMI_INSTANCE_NOT_FOUND))
            active_ = false;
        if (!code && !budget.observe(current.data))
            return ERROR_BUFFER_OVERFLOW;
        return code;
    }
};
std::atomic<bool> interrupted{};
BOOL WINAPI onInterrupt(DWORD type) {
    if (type != CTRL_C_EVENT && type != CTRL_BREAK_EVENT)
        return FALSE;
    interrupted = true;
    return TRUE;
}
int failure(const char* operation, ULONG code) {
    std::fprintf(stderr, "%s failed (%lu)%s\n", operation, code, code == ERROR_ACCESS_DENIED ? " access denied" : "");
    return 1;
}
int measure() {
    GUID guid{};
    wchar_t name[64] = L"ProcGlass-";
    LARGE_INTEGER hz{};
    if (FAILED(CoCreateGuid(&guid)) || !StringFromGUID2(guid, name + 10, 54) || !QueryPerformanceFrequency(&hz) ||
        !SetConsoleCtrlHandler(onInterrupt, TRUE))
        return 1;
    CaptureClock clock;
    const auto origin = calibrate(clock);
    std::printf("session=%ls duration_ms=10000 stop=Ctrl+C\n", name);
    std::fflush(stdout);
    Session session(guid);
    if (auto code = session.start(name))
        return failure("StartTrace", code);
    Budget budget;
    if (auto code = session.inspect(budget)) {
        std::fprintf(stderr, "initial kernel_KiB=%llu lost_events=%lu lost_buffers=%lu\n", budget.peakKiB, budget.lost,
                     budget.buffers);
        return failure("ETW initial budget", code);
    }
    Volume volume;
    EVENT_TRACE_LOGFILEW log{};
    log.LoggerName = name;
    log.ProcessTraceMode =
        PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD | PROCESS_TRACE_MODE_RAW_TIMESTAMP;
    log.Context = &volume;
    log.EventRecordCallback = countEvent;
    auto stream = OpenTraceW(&log);
    if (stream == INVALID_PROCESSTRACE_HANDLE)
        return failure("OpenTrace", GetLastError());
    std::atomic<ULONG> readerStatus{ERROR_IO_PENDING};
    std::thread consumer;
    try {
        consumer = std::thread([&] {
            auto input = stream;
            readerStatus = ProcessTrace(&input, 1, nullptr, nullptr);
        });
    } catch (const std::system_error&) {
        CloseTrace(stream);
        return failure("ETW consumer", ERROR_NOT_ENOUGH_MEMORY);
    }
    ULONG poll{};
    bool aligned = true;
    while (!interrupted && readerStatus == ERROR_IO_PENDING) {
        Sleep(100);
        const auto now = calibrate(clock);
        aligned = origin.aligned(now, hz.QuadPart);
        if (!aligned || now.reading.boot - origin.reading.boot >= 10s)
            break;
        poll = session.inspect(budget);
        if (poll)
            break;
    }
    const auto end = calibrate(clock);
    const auto stop = session.inspect(budget, true);
    // A successful stop flushes the session. On a controller error, unblock ProcessTrace before joining.
    if (stop)
        CloseTrace(stream);
    consumer.join();
    if (!stop)
        CloseTrace(stream);
    aligned = aligned && origin.aligned(end, hz.QuadPart);
    FILETIME created{}, exited{}, kernel{}, user{};
    PROCESS_MEMORY_COUNTERS memory{};
    if (GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user) &&
        GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory))) {
        const auto cpuMs = [](FILETIME t) {
            return ((static_cast<ULONGLONG>(t.dwHighDateTime) << 32) | t.dwLowDateTime) / 10000.;
        };
        std::printf("probe_kernel_ms=%.2f probe_user_ms=%.2f peak_working_KiB=%zu\n", cpuMs(kernel), cpuMs(user),
                    memory.PeakWorkingSetSize / 1024);
    }
    std::printf(
        "elapsed_ms=%lld interrupted=%d aligned=%d kernel_peak_KiB=%llu lost_events=%lu lost_buffers=%lu "
        "events=%llu payload_bytes=%llu process_starts=%llu process_exits=%llu thread_events=%llu switches=%llu\n",
        static_cast<long long>((end.reading.boot - origin.reading.boot).count()), int(interrupted.load()), int(aligned),
        budget.peakKiB, budget.lost, budget.buffers, volume.events, volume.bytes, volume.starts, volume.ends,
        volume.threads, volume.switches);
    if (aligned && volume.events)
        std::printf("first_ms=%.3f last_ms=%.3f\n", origin.elapsedMs(volume.first, hz.QuadPart),
                    origin.elapsedMs(volume.last, hz.QuadPart));
    if (stop)
        return failure("ETW stop or budget", stop);
    if (poll)
        return failure("ETW query or budget", poll);
    if (readerStatus)
        return failure("ProcessTrace", readerStatus);
    return aligned && volume.switches && !interrupted && end.reading.boot - origin.reading.boot >= 10s ? 0 : 1;
}

unsigned stops{};
ULONG WINAPI fakeControl(TRACEHANDLE handle, LPCWSTR name, EVENT_TRACE_PROPERTIES* p, ULONG action) {
    if (handle != 7 || name)
        return ERROR_INVALID_PARAMETER;
    stops += action == EVENT_TRACE_CONTROL_STOP;
    p->BufferSize = 64;
    p->NumberOfBuffers = 64;
    return ERROR_SUCCESS;
}
ULONG WINAPI fakeStart(TRACEHANDLE* handle, LPCWSTR name, EVENT_TRACE_PROPERTIES* p) {
    if (std::wstring_view(name) == L"denied")
        return ERROR_ACCESS_DENIED;
    if (p->Wnode.ClientContext != 1 || p->LogFileNameOffset || p->MaximumBuffers * p->BufferSize > budgetKiB ||
        p->EnableFlags != (EVENT_TRACE_FLAG_PROCESS | EVENT_TRACE_FLAG_THREAD | EVENT_TRACE_FLAG_CSWITCH))
        return ERROR_INVALID_PARAMETER;
    *handle = 7;
    return ERROR_SUCCESS;
}
bool selfTest() {
    Budget budget;
    {
        Session denied({}, fakeControl);
        if (denied.start(L"denied", fakeStart) != ERROR_ACCESS_DENIED)
            return false;
    }
    if (stops)
        return false;
    {
        Session early({}, fakeControl);
        if (early.start(L"trial", fakeStart))
            return false;
    }
    if (stops != 1)
        return false;
    {
        Session normal({}, fakeControl);
        if (normal.start(L"trial", fakeStart) || normal.inspect(budget) || normal.inspect(budget, true))
            return false;
    }
    if (stops != 2 || budget.peakKiB != 4096)
        return false;
    EVENT_TRACE_PROPERTIES p{};
    p.BufferSize = 64;
    p.NumberOfBuffers = 65;
    if (budget.observe(p))
        return false;
    p.NumberOfBuffers = 32;
    p.RealTimeBuffersLost = 1;
    Budget loss;
    if (loss.observe(p) || loss.buffers != 1 || loss.lost)
        return false;
    p.RealTimeBuffersLost = 0;
    p.EventsLost = 5;
    if (loss.observe(p) || loss.lost != 5 || loss.buffers != 1)
        return false;
    const Anchor begin{{10ms, 10ms}, 100, 0};
    if (!begin.aligned({{510ms, 510ms}, 600, 0}, 1000) || begin.aligned({{510ms, 410ms}, 600, 0}, 1000) ||
        begin.aligned({{510ms, 510ms}, 620, 0}, 1000) || begin.aligned({{510ms, 510ms}, 600, 3}, 1000))
        return false;
    Volume volume;
    EVENT_RECORD record{};
    record.UserContext = &volume;
    record.EventHeader.ProviderId = processId;
    record.EventHeader.TimeStamp.QuadPart = 400;
    record.EventHeader.EventDescriptor.Opcode = EVENT_TRACE_TYPE_START;
    countEvent(&record);
    record.EventHeader.EventDescriptor.Opcode = EVENT_TRACE_TYPE_DC_START;
    countEvent(&record);
    record.EventHeader.ProviderId = threadId;
    record.EventHeader.TimeStamp.QuadPart = 200;
    record.EventHeader.EventDescriptor.Opcode = contextSwitch;
    countEvent(&record);
    return volume.starts == 1 && !volume.ends && volume.switches == 1 && volume.events == 3 && volume.first == 200 &&
           volume.last == 400;
}
} // namespace
int main(int argc, char** argv) {
    const std::string_view mode = argc == 2 ? argv[1] : "";
    if (mode == "--self-test")
        return selfTest() ? 0 : 1;
    if (mode == "--arm")
        return measure();
    std::fputs("Use --self-test for synthetic events or --arm for 10 seconds of system process and scheduler events.\n",
               stderr);
    return 2;
}
