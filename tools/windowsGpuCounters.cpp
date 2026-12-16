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
        ULONG queued{}, completed{}, dmaQueued{}, dmaCompleted{};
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

    bool direct(Sample& out, bool physical = false) const {
        D3DKMT_QUERYSTATISTICS query{};
        query.AdapterLuid = luid;
        query.Type = D3DKMT_QUERYSTATISTICS_PROCESS_NODE;
#if defined(DXGKDDI_INTERFACE_VERSION_WDDM3_1) && DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WDDM3_1
        if (physical)
            query.Type = D3DKMT_QUERYSTATISTICS_PROCESS_NODE2;
#else
        if (physical)
            return false;
#endif
        for (unsigned w = 0; w < workers.size(); ++w) {
            query.hProcess = workers[w].handle.get();
            for (unsigned n = 0; n < nodes; ++n) {
#if defined(DXGKDDI_INTERFACE_VERSION_WDDM3_1) && DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WDDM3_1
                if (physical)
                    query.QueryProcessNode2 = {0, static_cast<UINT16>(n)};
                else
#endif
                    query.QueryProcessNode.NodeId = n;
                const auto before = now();
                if (D3DKMTQueryStatistics(&query) != 0)
                    return false;
                const auto midpoint = before + (now() - before) / 2;
                const auto& value = query.QueryResult.ProcessNodeInformation;
                const auto& queue = value.PacketStatistics.QueuePacket[D3DKMT_RenderCommandBuffer];
                const auto& dma = value.PacketStatistics.DmaPacket[D3DKMT_ClientRenderBuffer];
                out.clients[w].nodes[n] = {
                    midpoint,           value.RunningTime.QuadPart, queue.PacketSubmited, queue.PacketCompleted,
                    dma.PacketSubmited, dma.PacketCompleted};
                ++out.rows;
            }
        }
        return true;
    }
};

// Compare the two node selectors on the same physical adapter. Keep packet
// counts separate from time, including on systems with hardware scheduling.
int nodeTrial(const Match& match) {
    D3DKMT_OPENADAPTERFROMLUID open{};
    open.AdapterLuid = match.luid;
    if (D3DKMTOpenAdapterFromLuid(&open))
        return 12;
    const auto info = [&](KMTQUERYADAPTERINFOTYPE type, auto& data) {
        D3DKMT_QUERYADAPTERINFO req{};
        req.hAdapter = open.hAdapter;
        req.Type = type;
        req.pPrivateDriverData = &data;
        req.PrivateDriverDataSize = sizeof(data);
        return D3DKMTQueryAdapterInfo(&req) == 0;
    };
    UINT count{};
    const bool single = info(KMTQAITYPE_PHYSICALADAPTERCOUNT, count) && count == 1;
    int scheduling = -1;
#if defined(DXGKDDI_INTERFACE_VERSION_WDDM2_7) && DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WDDM2_7
    D3DKMT_WDDM_2_7_CAPS caps{};
    if (info(KMTQAITYPE_WDDM_2_7_CAPS, caps))
        scheduling = caps.HwSchEnabled ? 1 : 0;
#endif
    D3DKMT_CLOSEADAPTER close{open.hAdapter};
    D3DKMTCloseAdapter(&close);
    if (!single)
        return 13;
    LARGE_INTEGER hz{};
    QueryPerformanceFrequency(&hz);
    std::printf("%u %lld %d\n", match.nodes, hz.QuadPart, scheduling);
    std::fflush(stdout);
    char line[16];
    while (std::fgets(line, sizeof(line), stdin)) {
        std::array<Sample, 2> samples{};
        for (unsigned i = 0; i < samples.size(); ++i) {
            const unsigned index = line[0] == '1' ? 1 - i : i;
            auto& out = samples[index];
            out.begin = now();
            const auto ok = match.direct(out, index != 0);
            out.end = now();
            if (!ok)
                return 14;
        }
        for (const auto& worker : match.workers)
            if (WaitForSingleObject(worker.handle.get(), 0) != WAIT_TIMEOUT)
                return 11;
        for (const auto& out : samples) {
            std::printf(" %lld %lld", out.begin, out.end);
            for (const auto& client : out.clients)
                for (const auto& n : std::span(client.nodes).first(match.nodes))
                    std::printf(" %lld %lld %lu %lu %lu %lu", n.time, n.running, n.queued, n.completed, n.dmaQueued,
                                n.dmaCompleted);
        }
        std::puts("");
        std::fflush(stdout);
    }
    return 0;
}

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
    const bool nodes = argc == 6 && std::string_view(argv[5]) == "--nodes";
    if (argc != 5 && !nodes)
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
    if (nodes)
        return nodeTrial(match);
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
