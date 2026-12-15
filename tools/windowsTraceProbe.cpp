// Optional ETW qualification only. Never persist payloads, names, IDs or event logs.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include "collect/windows/CaptureClock.hpp"
#include "windowsTraceDisk.hpp"
#include "windowsTraceReconstruction.hpp"
#include <windows.h>

#include <evntrace.h>

#include <algorithm>
#include <atomic>
#include <climits>
#include <cmath>
#include <cstdio>
#include <evntcons.h>
#include <filesystem>
#include <memory>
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
enum class Profile : ULONG {
    control = 0,
    process = EVENT_TRACE_FLAG_PROCESS,
    lifetimes = EVENT_TRACE_FLAG_PROCESS | EVENT_TRACE_FLAG_THREAD,
    disk = EVENT_TRACE_FLAG_PROCESS | EVENT_TRACE_FLAG_THREAD | EVENT_TRACE_FLAG_DISK_IO |
        EVENT_TRACE_FLAG_DISK_IO_INIT,
    scheduler = EVENT_TRACE_FLAG_PROCESS | EVENT_TRACE_FLAG_THREAD | EVENT_TRACE_FLAG_CSWITCH
};

struct Volume {
    probe::ThreadTrial* churn{};
    probe::Reconstruction* reconstruction{};
    probe::DiskTrial* disk{};
    LONGLONG from{}, until{LLONG_MAX};
    unsigned long long outside{}, outsideSwitches{};
    probe::WorkerEvents worker;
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
    const bool process = header.ProviderId == processId;
    const bool thread = header.ProviderId == threadId;
    // During shutdown, only lifetime evidence may extend beyond the I/O window.
    if (volume.disk && (process || thread) && qpc >= volume.from &&
        (qpc < volume.until || (volume.disk->rundown() && qpc - volume.until < volume.disk->frequency)))
        volume.disk->lifetime(*record, process);
    if (qpc < volume.from || qpc >= volume.until) {
        ++volume.outside;
        volume.outsideSwitches += thread && opcode == contextSwitch;
        return;
    }
    if (volume.disk && header.ProviderId == diskProvider)
        volume.disk->observe(*record);
    if (!volume.disk && (process || thread) && (opcode == EVENT_TRACE_TYPE_START || opcode == EVENT_TRACE_TYPE_END)) {
        if (auto* reconstruction = volume.reconstruction) {
            const auto owner = probe::decodeLifetime(*record, process, reconstruction->skipped);
            if (owner.pid && (process || owner.tid))
                reconstruction->record({qpc, owner.pid, owner.tid, opcode == EVENT_TRACE_TYPE_START});
            else if (owner.pid)
                ++reconstruction->skipped;
        } else if (volume.worker.expected.pid) {
            const auto owner = probe::decodeLifetime(*record, process, volume.worker.skipped);
            volume.worker.observe(owner, process, opcode, qpc);
            if (thread && volume.churn)
                volume.churn->observe(owner, qpc, opcode == EVENT_TRACE_TYPE_START);
        }
    }
    if (process) {
        volume.starts += opcode == EVENT_TRACE_TYPE_START;
        volume.ends += opcode == EVENT_TRACE_TYPE_END;
    } else if (thread) {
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
    ULONG start(const wchar_t* name, Profile profile, decltype(&StartTraceW) begin = StartTraceW) {
        if (profile == Profile::control)
            return ERROR_INVALID_PARAMETER;
        Properties config(guid_);
        auto& p = config.data;
        p.LogFileNameOffset = 0;
        p.Wnode.ClientContext = 1; // QPC
        p.BufferSize = 64;
        p.MinimumBuffers = 32;
        p.MaximumBuffers = budgetKiB / p.BufferSize;
        p.FlushTimer = 1;
        p.LogFileMode = EVENT_TRACE_REAL_TIME_MODE | EVENT_TRACE_SYSTEM_LOGGER_MODE;
        p.EnableFlags = static_cast<ULONG>(profile);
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
int failure(const char* operation, ULONG code, std::FILE* out = stderr) {
    std::fprintf(out, "%s failed (%lu)%s\n", operation, code, code == ERROR_ACCESS_DENIED ? " access denied" : "");
    return 1;
}
int measure(bool verifyWorker, std::FILE* output = stdout, Profile profile = Profile::scheduler,
            probe::ThreadTrial* churn = nullptr, probe::Reconstruction* reconstruction = nullptr,
            probe::DiskTrial* disk = nullptr) {
    const bool tracing = profile != Profile::control;
    const bool threads = profile == Profile::lifetimes || profile == Profile::scheduler || profile == Profile::disk;
    const auto errorResult = [&](const char* what, ULONG code) {
        return failure(what, code, output == stdout ? stderr : output);
    };
    FILETIME created{}, exited{}, kernelBefore{}, userBefore{};
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernelBefore, &userBefore))
        return errorResult("GetProcessTimes", GetLastError());
    GUID guid{};
    wchar_t name[64] = L"ProcGlass-";
    LARGE_INTEGER hz{};
    if (FAILED(CoCreateGuid(&guid)) || !StringFromGUID2(guid, name + 10, 54) || !QueryPerformanceFrequency(&hz))
        return 1;
    CaptureClock clock;
    Session session(guid);
    Budget budget;
    Volume volume;
    volume.churn = churn;
    volume.reconstruction = reconstruction;
    volume.disk = disk;
    auto workload = reconstruction ? std::make_unique<probe::ReferenceWorkload>() : nullptr;
    EVENT_TRACE_LOGFILEW log{};
    log.LoggerName = name;
    log.ProcessTraceMode =
        PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD | PROCESS_TRACE_MODE_RAW_TIMESTAMP;
    log.Context = &volume;
    log.EventRecordCallback = countEvent;
    TRACEHANDLE stream = INVALID_PROCESSTRACE_HANDLE;
    if (tracing)
        std::fprintf(output, "session=%ls duration_ms=10000 stop=Ctrl+C\n", name);
    std::fflush(output);
    const auto origin = calibrate(clock);
    volume.from = origin.qpc;
    volume.until = origin.qpc + 10 * hz.QuadPart;
    if (disk)
        disk->begin(volume.from, hz.QuadPart);
    if (reconstruction)
        reconstruction->begin(volume.from, volume.until, hz.QuadPart);
    if (tracing) {
        if (auto code = session.start(name, profile))
            return errorResult("StartTrace", code);
        if (auto code = session.inspect(budget)) {
            std::fprintf(output, "initial kernel_KiB=%llu lost_events=%lu lost_buffers=%lu\n", budget.peakKiB,
                         budget.lost, budget.buffers);
            return errorResult("ETW initial budget", code);
        }
        stream = OpenTraceW(&log);
        if (stream == INVALID_PROCESSTRACE_HANDLE)
            return errorResult("OpenTrace", GetLastError());
    }
    // Subscribe before creating the child. Queue its start in ETW while obtaining the
    // original handles, then give the consumer an immutable pair of expected IDs.
    probe::Worker worker;
    if (verifyWorker) {
        if (const auto error = worker.start()) {
            if (tracing)
                CloseTrace(stream);
            return errorResult("CreateProcess", error);
        }
        volume.worker.expected = worker.identity;
    }
    std::atomic<ULONG> readerStatus{ERROR_IO_PENDING};
    std::thread consumer;
    if (tracing) {
        try {
            consumer = std::thread([&] {
                auto input = stream;
                readerStatus = ProcessTrace(&input, 1, nullptr, nullptr);
            });
        } catch (const std::system_error&) {
            CloseTrace(stream);
            return errorResult("ETW consumer", ERROR_NOT_ENOUGH_MEMORY);
        }
    }
    ULONG poll{};
    bool workOk = true;
    bool aligned = true;
    while (!interrupted && readerStatus == ERROR_IO_PENDING) {
        Sleep(100);
        if (verifyWorker)
            worker.poll();
        const auto now = calibrate(clock);
        aligned = origin.aligned(now, hz.QuadPart);
        if (!aligned || (now.reading.boot - origin.reading.boot >= 10s && now.qpc >= volume.until))
            break;
        if ((disk && !disk->tick(now.qpc)) || (workload && !workload->tick())) {
            workOk = false;
            break;
        }
        if (churn) {
            for (unsigned i = 0; i < 16 && churn->launched < probe::ThreadTrial::target && !interrupted; ++i) {
                if (!churn->launch()) {
                    workOk = false;
                    break;
                }
            }
            if (!workOk)
                break;
        }
        if (tracing)
            poll = session.inspect(budget);
        if (poll)
            break;
    }
    const auto end = calibrate(clock);
    const auto stop = tracing ? session.inspect(budget, true) : ERROR_SUCCESS;
    // A successful stop flushes the session. On a controller error, unblock ProcessTrace before joining.
    if (stop)
        CloseTrace(stream);
    if (consumer.joinable())
        consumer.join();
    if (tracing && !stop)
        CloseTrace(stream);
    aligned = aligned && origin.aligned(end, hz.QuadPart);
    FILETIME kernel{}, user{};
    PROCESS_MEMORY_COUNTERS memory{};
    if (GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user) &&
        GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory))) {
        const auto cpuMs = [](FILETIME t) {
            return ((static_cast<ULONGLONG>(t.dwHighDateTime) << 32) | t.dwLowDateTime) / 10000.;
        };
        std::fprintf(output, "probe_kernel_ms=%.2f probe_user_ms=%.2f peak_working_KiB=%zu\n",
                     cpuMs(kernel) - cpuMs(kernelBefore), cpuMs(user) - cpuMs(userBefore),
                     memory.PeakWorkingSetSize / 1024);
    } else
        return errorResult("Probe resource counters", GetLastError());
    std::fprintf(output, "outside_window=%llu outside_switches=%llu\n", volume.outside, volume.outsideSwitches);
    std::fprintf(
        output,
        "elapsed_ms=%lld interrupted=%d aligned=%d kernel_peak_KiB=%llu lost_events=%lu lost_buffers=%lu "
        "events=%llu payload_bytes=%llu process_starts=%llu process_exits=%llu thread_events=%llu switches=%llu\n",
        static_cast<long long>((end.reading.boot - origin.reading.boot).count()), int(interrupted.load()), int(aligned),
        budget.peakKiB, budget.lost, budget.buffers, volume.events, volume.bytes, volume.starts, volume.ends,
        volume.threads, volume.switches);
    if (aligned && volume.events)
        std::fprintf(output, "first_ms=%.3f last_ms=%.3f\n", origin.elapsedMs(volume.first, hz.QuadPart),
                     origin.elapsedMs(volume.last, hz.QuadPart));
    if (stop)
        return errorResult("ETW stop or budget", stop);
    if (poll)
        return errorResult("ETW query or budget", poll);
    if (tracing) {
        if (readerStatus)
            return errorResult("ProcessTrace", readerStatus);
        Properties check(guid);
        const auto status = ControlTraceW(0, name, &check.data, EVENT_TRACE_CONTROL_QUERY);
        if (status != ERROR_WMI_INSTANCE_NOT_FOUND)
            return errorResult("Session still present or query failed", status);
        std::fprintf(output, "session_gone=1\n");
    }
    const bool complete = aligned && !interrupted && end.reading.boot - origin.reading.boot >= 10s &&
                          end.qpc >= volume.until && (profile == Profile::scheduler) == (volume.switches > 0) &&
                          (threads || !volume.threads);
    if (disk) {
        std::fprintf(output, "disk_workload_ok=%d\n", int(workOk));
        return complete && workOk && disk->verify() ? 0 : 1;
    }
    if (reconstruction) {
        std::fprintf(output, "qpc_hz=%lld workload_ok=%d\n", hz.QuadPart, int(workOk));
        return complete && workOk && reconstruction->verify(*workload, output) ? 0 : 1;
    }
    if (churn) {
        const auto result = churn->check();
        std::fprintf(output, "launched=%u matched_threads=%u repeated_tids=%u local_overflow=%d\n", churn->launched,
                     result.matched, result.reused, int(churn->overflow));
        if (!workOk || churn->overflow || churn->launched != probe::ThreadTrial::target ||
            (threads && result.matched != churn->launched))
            return 1;
    }
    if (verifyWorker) {
        const auto& events = volume.worker;
        const bool matched =
            complete && worker.valid() &&
            (!tracing || (threads ? events.matches(worker.before, worker.created, worker.after)
                                  : events.matchesProcess(worker.before, worker.created, worker.after)));
        if (tracing)
            std::fprintf(output, "worker_match=%d skipped_lifetime_events=%u ambiguous=%d\n", int(matched),
                         events.skipped, int(events.ambiguous));
        if (!matched)
            return 1;
    }
    return complete ? 0 : 1;
}

// A single explicit arm for two sets of ten independent ten-second trials.
// Keep the workload outside this process so that only the probe needs trace permissions.
template <class Trial> bool runSeries(Trial trial) {
    for (unsigned phase = 0; phase < 2; ++phase) {
        for (unsigned iteration = 0; iteration < 10; ++iteration) {
            if (interrupted || !trial(phase, iteration))
                return false;
        }
    }
    return true;
}
// Rotate each profile through each position to avoid always running the control first.
constexpr std::array profiles{Profile::control, Profile::process, Profile::lifetimes, Profile::scheduler};
template <class Trial> bool compareProfiles(Trial trial) {
    for (unsigned phase = 0; phase < profiles.size(); ++phase) {
        for (unsigned iteration = 0; iteration < profiles.size(); ++iteration) {
            const unsigned index = (phase + iteration) % static_cast<unsigned>(profiles.size());
            if (interrupted || !trial(phase, iteration, index))
                return false;
        }
    }
    return true;
}
enum class Series { baseline, comparison, reconstruction, disk, diskEdges, writeback };
int series(Series mode, char a = 0, char b = 0) {
    const bool compare = mode == Series::comparison;
    std::array<wchar_t, 32768> module{};
    const auto length = GetModuleFileNameW(nullptr, module.data(), static_cast<DWORD>(module.size()));
    if (!length || length >= module.size())
        return 1;
    auto file = std::filesystem::path(module.data()).parent_path() /
                (L"etw-qualification-" + std::to_wstring(GetCurrentProcessId()) + L".txt");
    // Never truncate an existing path, and never accept a destination supplied on the command line.
    std::FILE* output{};
    if (_wfopen_s(&output, file.c_str(), L"wx") || !output)
        return failure("Create qualification report", ERROR_OPEN_FAILED);
    const std::unique_ptr<std::FILE, decltype(&std::fclose)> owner(output, &std::fclose);
    std::printf("Aggregate report: %ls\n", file.c_str());
    if (mode == Series::disk || mode == Series::diskEdges || mode == Series::writeback) {
        const auto scenario = mode == Series::disk        ? probe::DiskScenario::standard
                              : mode == Series::diskEdges ? probe::DiskScenario::boundaries
                                                          : probe::DiskScenario::writeback;
        const unsigned trials = mode == Series::diskEdges ? 4 : 6;
        bool directExact = true;
        for (unsigned trial = 1; trial <= trials && !interrupted; ++trial) {
            probe::DiskTrial recording;
            if (!recording.prepare(a, b, trial, output, scenario))
                return failure("Two distinct fixed NTFS disk bindings", GetLastError(), output);
            std::fprintf(output, "trial=%u cached=%d\n", trial, int(recording.cached));
            if (std::fflush(output) || std::ferror(output))
                return 1;
            const auto status = measure(false, output, Profile::disk, nullptr, nullptr, &recording);
            std::fprintf(output, "trial_exit=%d\n", status);
            if (std::fflush(output) || std::ferror(output) || status)
                return 1;
            if (!recording.cached || mode == Series::writeback)
                directExact = directExact && recording.exact;
        }
        // Preserve negative attribution results even for a complete recording.
        return interrupted ? 1 : (directExact ? 0 : 3);
    }
    if (mode == Series::reconstruction) {
        probe::Reconstruction recording;
        for (unsigned trial = 1; trial <= 8 && !interrupted; ++trial) {
            std::fprintf(output, "trial=%u profile=2\n", trial);
            if (std::fflush(output) || std::ferror(output))
                return 1;
            const auto result = measure(false, output, Profile::lifetimes, nullptr, &recording);
            std::fprintf(output, "trial_exit=%d\n", result);
            if (std::fflush(output) || std::ferror(output) || result)
                return 1;
        }
        return interrupted ? 1 : 0;
    }
    const auto trial = [&](unsigned phase, unsigned iteration, unsigned index) {
        const bool worker = compare || iteration != 0;
        std::fprintf(output, "phase=%u trial=%u worker=%d profile=%u\n", phase + 1, iteration + 1, int(worker), index);
        if (std::fflush(output) || std::ferror(output))
            return false;
        auto churn = compare ? std::make_unique<probe::ThreadTrial>() : nullptr;
        const int result = measure(worker, output, profiles[index], churn.get());
        std::fprintf(output, "trial_exit=%d\n", result);
        return !std::fflush(output) && !std::ferror(output) && !result;
    };
    const bool success =
        compare ? compareProfiles(trial)
                : runSeries([&](unsigned phase, unsigned iteration) { return trial(phase, iteration, 3); });
    return success ? 0 : 1;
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
    const auto flags = std::wstring_view(name) == L"disk" ? (EVENT_TRACE_FLAG_PROCESS | EVENT_TRACE_FLAG_THREAD |
                                                             EVENT_TRACE_FLAG_DISK_IO | EVENT_TRACE_FLAG_DISK_IO_INIT)
                       : std::wstring_view(name) == L"process" ? EVENT_TRACE_FLAG_PROCESS
                       : std::wstring_view(name) == L"lifetimes"
                           ? (EVENT_TRACE_FLAG_PROCESS | EVENT_TRACE_FLAG_THREAD)
                           : (EVENT_TRACE_FLAG_PROCESS | EVENT_TRACE_FLAG_THREAD | EVENT_TRACE_FLAG_CSWITCH);
    if (p->Wnode.ClientContext != 1 || p->LogFileNameOffset || p->MaximumBuffers * p->BufferSize > budgetKiB ||
        p->EnableFlags != static_cast<ULONG>(flags))
        return ERROR_INVALID_PARAMETER;
    *handle = 7;
    return ERROR_SUCCESS;
}
bool workerTest() {
    probe::Worker worker;
    if (worker.start())
        return false;
    worker.poll(5000);
    if (!worker.valid())
        return false;

    for (const auto width : {EVENT_HEADER_FLAG_32_BIT_HEADER, EVENT_HEADER_FLAG_64_BIT_HEADER}) {
        Volume volume;
        volume.worker.expected = worker.identity;
        EVENT_RECORD record{};
        record.UserContext = &volume;
        auto& h = record.EventHeader;
        // The header can refer to the parent instead of the new worker.
        h.ProcessId = GetCurrentProcessId();
        h.ThreadId = GetCurrentThreadId();
        h.Flags = static_cast<USHORT>(EVENT_HEADER_FLAG_CLASSIC_HEADER | width);
        h.EventDescriptor.Version = 4;
        std::array<DWORD, 3> payload{};
        record.UserData = payload.data();
        record.UserDataLength = sizeof(payload);
        const auto send = [&](bool process, UCHAR op, LONGLONG qpc) {
            h.ProviderId = process ? processId : threadId;
            h.TimeStamp.QuadPart = qpc;
            h.EventDescriptor.Opcode = op;
            countEvent(&record);
        };
        auto& events = volume.worker;
        payload[width == EVENT_HEADER_FLAG_32_BIT_HEADER ? 1 : 2] = worker.identity.pid;
        send(true, EVENT_TRACE_TYPE_DC_START, 80);
        record.UserDataLength = 7;
        send(true, EVENT_TRACE_TYPE_START, 90);
        record.UserDataLength = sizeof(payload);
        h.EventDescriptor.Version = 7;
        send(true, EVENT_TRACE_TYPE_START, 95);
        if (events.skipped != 2 || events.process.start)
            return false;
        events = {};
        events.expected = worker.identity;
        h.EventDescriptor.Version = 4;
        send(true, EVENT_TRACE_TYPE_START, 100);
        send(true, EVENT_TRACE_TYPE_END, 200);
        if (events.matches(90, 110, 210) || !events.matchesProcess(90, 110, 210))
            return false;
        payload = {worker.identity.pid + 1, worker.identity.tid, 0};
        send(false, EVENT_TRACE_TYPE_START, 115); // same TID in a different process
        payload[0] = worker.identity.pid;
        h.EventDescriptor.Version = 2;
        send(false, EVENT_TRACE_TYPE_START, 120);
        send(false, EVENT_TRACE_TYPE_END, 190);
        if (!events.matches(90, 110, 210) || events.matches(101, 110, 210) || events.matches(90, 99, 210) ||
            events.matches(90, 110, 199))
            return false;
        auto invalid = events;
        invalid.skipped = 1;
        if (invalid.matches(90, 110, 210))
            return false;
        invalid = events;
        invalid.thread.end = 201;
        if (invalid.matches(90, 110, 210))
            return false;
        send(false, EVENT_TRACE_TYPE_START, 195); // reused TID, ambiguous
        if (events.matches(90, 110, 210))
            return false;
    }
    return true;
}

bool churnTest() {
    probe::ThreadTrial trial;
    if (!trial.launch() || trial.launched != 1)
        return false;
    trial.references[0] = {35, 100, 150};
    trial.references[1] = {35, 201, 300};
    trial.launched = 2;
    trial.observe({trial.pid + 1, 35}, 105, true);
    trial.observe({trial.pid, 35}, 130, false);
    trial.observe({trial.pid, 35}, 110, true);
    trial.observe({trial.pid, 35}, 170, false);
    trial.observe({trial.pid, 35}, 220, true);
    if (trial.check().matched != 1)
        return false;
    trial.observe({trial.pid, 35}, 230, false);
    const auto result = trial.check();
    if (result.matched != 2 || result.reused != 1)
        return false;
    trial.references[1].before = 140;
    if (trial.check().matched)
        return false;
    trial.references[1].before = 201;
    trial.observe({trial.pid, 35}, 222, true);
    if (trial.check().matched != 1)
        return false;
    trial.recorded = static_cast<unsigned>(trial.boundaries.size());
    trial.observe({trial.pid, 35}, 300, false);
    if (!trial.overflow || trial.check().matched)
        return false;
    unsigned order[4][4]{};
    if (!compareProfiles(
            [&](unsigned, unsigned position, unsigned profile) { return ++order[position][profile] == 1; }))
        return false;
    for (const auto& position : order)
        for (auto count : position)
            if (count != 1)
                return false;
    unsigned count{};
    return !compareProfiles([&](unsigned, unsigned, unsigned) { return ++count != 7; }) && count == 7;
}

bool reconstructionTest() {
    probe::Reconstruction replay;
    Volume volume;
    volume.reconstruction = &replay;
    volume.from = 100;
    volume.until = 1100;
    replay.begin(volume.from, volume.until, 100);
    EVENT_RECORD record{};
    record.UserContext = &volume;
    auto& header = record.EventHeader;
    header.Flags = EVENT_HEADER_FLAG_CLASSIC_HEADER | EVENT_HEADER_FLAG_64_BIT_HEADER;
    header.EventDescriptor.Version = 3;
    header.ProcessId = 99;
    header.ThreadId = 100;
    std::array<DWORD, 3> payload{};
    record.UserData = payload.data();
    record.UserDataLength = sizeof(payload);
    const auto send = [&](bool process, UCHAR opcode, LONGLONG qpc) {
        header.ProviderId = process ? processId : threadId;
        header.EventDescriptor.Opcode = opcode;
        header.TimeStamp.QuadPart = qpc;
        countEvent(&record);
    };
    const std::array<probe::ProcessReference, 3> refs{
        {{{5, 6}, 110, 125, 150}, {{7, 6}, 280, 295, 320}, {{5, 8}, 420, 435, 460}}};
    for (const auto& ref : refs) {
        payload = {ref.identity.pid, ref.identity.tid, ref.identity.pid};
        send(true, EVENT_TRACE_TYPE_DC_START, ref.before);
        send(true, EVENT_TRACE_TYPE_END, ref.after - 2);
        send(false, EVENT_TRACE_TYPE_START, ref.created - 1);
        send(true, EVENT_TRACE_TYPE_START, ref.created - 2);
        send(false, EVENT_TRACE_TYPE_END, ref.after - 3);
    }
    if (!replay.finish() || replay.clean.lifetimes().size() != 6)
        return false;
    const auto result = replay.checkProcesses(refs);
    if (result.matched != 3 || result.beforeLoss != 1 || result.rejected != 1 || result.recovered != 1 ||
        result.reusedPids != 1 || result.reusedTids != 1)
        return false;
    auto wrong = refs;
    wrong[0].identity.tid = 8;
    wrong[1].created = wrong[1].before;
    wrong[2].after = wrong[2].created;
    if (replay.checkProcesses(wrong).matched)
        return false;
    replay.begin(volume.from, volume.until, 100);
    record.UserDataLength = 1;
    send(false, EVENT_TRACE_TYPE_START, 130);
    return !replay.finish() && replay.clean.failure() == TraceFailure::schema;
}

bool boundaryTest() {
    probe::DiskTrial disk;
    disk.scenario = probe::DiskScenario::boundaries;
    disk.begin(100, 100);
    Volume volume;
    volume.disk = &disk;
    volume.from = 100;
    volume.until = 1100;
    EVENT_RECORD record{};
    record.UserContext = &volume;
    auto& header = record.EventHeader;
    header.Flags = EVENT_HEADER_FLAG_CLASSIC_HEADER | EVENT_HEADER_FLAG_64_BIT_HEADER;
    header.EventDescriptor.Version = 3;
    std::array<DWORD, 3> payload{3, 5, 3};
    record.UserData = payload.data();
    record.UserDataLength = sizeof(payload);
    const auto send = [&](GUID provider, UCHAR opcode, LONGLONG stamp) {
        header.ProviderId = provider;
        header.EventDescriptor.Opcode = opcode;
        header.TimeStamp.QuadPart = stamp;
        countEvent(&record);
    };
    send(processId, EVENT_TRACE_TYPE_DC_START, 104);
    send(threadId, EVENT_TRACE_TYPE_DC_START, 102);
    send(processId, EVENT_TRACE_TYPE_DC_END, 1110);
    send(threadId, EVENT_TRACE_TYPE_DC_END, 1112);
    send(diskProvider, 10, 1101);
    send(threadId, EVENT_TRACE_TYPE_DC_END, 1200);
    if (disk.recording.finish() != TraceFailure::none || disk.completions || disk.unsupported ||
        disk.threadSnapshots[1] != 1 || volume.outside != 4)
        return false;
    const auto& lifetimes = disk.recording.lifetimes();
    return !lifetimes.ownerAt(5, 103) && lifetimes.ownerAt(5, 600) == TraceLifetime{104, 1110, 3, 0, true, true};
}

bool writebackTest() {
    probe::DiskReference ref{};
    ref.writeBegin = 100;
    ref.writeEnd = 120;
    ref.flushBegin = 200;
    ref.flushEnd = 230;
    ref.layout.count = 1;
    ref.layout.ranges[0] = {1024, 3072};
    const TraceLifetime holder{50, 240, 1, 0};
    probe::WritebackCheck evidence{{90, 130, 2, 0}, 12};
    probe::DirectionCheck check;
    DiskTransfer io{110, 115, 90, 1024, 0, 512, 12, 2, true, DiskJoin::attributed};
    if (!check.add(io, ref, holder, 8, &evidence))
        return false;
    io = {150, 160, 40, 1536, 0, 512, 4, 3, true, DiskJoin::attributed, true, true};
    if (!check.add(io, ref, holder, 8, &evidence))
        return false;
    io = {210, 215, 50, 2048, 0, 512, 8, 1, true, DiskJoin::attributed};
    if (!check.add(io, ref, holder, 8, &evidence))
        return false;
    io = {0, 220, 0, 2560, 0, 512, 10, 0, true, DiskJoin::missingStart};
    if (!check.add(io, ref, holder, 8, &evidence))
        return false;
    return check.file == 2048 && check.covered.count() == 4 && evidence.byWriter == 512 && evidence.byHolder == 512 &&
           evidence.byOther == 512 && evidence.otherRundown == 512 && evidence.unknown == 512 &&
           evidence.duringWrite == 512 && evidence.deferred == 512 && evidence.duringFlush == 512 &&
           evidence.afterExit == 1024 && evidence.earliest == 110;
}

bool diskTest() {
    Session disk({}, fakeControl);
    if (disk.start(L"disk", Profile::disk, fakeStart))
        return false;
    const DeviceCounters counters{1, 200, 300, 5};
    if (!probe::stableCounters(counters, {1, 201, 300, 5}) || probe::stableCounters(counters, {2, 201, 300, 5}) ||
        probe::stableCounters(counters, {1, 201, 300, 6}) || probe::stableCounters(counters, {1, 199, 300, 5}))
        return false;
    probe::DiskReference ref{};
    ref.writeBegin = 100;
    ref.writeEnd = 125;
    ref.readBegin = 130;
    ref.readEnd = 160;
    ref.flushEnd = 180;
    ref.layout.count = 2;
    ref.layout.ranges[0] = {1024, 2048};
    ref.layout.ranges[1] = {8192, 9216};
    const TraceLifetime process{95, 199, 1, 0};
    DiskTransfer io{105, 115, 95, 512, 0, 1536, 77, 1, true, DiskJoin::attributed};
    probe::DirectionCheck check;
    if (!check.add(io, ref, process, 77) || check.file != 1024 || check.issuer != 1024)
        return false;
    io.offset = 8192;
    io.bytes = 1024;
    if (!check.add(io, ref, process, 77) || !check.exact(2048))
        return false;
    if (!check.add(io, ref, process, 77) || check.exact(3072))
        return false;
    io.processStart = 90;
    if (!check.add(io, ref, process, 77) || check.wrongOwner != 1024)
        return false;
    io.join = DiskJoin::unknownOwner;
    if (!check.add(io, ref, process, 77) || check.unresolved != 1024)
        return false;
    SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    auto mapping =
        detail::ownHandle(CreateFileMappingW(INVALID_HANDLE_VALUE, &security, PAGE_READWRITE, 0, 4096, nullptr));
    probe::Worker worker;
    if (!mapping || worker.start(nullptr, mapping.get()))
        return false;
    worker.poll(5000);
    return worker.valid();
}

bool selfTest() {
    unsigned called{};
    if (!runSeries([&](unsigned phase, unsigned index) { return called++ == phase * 10 + index; }) || called != 20)
        return false;
    called = 0;
    if (runSeries([&](unsigned, unsigned) { return ++called != 3; }) || called != 3)
        return false;
    Budget budget;
    {
        Session denied({}, fakeControl);
        if (denied.start(L"denied", Profile::scheduler, fakeStart) != ERROR_ACCESS_DENIED)
            return false;
    }
    if (stops)
        return false;
    {
        Session early({}, fakeControl);
        if (early.start(L"trial", Profile::scheduler, fakeStart))
            return false;
    }
    if (stops != 1)
        return false;
    {
        Session normal({}, fakeControl);
        if (normal.start(L"trial", Profile::scheduler, fakeStart) || normal.inspect(budget) ||
            normal.inspect(budget, true))
            return false;
    }
    if (stops != 2 || budget.peakKiB != 4096)
        return false;
    {
        Session processes({}, fakeControl), lifetimes({}, fakeControl);
        if (processes.start(L"control", Profile::control, fakeStart) != ERROR_INVALID_PARAMETER ||
            processes.start(L"process", Profile::process, fakeStart) ||
            lifetimes.start(L"lifetimes", Profile::lifetimes, fakeStart))
            return false;
    }
    if (stops != 4)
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
    volume.from = 200;
    volume.until = 500;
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
    record.EventHeader.TimeStamp.QuadPart = 500;
    countEvent(&record);
    record.EventHeader.TimeStamp.QuadPart = 199;
    countEvent(&record);
    return volume.starts == 1 && !volume.ends && volume.switches == 1 && volume.events == 5 && volume.first == 199 &&
           volume.last == 500 && volume.outside == 2 && volume.outsideSwitches == 2;
}
} // namespace
int main(int argc, char** argv) {
    if (argc == 4 && std::string_view(argv[1]) == "--disk-fill")
        return probe::writeChild(argv[2], argv[3]);
    if (argc == 4 && std::string_view(argv[1]) == "--disk-worker")
        return probe::diskChild(argv[2], argv[3]);
    if (argc == 4 && (std::string_view(argv[1]) == "--arm-disk" || std::string_view(argv[1]) == "--arm-disk-edges" ||
                      std::string_view(argv[1]) == "--arm-writeback")) {
        if (std::string_view(argv[2]).size() != 1 || std::string_view(argv[3]).size() != 1 ||
            !probe::validDrive(argv[2][0]) || !probe::validDrive(argv[3][0]) || argv[2][0] == argv[3][0])
            return 2;
        if (!SetConsoleCtrlHandler(onInterrupt, TRUE))
            return failure("SetConsoleCtrlHandler", GetLastError());
        const auto action = std::string_view(argv[1]);
        return series(action == "--arm-disk"         ? Series::disk
                      : action == "--arm-disk-edges" ? Series::diskEdges
                                                     : Series::writeback,
                      argv[2][0], argv[3][0]);
    }
    if (argc == 4 && std::string_view(argv[1]) == "--disk-check") {
        for (int i = 2; i < 4; ++i) {
            if (std::string_view(argv[i]).size() != 1)
                return 2;
            const auto binding = probe::binding(argv[i][0]);
            if (!binding)
                return failure("Disk binding", GetLastError());
            std::printf("disk=%lu cluster=%lu\n", binding->disk, binding->cluster);
        }
        return 0;
    }
    const std::string_view mode = argc == 2 ? argv[1] : "";
    if (mode == "--worker") {
        Sleep(40);
        return 0;
    }
    if (mode == "--self-test")
        return selfTest() && workerTest() && churnTest() && reconstructionTest() && diskTest() && boundaryTest() &&
                       writebackTest()
                   ? 0
                   : 1;
    if (mode == "--arm" || mode == "--arm-worker" || mode == "--arm-series" || mode == "--arm-compare" ||
        mode == "--arm-reconstruct") {
        if (!SetConsoleCtrlHandler(onInterrupt, TRUE))
            return failure("SetConsoleCtrlHandler", GetLastError());
        if (mode == "--arm-series" || mode == "--arm-compare")
            return series(mode == "--arm-compare" ? Series::comparison : Series::baseline);
        if (mode == "--arm-reconstruct")
            return series(Series::reconstruction);
        return measure(mode == "--arm-worker");
    }
    std::fputs("Use --self-test for a local worker and synthetic events. --arm and --arm-worker collect 10 seconds of "
               "system process and scheduler events. --arm-worker also checks a short worker's lifetime. --arm-series "
               "runs two sets of ten trials. --arm-compare runs four rotations of four thread workloads. "
               "--arm-reconstruct checks eight ten-second process and thread recordings with 100 workers each. "
               "--disk-check C E checks two fixed NTFS volumes. --arm-disk C E requests six ten-second recordings "
               "using two new delete-on-close files per trial. --arm-disk-edges C E tests four boundary trials. "
               "--arm-writeback C E tests six cached writeback trials.\n",
               stderr);
    return 2;
}
