#pragma once
#include "collect/windows/NativeHandle.hpp"
#include <evntrace.h>

#include <array>
#include <cstddef>
#include <cstring>
#include <evntcons.h>
#include <type_traits>

namespace procglass::windows::probe {
struct Identity {
    DWORD pid{}, tid{};
};
struct Lifetime {
    LONGLONG start{}, end{};
    [[nodiscard]] bool ordered() const {
        return start > 0 && start < end;
    }
};

// Classic process and thread events can be emitted in the creator's context.
// Read just the fixed identity prefix of the versioned payload, never the header IDs.
inline Identity decodeLifetime(const EVENT_RECORD& record, bool processEvent, unsigned& skipped) {
    const auto& header = record.EventHeader;
    const auto version = header.EventDescriptor.Version;
    const auto width = header.Flags & (EVENT_HEADER_FLAG_32_BIT_HEADER | EVENT_HEADER_FLAG_64_BIT_HEADER);
    if (version < 2 || version > 4 || !(header.Flags & EVENT_HEADER_FLAG_CLASSIC_HEADER) ||
        (width != EVENT_HEADER_FLAG_32_BIT_HEADER && width != EVENT_HEADER_FLAG_64_BIT_HEADER)) {
        ++skipped;
        return {};
    }
    const unsigned keyBytes = width == EVENT_HEADER_FLAG_32_BIT_HEADER ? 4 : 8;
    if (!record.UserData || record.UserDataLength < (processEvent ? keyBytes + 4 : 8)) {
        ++skipped;
        return {};
    }
    const auto* bytes = static_cast<const unsigned char*>(record.UserData);
    DWORD pid{}, tid{};
    std::memcpy(&pid, bytes + (processEvent ? keyBytes : 0), sizeof(pid));
    if (!processEvent)
        std::memcpy(&tid, bytes + 4, sizeof(tid));
    return {pid, tid};
}

struct WorkerEvents {
    Identity expected;
    Lifetime process, thread;
    unsigned skipped{};
    bool ambiguous{};

    void observe(Identity owner, bool processEvent, UCHAR opcode, LONGLONG qpc) {
        if (owner.pid != expected.pid || (!processEvent && owner.tid != expected.tid))
            return;
        auto& span = processEvent ? process : thread;
        auto& stamp = opcode == EVENT_TRACE_TYPE_START ? span.start : span.end;
        if (stamp || qpc <= 0) {
            ambiguous = true;
            return;
        }
        stamp = qpc;
    }
    [[nodiscard]] bool matches(LONGLONG before, LONGLONG created, LONGLONG after) const {
        return matchesProcess(before, created, after) && thread.ordered() && process.start <= thread.start &&
               thread.end <= process.end;
    }
    [[nodiscard]] bool matchesProcess(LONGLONG before, LONGLONG created, LONGLONG after) const {
        return !skipped && !ambiguous && process.ordered() && before <= process.start && process.start <= created &&
               process.end <= after;
    }
};

inline LONGLONG ticks() {
    LARGE_INTEGER qpc{};
    QueryPerformanceCounter(&qpc);
    return qpc.QuadPart;
}

// Keep both handles until after the consumer has drained. The independent evidence
// comes from the child that CreateProcess returned, without reopening a PID.
class Worker {
    detail::NativeHandle process_, thread_;

  public:
    Identity identity;
    LONGLONG before{}, created{}, after{};
    DWORD start(wchar_t* arguments = nullptr, HANDLE inherited = nullptr, HANDLE file = nullptr) {
        std::array<wchar_t, 32768> path{};
        const auto length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (!length || length >= path.size())
            return GetLastError();
        STARTUPINFOEXW startup{};
        startup.StartupInfo.cb = inherited ? sizeof(startup) : sizeof(STARTUPINFOW);
        alignas(std::max_align_t) std::array<std::byte, 1024> storage{};
        SIZE_T size = storage.size();
        if (inherited) {
            startup.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
            if (!InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &size))
                return GetLastError();
        }
        const std::unique_ptr<std::remove_pointer_t<LPPROC_THREAD_ATTRIBUTE_LIST>,
                              decltype(&DeleteProcThreadAttributeList)>
            attributes(startup.lpAttributeList, &DeleteProcThreadAttributeList);
        std::array<HANDLE, 2> handles{inherited, file};
        if (inherited &&
            !UpdateProcThreadAttribute(attributes.get(), 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles.data(),
                                       file ? sizeof(handles) : sizeof(HANDLE), nullptr, nullptr))
            return GetLastError();
        PROCESS_INFORMATION info{};
        wchar_t command[] = L"procglass_windows_trace_probe.exe --worker";
        before = ticks();
        if (!CreateProcessW(path.data(), arguments ? arguments : command, nullptr, nullptr, inherited != nullptr,
                            CREATE_NO_WINDOW | (inherited ? EXTENDED_STARTUPINFO_PRESENT : 0), nullptr, nullptr,
                            &startup.StartupInfo, &info))
            return GetLastError();
        created = ticks();
        process_ = detail::ownHandle(info.hProcess);
        thread_ = detail::ownHandle(info.hThread);
        identity = {info.dwProcessId, info.dwThreadId};
        return ERROR_SUCCESS;
    }
    void poll(DWORD timeout = 0) {
        if (!after && process_ && WaitForSingleObject(process_.get(), timeout) == WAIT_OBJECT_0)
            after = ticks();
    }
    [[nodiscard]] bool valid() const {
        DWORD code{};
        return after && identity.pid && identity.tid && GetProcessId(process_.get()) == identity.pid &&
               GetThreadId(thread_.get()) == identity.tid && GetProcessIdOfThread(thread_.get()) == identity.pid &&
               GetExitCodeProcess(process_.get(), &code) && code == 0;
    }
};
} // namespace procglass::windows::probe
