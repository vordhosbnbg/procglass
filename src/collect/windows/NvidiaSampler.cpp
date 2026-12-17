#include "collect/windows/NvidiaSampler.hpp"
#include "collect/windows/NvidiaTask.hpp"
#include <objbase.h>
#include <sddl.h>
#include <shellapi.h>

#include <algorithm>
#include <charconv>
#include <string>

namespace procglass::windows::detail::sampler {
namespace {
constexpr wchar_t prefix[] = L"\\\\.\\pipe\\ProcGlass.Nvidia.";
constexpr DWORD handshakeMs = 5000;
constexpr auto stopped = NvidiaIssue::helperStopped;
constexpr auto failed = NvidiaIssue::elevationFailed;

std::wstring image(HANDLE process) {
    std::wstring name(32768, L'\0');
    DWORD size = static_cast<DWORD>(name.size());
    if (!QueryFullProcessImageNameW(process, 0, name.data(), &size))
        return {};
    name.resize(size);
    return name;
}

NativeHandle listen(const std::wstring& name) {
    PSECURITY_DESCRIPTOR descriptor{};
    // Only the owner and administrators, including over-the-shoulder UAC.
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GA;;;OW)(A;;GRGW;;;BA)", SDDL_REVISION_1,
                                                              &descriptor, nullptr))
        return {};
    const std::unique_ptr<void, decltype(&LocalFree)> owner(descriptor, LocalFree);
    SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), descriptor, FALSE};
    return ownHandle(CreateNamedPipeW(name.c_str(),
                                      PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                      PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_REJECT_REMOTE_CLIENTS, 1,
                                      sizeof(Request), 8 * sizeof(Packet), 0, &security));
}

// Each side has at most one outstanding operation. A stalled reader, cancelled
// revision or broken connection must not keep the device reserved indefinitely.
class Pipe {
  public:
    explicit Pipe(NativeHandle handle) : pipe_(std::move(handle)) {}
    explicit operator bool() const {
        return pipe_ && event_;
    }
    HANDLE get() const {
        return pipe_.get();
    }

    bool connect(const PmPublish& publish) {
        OVERLAPPED operation{};
        operation.hEvent = event_.get();
        if (ConnectNamedPipe(get(), &operation))
            return true;
        const DWORD error = GetLastError();
        return error == ERROR_PIPE_CONNECTED ||
               (error == ERROR_IO_PENDING && finish(operation, 0, handshakeMs, &publish));
    }

    template <class T> bool transfer(T& message, bool write, DWORD timeout, const PmPublish* publish = nullptr) {
        OVERLAPPED operation{};
        operation.hEvent = event_.get();
        DWORD bytes{};
        const BOOL immediate = write ? WriteFile(get(), &message, sizeof(T), &bytes, &operation)
                                     : ReadFile(get(), &message, sizeof(T), &bytes, &operation);
        if (immediate)
            return bytes == sizeof(T);
        return GetLastError() == ERROR_IO_PENDING && finish(operation, sizeof(T), timeout, publish);
    }

  private:
    bool finish(OVERLAPPED& operation, DWORD expected, DWORD timeout, const PmPublish* publish) {
        DWORD bytes{};
        const auto start = GetTickCount64();
        do {
            const auto result = WaitForSingleObject(event_.get(), 50);
            if (result == WAIT_OBJECT_0)
                return GetOverlappedResult(get(), &operation, &bytes, FALSE) && bytes == expected;
            if (result != WAIT_TIMEOUT || (publish && !(*publish)({})))
                break;
        } while (GetTickCount64() - start < timeout);
        CancelIoEx(get(), &operation);
        // Keep the stack buffers alive until the cancelled operation completes.
        GetOverlappedResult(get(), &operation, &bytes, TRUE);
        return false;
    }
    NativeHandle pipe_, event_{ownHandle(CreateEventW(nullptr, TRUE, FALSE, nullptr))};
};

bool validId(std::string_view id) {
    return id.starts_with("nvml:GPU-") && id.size() > 9 && id.size() < Request{}.id.size() &&
           id.find_first_not_of("0123456789abcdefABCDEF-", 9) == std::string_view::npos;
}
} // namespace

NvidiaIssue Receiver::accept(const Packet& packet, Milliseconds now, const PmPublish& publish) {
    if (packet.version != magic || packet.luid != luid_ || packet.sequence != sequence_ || packet.reserved ||
        packet.count > packet.rows.size())
        return stopped;
    if (!packet.count) {
        if (!sequence_ && packet.issue >= static_cast<unsigned>(NvidiaIssue::adapterUnavailable) &&
            packet.issue <= static_cast<unsigned>(NvidiaIssue::startupFailed))
            return static_cast<NvidiaIssue>(packet.issue);
        return stopped;
    }
    if (packet.issue)
        return stopped;
    std::array<GpuCounterInterval, 4> batch{};
    auto last = last_;
    for (size_t i = 0; i < packet.count; ++i) {
        const auto& row = packet.rows[i];
        if (row.begin < last.count() || row.end <= row.begin || row.end > now.count() || row.end - row.begin < 99 ||
            row.end - row.begin > 101 ||
            !(row.execution >= 0 && row.execution <= 1 && row.bandwidth >= 0 && row.bandwidth <= 1))
            return stopped;
        last = Milliseconds{row.end};
        batch[i] = {Milliseconds{row.begin}, last, row.execution, row.bandwidth};
    }
    if (now - last > Milliseconds{500} || !publish(std::span(batch).first(packet.count)))
        return stopped;
    ++sequence_;
    last_ = last;
    return NvidiaIssue::none;
}

bool isElevated() {
    HANDLE token{};
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return false;
    const auto owner = ownHandle(token);
    TOKEN_ELEVATION elevation{};
    DWORD size{};
    return GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size) &&
           elevation.TokenIsElevated;
}

LaunchResult elevate(const wchar_t* executable, const wchar_t* parameters) {
    if (isElevated())
        return std::unexpected(NvidiaIssue::accessDenied);
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)))
        return std::unexpected(failed);
    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    info.lpVerb = L"runas";
    info.lpFile = executable;
    info.lpParameters = parameters;
    info.nShow = SW_HIDE;
    const auto ok = ShellExecuteExW(&info);
    const auto error = GetLastError();
    CoUninitialize();
    if (!ok || !info.hProcess)
        return std::unexpected(!ok && error == ERROR_CANCELLED ? NvidiaIssue::elevationCancelled : failed);
    return ownHandle(info.hProcess);
}

static NvidiaIssue stream(Pipe& pipe, const CaptureClock& clock, PmAdapter adapter, const PmPublish& publish) {
    Request request{.luid = adapter.luid, .origin = clock.origin()};
    std::ranges::copy(adapter.id, request.id.begin());
    Receiver receiver(adapter.luid, clock.now().boot);
    if (!pipe.transfer(request, true, handshakeMs, &publish))
        return failed;
    DWORD timeout = handshakeMs;
    for (;;) {
        Packet packet{};
        if (!pipe.transfer(packet, false, timeout, &publish))
            return stopped;
        const auto issue = receiver.accept(packet, clock.now().boot, publish);
        if (issue != NvidiaIssue::none)
            return issue;
        timeout = 1000;
    }
}

NvidiaIssue receive(const CaptureClock& clock, PmAdapter adapter, const PmPublish& publish, Launch launch) {
    if (!adapter.luid || !validId(adapter.id))
        return NvidiaIssue::adapterUnavailable;
    const auto exe = image(GetCurrentProcess());
    GUID id{};
    wchar_t nonce[39]{};
    if (exe.empty() || FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, nonce, 39))
        return failed;
    Pipe pipe(listen(std::wstring(prefix) + nonce));
    if (!pipe || !publish({}))
        return failed;
    const auto args = L"--nvidia-sampler " + std::to_wstring(GetCurrentProcessId()) + L" " + nonce;
    auto child = launch(exe.c_str(), args.c_str());
    if (!child)
        return child.error();
    ULONG pid{};
    if (!publish({}) || !pipe.connect(publish) || !GetNamedPipeClientProcessId(pipe.get(), &pid) || !pid ||
        pid != GetProcessId(child->get()) || WaitForSingleObject(child->get(), 0) != WAIT_TIMEOUT)
        return failed;
    return stream(pipe, clock, adapter, publish);
}

NvidiaIssue receiveScheduled(const CaptureClock& clock, PmAdapter adapter, const PmPublish& publish) {
    if (!adapter.luid || !validId(adapter.id))
        return NvidiaIssue::adapterUnavailable;
    const auto id = task::identity();
    if (id.pipe.empty())
        return NvidiaIssue::taskFailed;
    Pipe pipe(listen(id.pipe));
    ULONG pid{};
    if (!pipe || !publish({}) || !task::run() || !pipe.connect(publish) ||
        !GetNamedPipeClientProcessId(pipe.get(), &pid))
        return NvidiaIssue::taskFailed;
    const auto child = ownHandle(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid));
    if (!child || !task::peer(child.get(), id, true) || WaitForSingleObject(child.get(), 0) != WAIT_TIMEOUT)
        return NvidiaIssue::taskFailed;
    return stream(pipe, clock, adapter, publish);
}

static int servePipe(const std::wstring& name, DWORD pid, const task::Identity* scheduled, Provider provider) {
    // An ordinary server may verify the peer but must never impersonate it.
    Pipe pipe(ownHandle(CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                    FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr)));
    ULONG server{};
    DWORD mode = PIPE_READMODE_MESSAGE;
    if (!pipe || !GetNamedPipeServerProcessId(pipe.get(), &server) || !server || (pid && server != pid) ||
        !SetNamedPipeHandleState(pipe.get(), &mode, nullptr, nullptr))
        return 2;
    const auto owner = ownHandle(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, server));
    if (!owner)
        return 2;
    if (scheduled) {
        if (!task::peer(owner.get(), *scheduled, false))
            return 2;
    } else {
        const auto exe = image(GetCurrentProcess());
        if (exe.empty() || image(owner.get()) != exe)
            return 2;
    }
    Request request{};
    if (!pipe.transfer(request, false, handshakeMs) || request.version != magic || request.reserved || !request.luid ||
        request.id.back() || !validId(request.id.data()))
        return 2;
    CaptureClock clock;
    if (!clock.alignTo(request.origin))
        return 2;
    std::uint64_t sequence{};
    const auto send = [&](std::span<const GpuCounterInterval> rows) {
        DWORD available{};
        if (WaitForSingleObject(owner.get(), 0) != WAIT_TIMEOUT ||
            !PeekNamedPipe(pipe.get(), nullptr, 0, nullptr, &available, nullptr) || available)
            return false;
        if (rows.empty())
            return true;
        Packet packet{.luid = request.luid, .sequence = sequence++};
        if (rows.size() > packet.rows.size())
            return false;
        for (const auto& row : rows)
            packet.rows[packet.count++] = {row.begin.count(), row.end.count(), row.execution, row.bandwidth};
        return pipe.transfer(packet, true, 250);
    };
    if (!send({}))
        return 2;
    // The provider independently verifies the selected LUID, UUID and topology.
    // No cache reads or writes under the elevated token.
    const auto issue = provider(clock, {request.luid, request.id.data()}, {}, send);
    Packet end{.luid = request.luid, .sequence = sequence, .issue = static_cast<unsigned>(issue)};
    (void)pipe.transfer(end, true, 250);
    return 0;
}

int serve(std::string_view parent, std::string_view nonce, Provider provider) {
    DWORD pid{};
    const auto parsed = std::from_chars(parent.data(), parent.data() + parent.size(), pid);
    if (parsed.ec != std::errc{} || parsed.ptr != parent.data() + parent.size() || !pid || nonce.size() != 38 ||
        nonce.front() != '{' || nonce.back() != '}' ||
        nonce.substr(1, 36).find_first_not_of("0123456789abcdefABCDEF-") != std::string_view::npos)
        return 2;
    std::wstring name(prefix);
    name.append(nonce.begin(), nonce.end());
    return servePipe(name, pid, nullptr, provider);
}

int serveScheduled() {
    const auto id = task::identity();
    if (!isElevated() || !task::peer(GetCurrentProcess(), id, true) || !task::trustedFiles(id))
        return 2;
    return servePipe(id.pipe, 0, &id, runNvidiaSession);
}
} // namespace procglass::windows::detail::sampler
