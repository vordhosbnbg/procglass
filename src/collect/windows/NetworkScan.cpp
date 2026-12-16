#include "collect/windows/NetworkScan.hpp"
#include "collect/windows/NativeHandle.hpp"
#include "collect/windows/ProcessSnapshot.hpp"

namespace procglass::windows {
using namespace std::chrono_literals;
namespace detail {
NetworkResult decodeNetworkCounters(unsigned build, long status, unsigned length, NetworkCounters data) {
    static_assert(sizeof(NetworkCounters) == 16);
    if (build < 26100 || status == static_cast<LONG>(0xc0000003u) || status == static_cast<LONG>(0xc0000002u))
        return std::unexpected(NetworkError::unavailable);
    if (status == static_cast<LONG>(0xc0000022u))
        return std::unexpected(NetworkError::denied);
    if (status != 0 || length != sizeof(data))
        return std::unexpected(NetworkError::failed);
    return data;
}
NetworkResult readNetworkCounters(void* handle) {
    // ProcessNetworkIoCounters (phnt/ntpsapi.h), Windows 11 24H2 and later.
    // Require a successful runtime probe and exact size before accepting zeroes.
    using Query = LONG(NTAPI*)(HANDLE, ULONG, void*, ULONG, ULONG*);
    static const auto query =
        reinterpret_cast<Query>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess"));
    static const auto build = systemBuild();
    if (build < 26100 || !query)
        return std::unexpected(NetworkError::unavailable);
    NetworkCounters data;
    ULONG length{};
    const auto status = query(handle, 114, &data, sizeof(data), &length);
    return decodeNetworkCounters(build, status, length, data);
}
} // namespace detail

struct NetworkScan::State {
    struct Entry {
        ProcessKey key;
        detail::NativeHandle handle;
        Milliseconds retry{};
    };
    std::vector<Entry> previous, current;
    std::vector<NetworkTotal> values;
    std::vector<NetworkTotal> exited;
    NetworkHandles policy;
    NetworkCoverage coverage;
    const bool supported = detail::readNetworkCounters(GetCurrentProcess()).has_value();

    explicit State(NetworkHandles handles) : policy(handles) {
        if (supported) {
            previous.reserve(ProcessObservation::limit);
            current.reserve(ProcessObservation::limit);
            values.reserve(ProcessObservation::limit);
            if (policy == NetworkHandles::reuse)
                exited.reserve(handleLimit);
        }
    }

    detail::NetworkResult measure(Entry& entry, Milliseconds now) {
        if (entry.retry > now) {
            ++coverage.cachedDenials;
            return std::unexpected(detail::NetworkError::denied);
        }
        if (entry.handle)
            ++coverage.reused;
        else {
            entry.handle =
                detail::ownHandle(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, entry.key.pid));
            if (!entry.handle)
                return std::unexpected(GetLastError() == ERROR_ACCESS_DENIED ? detail::NetworkError::denied
                                                                             : detail::NetworkError::failed);
            ++coverage.opened;
            FILETIME created{}, exitTime{}, kernel{}, user{};
            if (!GetProcessTimes(entry.handle.get(), &created, &exitTime, &kernel, &user) ||
                ((std::uint64_t{created.dwHighDateTime} << 32) | created.dwLowDateTime) != entry.key.started)
                return std::unexpected(detail::NetworkError::failed);
        }
        return detail::readNetworkCounters(entry.handle.get());
    }

    // Only the original handle proves the exit belongs to a measured
    // lifetime. A disappearance alone could also be a truncated snapshot.
    bool observeExit(const Entry& entry) {
        const auto result = detail::readNetworkCounters(entry.handle.get());
        if (!result)
            return false;
        exited.push_back({entry.key, *result});
        return true;
    }

    void retire(Entry& entry) {
        if (!entry.handle)
            return;
        if (WaitForSingleObject(entry.handle.get(), 0) == WAIT_OBJECT_0)
            observeExit(entry);
        entry.handle.reset();
        --coverage.retained;
    }
};

NetworkScan::NetworkScan(NetworkHandles handles) : state_(std::make_unique<State>(handles)) {}
NetworkScan::~NetworkScan() = default;
std::span<const NetworkTotal> NetworkScan::exits() const {
    return state_->exited;
}
NetworkCoverage NetworkScan::coverage() const {
    return state_->coverage;
}
std::span<const NetworkTotal> NetworkScan::read(std::span<const ProcessObservation> processes, Milliseconds now) {
    auto& s = *state_;
    auto& coverage = s.coverage;
    coverage = {.supported = s.supported};
    s.values.clear();
    s.exited.clear();
    if (!s.supported || processes.size() > ProcessObservation::limit) {
        coverage.missing = static_cast<unsigned>(processes.size());
        s.current.clear();
        return {};
    }
    s.previous.swap(s.current);
    auto prior = s.previous.begin();
    // Count still-pinned handles in the old buffer too. An overflow query can
    // borrow one temporary handle, without displacing another live lifetime.
    for (const auto& entry : s.previous)
        coverage.retained += bool(entry.handle);
    for (const auto& p : processes) {
        while (prior != s.previous.end() && prior->key < p.key)
            s.retire(*prior++);
        State::Entry entry{p.key, {}};
        if (prior != s.previous.end() && prior->key == p.key)
            entry = std::move(*prior++);
        const bool pinned = bool(entry.handle);
        const auto result = s.measure(entry, now);
        if (result) {
            const auto state = WaitForSingleObject(entry.handle.get(), 0);
            if (state != WAIT_TIMEOUT) {
                coverage.retained -= pinned;
                // The worker may have exited after the snapshot or even
                // during the query. Only accept a read made after signaling.
                if (pinned && state == WAIT_OBJECT_0 && s.observeExit(entry))
                    ++coverage.exitedDuringScan;
                else
                    ++coverage.missing;
                continue;
            }
            s.values.push_back({entry.key, *result});
            if (s.policy == NetworkHandles::reuse && (pinned || coverage.retained < handleLimit)) {
                coverage.retained += !pinned;
                s.current.push_back(std::move(entry));
            }
        } else {
            coverage.retained -= pinned;
            if (result.error() == detail::NetworkError::denied) {
                ++coverage.denied;
                if (s.policy == NetworkHandles::reuse) {
                    if (entry.retry <= now)
                        entry.retry = now + 5s;
                    s.current.push_back({entry.key, {}, entry.retry});
                }
            } else
                ++coverage.missing;
        }
    }
    for (; prior != s.previous.end(); ++prior)
        s.retire(*prior);
    s.previous.clear();
    return s.values;
}
} // namespace procglass::windows
