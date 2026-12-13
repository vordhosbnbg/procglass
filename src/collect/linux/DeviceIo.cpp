#include "collect/linux/DeviceIo.hpp"
#include "collect/linux/bpf/DeviceRows.h"

#include <algorithm>
#include <bpf/bpf.h>
#include <bpf/libbpf.h>
#include <cerrno>
#include <cstdio>
#include <unistd.h>

namespace procglass::collector {
namespace {
constexpr unsigned char blockProgram[]{
#include "BlockIoBpf.inc"
};
constexpr unsigned char networkProgram[]{
#include "NetworkIoBpf.inc"
};
constexpr std::uint64_t second = 1000000000;
static_assert(2 * deviceIoLimit == IoBatch::limit);

struct DestroyLink {
    void operator()(bpf_link* link) const {
        bpf_link__destroy(link);
    }
};
struct Source {
    std::unique_ptr<bpf_object, decltype(&bpf_object__close)> object{nullptr, bpf_object__close};
    std::array<std::unique_ptr<bpf_link, DestroyLink>, 5> links;
    int rows{-1}, lost{-1};

    bool attach(std::span<const unsigned char> bytes) {
        object.reset(bpf_object__open_mem(bytes.data(), bytes.size(), nullptr));
        if (!object || bpf_object__load(object.get()))
            return false;
        rows = bpf_object__find_map_fd_by_name(object.get(), "totals");
        lost = bpf_object__find_map_fd_by_name(object.get(), "lost");
        if (rows < 0 || lost < 0)
            return false;
        bpf_program* program;
        unsigned i = 0;
        bpf_object__for_each_program(program, object.get()) {
            if (i == links.size())
                return false;
            links[i].reset(bpf_program__attach(program));
            if (!links[i++])
                return false;
        }
        return i > 0;
    }
};
} // namespace

struct DeviceIo::State {
    Source disk, net;
    IoBatch batch{};
    std::array<DeviceKey, deviceIoLimit> keys;
    std::array<DeviceValue, deviceIoLimit> values;
    const long ticks = sysconf(_SC_CLK_TCK);

    State() {
        if (!disk.attach(blockProgram)) {
            std::fputs("ProcGlass collector: block submissions unavailable\n", stderr);
            disk = {};
        }
        if (!net.attach(networkProgram)) {
            std::fputs("ProcGlass collector: socket traffic unavailable\n", stderr);
            net = {};
        }
    }

    void collect(Source& source, IoSource kind, std::uint32_t& loss, const SnapshotHeader& header,
                 std::span<const ProcessCounters> processes) {
        if (!source.object || ticks <= 0)
            return;
        std::uint32_t zero = 0, next = 0, count = deviceIoLimit;
        const int result =
            bpf_map_lookup_batch(source.rows, nullptr, &next, keys.data(), values.data(), &count, nullptr);
        if ((result && result != -ENOENT) || bpf_map_lookup_elem(source.lost, &zero, &loss))
            return;
        batch.sources |= kind;
        for (unsigned i = 0; i < count; ++i) {
            const auto& key = keys[i];
            const auto& value = values[i];
            const auto start = key.startedNs / second * ticks + key.startedNs % second * ticks / second;
            // Keep live keys across idle periods. Retire only exited lifetimes after a grace period.
            if (!header.omitted && header.bootBeginNs > value.lastNs + 2 * second &&
                std::ranges::none_of(
                    processes, [&](const ProcessCounters& p) { return p.pid == key.pid && p.startTicks == start; })) {
                bpf_map_delete_elem(source.rows, &key);
                continue;
            }
            const auto id =
                kind == block ? (std::uint64_t{key.device >> 20} << 32) | (key.device & 0xfffff) : key.device;
            batch.records[batch.count++] = {start, id, key.generation, value.input, value.output, key.pid, kind};
        }
    }
};

DeviceIo::DeviceIo() : state_(std::make_unique<State>()) {}
DeviceIo::~DeviceIo() = default;
const IoBatch& DeviceIo::sample(const SnapshotHeader& header, std::span<const ProcessCounters> processes) {
    auto& batch = state_->batch;
    batch.count = batch.sources = batch.blockLoss = batch.networkLoss = 0;
    state_->collect(state_->disk, block, batch.blockLoss, header, processes);
    state_->collect(state_->net, network, batch.networkLoss, header, processes);
    return batch;
}
} // namespace procglass::collector
