// Opt-in comparison of all-client PDH/PerfLib batches and two known D3DKMT clients.
// Keep the SDK interfaces and unqualified counter registrations out of the recorder.
#include "collect/windows/NativeHandle.hpp"
#include "collect/windows/PerformanceQuery.hpp"
#include "collect/windows/ProcessScan.hpp"
#include "collect/windows/WddmClients.hpp"
#include <winternl.h>

#include <d3dkmthk.h>
#include <perflib.h>

#include <charconv>
#include <cstdio>
#include <cstring>

namespace {
using namespace procglass;
namespace win = procglass::windows;
namespace detail = win::detail;
constexpr unsigned maxNodes = 64;
using Ticks = long long;
Ticks now() {
    LARGE_INTEGER qpc;
    QueryPerformanceCounter(&qpc);
    return qpc.QuadPart;
}

struct Worker {
    unsigned pid{};
    detail::NativeHandle handle;
};
struct Sample {
    struct Node {
        Ticks time{}, running{};
    };
    struct Client {
        std::array<Node, maxNodes> nodes{};
        Ticks bytes{-1};
    };
    std::array<Client, 2> clients{};
    unsigned rows{}, unmatched{};
    Ticks begin{}, end{};
    void print(unsigned count) const {
        std::printf(" %lld %lld %u %u", begin, end, rows, unmatched);
        for (const auto& client : clients) {
            std::printf(" %lld", client.bytes);
            for (const auto& node : std::span(client.nodes).first(count))
                std::printf(" %lld %lld", node.time, node.running);
        }
    }
};

struct Match {
    std::array<Worker, 2> workers{};
    LUID luid{};
    unsigned nodes{};
    win::ProcessScan processes{win::ProcessReader::snapshot};
    bool add(Sample& sample, std::wstring_view name, bool engine, Ticks value, Ticks timestamp) const {
        const auto key = detail::parseInstance(name, engine);
        const auto id = (std::uint64_t{static_cast<unsigned>(luid.HighPart)} << 32) | luid.LowPart;
        if (!key || key->luid != id)
            return true;
        ++sample.rows;
        if (!std::ranges::binary_search(processes.processes(), key->pid, {}, [](const auto& p) { return p.key.pid; }))
            ++sample.unmatched;
        for (unsigned w = 0; w < workers.size(); ++w) {
            if (workers[w].pid != key->pid)
                continue;
            auto& out = sample.clients[w];
            if (value < 0)
                return false;
            if (engine) {
                if (key->engine >= nodes || timestamp <= 0 || out.nodes[key->engine].time)
                    return false;
                out.nodes[key->engine] = {timestamp, value};
            } else {
                if (out.bytes >= 0)
                    return false;
                out.bytes = value;
            }
        }
        return true;
    }

    bool direct(Sample& out) const {
        D3DKMT_QUERYSTATISTICS query{};
        query.AdapterLuid = luid;
        query.Type = D3DKMT_QUERYSTATISTICS_PROCESS_NODE;
        for (unsigned w = 0; w < workers.size(); ++w) {
            query.hProcess = workers[w].handle.get();
            for (unsigned n = 0; n < nodes; ++n) {
                query.QueryProcessNode.NodeId = n;
                const auto before = now();
                if (D3DKMTQueryStatistics(&query) != 0)
                    return false;
                out.clients[w].nodes[n] = {before + (now() - before) / 2,
                                           query.QueryResult.ProcessNodeInformation.RunningTime.QuadPart};
                ++out.rows;
            }
        }
        return true;
    }
};

struct Pdh {
    detail::PerformanceQuery query;
    detail::CounterArray activity, memory;
    bool init() {
        return query.add(L"\\GPU Engine(*)\\Utilization Percentage", activity.counter) &&
               query.add(L"\\GPU Process Memory(*)\\Dedicated Usage", memory.counter);
    }
    bool read(const Match& match, Sample& out) {
        if (!query.collect())
            return false;
        for (auto* metric : {&activity, &memory}) {
            const auto rows = metric->read();
            if (!rows)
                return false;
            for (const auto& row : *rows)
                if (row.szName && detail::validCounter(row.RawValue.CStatus) &&
                    !match.add(out, row.szName, metric == &activity, row.RawValue.FirstValue, row.RawValue.SecondValue))
                    return false;
        }
        return true;
    }
};

using Bytes = std::span<const std::byte>;
template <class T> bool take(Bytes& bytes, T& result) {
    if (bytes.size() < sizeof(result))
        return false;
    std::memcpy(&result, bytes.data(), sizeof(result));
    bytes = bytes.subspan(sizeof(result));
    return true;
}

struct Batch {
    // GPU Engine/Utilization Percentage and GPU Process Memory/Dedicated Usage on build 26200.
    static constexpr GUID engine{0x978c167d, 0x4764, 0x4d9c, {0x98, 0x24, 0x14, 0x74, 0x73, 0x51, 0xdc, 0x81}};
    static constexpr GUID memory{0xf802502b, 0x77b4, 0x4713, {0x81, 0xb3, 0x3b, 0xe0, 0x57, 0x59, 0xda, 0x5d}};
    struct alignas(8) Request {
        PERF_COUNTER_IDENTIFIER id;
        wchar_t wildcard[4]{L'*'};
    };
    std::vector<std::uint64_t> buffer = std::vector<std::uint64_t>(2 * 1024 * 1024 / sizeof(std::uint64_t));
    HANDLE query{};
    unsigned busy{};
    Batch() = default;
    Batch(const Batch&) = delete;
    Batch& operator=(const Batch&) = delete;
    ~Batch() {
        if (query)
            PerfCloseQueryHandle(query);
    }
    bool init() {
        Request counters[]{{{engine, 0, sizeof(Request), 2, PERF_WILDCARD_COUNTER}},
                           {{memory, 0, sizeof(Request), 4, PERF_WILDCARD_COUNTER}}};
        DWORD bytes{};
        if (PerfOpenQueryHandle(nullptr, &query) || PerfAddCounters(query, &counters[0].id, sizeof(counters)) ||
            counters[0].id.Status || counters[1].id.Status ||
            PerfQueryCounterInfo(query, &counters[0].id, sizeof(counters), &bytes) || bytes != sizeof(counters))
            return false;
        const auto& a = counters[0].id;
        const auto& b = counters[1].id;
        if (a.Size != sizeof(Request) || b.Size != sizeof(Request) || a.Index > 1 || b.Index != 1 - a.Index ||
            !((a.CounterSetGuid == engine && b.CounterSetGuid == memory) ||
              (b.CounterSetGuid == engine && a.CounterSetGuid == memory)))
            return false;
        busy = a.CounterSetGuid == engine ? a.Index : b.Index;
        return true;
    }

    bool read(const Match& match, Sample& out) {
        DWORD used{};
        auto* block = reinterpret_cast<PERF_DATA_HEADER*>(buffer.data());
        const auto storage = std::as_bytes(std::span(buffer));
        if (PerfQueryCounterData(query, block, static_cast<DWORD>(storage.size()), &used) || used > storage.size())
            return false;
        Bytes bytes = storage.first(used);
        PERF_DATA_HEADER data;
        if (!take(bytes, data) || data.dwTotalSize != used || data.dwNumCounters != 2)
            return false;
        for (unsigned i = 0; i < 2; ++i) {
            PERF_COUNTER_HEADER counter;
            PERF_MULTI_INSTANCES list;
            if (!take(bytes, counter) || counter.dwStatus || counter.dwType != PERF_MULTIPLE_INSTANCES ||
                !take(bytes, list) || counter.dwSize != sizeof(counter) + list.dwTotalSize ||
                list.dwTotalSize < sizeof(list) || list.dwTotalSize - sizeof(list) > bytes.size())
                return false;
            auto rows = bytes.first(list.dwTotalSize - sizeof(list));
            bytes = bytes.subspan(rows.size());
            for (unsigned j = 0; j < list.dwInstances; ++j) {
                PERF_INSTANCE_HEADER instance;
                if (!take(rows, instance) || instance.Size <= sizeof(instance) || instance.Size % 8 ||
                    instance.Size - sizeof(instance) > rows.size())
                    return false;
                const auto size = instance.Size - sizeof(instance);
                const std::wstring_view name(reinterpret_cast<const wchar_t*>(rows.data()), size / sizeof(wchar_t));
                const auto end = name.find(L'\0');
                rows = rows.subspan(size);
                PERF_COUNTER_DATA value;
                Ticks amount;
                if (end == name.npos || !take(rows, value) || value.dwDataSize != sizeof(amount) ||
                    value.dwSize != sizeof(value) + sizeof(amount) || !take(rows, amount) ||
                    !match.add(out, name.substr(0, end), i == busy, amount, data.PerfTime100NSec))
                    return false;
            }
            if (!rows.empty())
                return false;
        }
        return bytes.empty();
    }
};
} // namespace

int main(int argc, char** argv) {
    if (argc != 5)
        return 2;
    std::array<unsigned, 4> args{};
    for (unsigned i = 0; i < args.size(); ++i) {
        const std::string_view input(argv[i + 1]);
        const auto result = std::from_chars(input.data(), input.data() + input.size(), args[i]);
        if (result.ec != std::errc{} || result.ptr != input.data() + input.size())
            return 2;
    }
    Match match;
    match.luid = {args[2], static_cast<LONG>(args[3])};
    for (unsigned i = 0; i < match.workers.size(); ++i) {
        match.workers[i] = {args[i],
                            detail::ownHandle(OpenProcess(PROCESS_QUERY_INFORMATION | SYNCHRONIZE, FALSE, args[i]))};
        if (!match.workers[i].handle)
            return 3;
    }
    D3DKMT_QUERYSTATISTICS stats{};
    stats.Type = D3DKMT_QUERYSTATISTICS_ADAPTER;
    stats.AdapterLuid = match.luid;
    if (D3DKMTQueryStatistics(&stats) != 0)
        return 4;
    match.nodes = stats.QueryResult.AdapterInformation.NodeCount;
    if (!match.nodes || match.nodes > maxNodes)
        return 5;
    Pdh pdh;
    Batch batch;
    if (!pdh.init() || !batch.init())
        return 6;
    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    std::printf("%u %lld\n", match.nodes, freq.QuadPart);
    std::fflush(stdout);
    char line[16];
    while (std::fgets(line, sizeof(line), stdin)) {
        if (!match.processes.sample())
            return 7;
        std::array<Sample, 3> samples{};
        // Rotate the order to expose any benefit from a provider cache.
        for (unsigned n = 0; n < 3; ++n) {
            const auto index = (n + static_cast<unsigned>(line[0] - '0')) % 3;
            auto& s = samples[index];
            s.begin = now();
            const auto ok = index == 0 ? pdh.read(match, s) : index == 1 ? batch.read(match, s) : match.direct(s);
            s.end = now();
            if (!ok) {
                std::fprintf(stderr, "Reader %u failed, omitting this batch\n", index);
                s.clients = {};
                s.rows = s.unmatched = 0;
            }
        }
        for (const auto& worker : match.workers)
            if (WaitForSingleObject(worker.handle.get(), 0) != WAIT_TIMEOUT)
                return 11;
        for (const auto& s : samples)
            s.print(match.nodes);
        std::puts("");
        std::fflush(stdout);
    }
    return 0;
}
