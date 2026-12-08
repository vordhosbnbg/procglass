#include "collect/linux/SchedulerEvents.hpp"
#include "collect/linux/bpf/RuntimeRows.h"
#include <algorithm>
#include <array>
#include <cerrno>
#include <limits>
#include <time.h>
#include <unistd.h>

#include <bpf/bpf.h>
#include <bpf/libbpf.h>

namespace procglass::collector {
namespace {
constexpr unsigned char programBytes[]{
#include "RuntimeBpf.inc"
};
constexpr std::uint64_t nsPerSecond = 1000000000;
static_assert(sizeof(RuntimeKey) == 16 && sizeof(RuntimeValue) == 24);

std::uint64_t now(clockid_t clock) {
    timespec stamp{};
    clock_gettime(clock, &stamp);
    return stamp.tv_sec * nsPerSecond + stamp.tv_nsec;
}
} // namespace

SchedulerEvents::SchedulerEvents()
    : object_(nullptr, bpf_object__close), runtime_(nullptr, bpf_link__destroy), exit_(nullptr, bpf_link__destroy),
      ticks_(sysconf(_SC_CLK_TCK)) {}
SchedulerEvents::~SchedulerEvents() = default;

std::expected<void, int> SchedulerEvents::prepare() {
    if (ticks_ < 1 || ticks_ > static_cast<long>(nsPerSecond))
        return std::unexpected(EINVAL);
    object_.reset(bpf_object__open_mem(programBytes, sizeof(programBytes), nullptr));
    if (!object_)
        return std::unexpected(errno);
    if (const auto result = bpf_object__load(object_.get()); result)
        return std::unexpected(-result);
    rows_ = bpf_object__find_map_fd_by_name(object_.get(), "runtime");
    loss_ = bpf_object__find_map_fd_by_name(object_.get(), "lost");
    if (rows_ < 0 || loss_ < 0)
        return std::unexpected(EPROTO);
    return {};
}

std::expected<void, int> SchedulerEvents::attach() {
    if (runtime_ && exit_)
        return {};
    if (!object_)
        return std::unexpected(ENOTCONN);
    auto* runtime = bpf_object__find_program_by_name(object_.get(), "collectRuntime");
    auto* exit = bpf_object__find_program_by_name(object_.get(), "collectExit");
    if (!runtime || !exit)
        return std::unexpected(EPROTO);
    exit_.reset(bpf_program__attach_trace(exit));
    if (!exit_)
        return std::unexpected(errno);
    runtime_.reset(bpf_program__attach_trace(runtime));
    if (!runtime_) {
        const auto error = errno;
        exit_.reset();
        return std::unexpected(error);
    }
    return {};
}

std::expected<void, int> SchedulerEvents::quiesce() {
    if (!runtime_ && !exit_)
        return {};
    runtime_.reset();
    exit_.reset();
    // The next client gets a fresh epoch. Delete only after both writers have detached.
    RuntimeKey key;
    for (unsigned i = 0; i <= runtimeLimit; ++i) {
        if (bpf_map_get_next_key(rows_, nullptr, &key) != 0) {
            if (errno != ENOENT)
                return std::unexpected(errno);
            const std::uint32_t slot = 0;
            const std::uint64_t zero = 0;
            if (bpf_map_update_elem(loss_, &slot, &zero, BPF_ANY) != 0)
                return std::unexpected(errno);
            lastLoss_ = 0;
            return {};
        }
        if (bpf_map_delete_elem(rows_, &key) != 0)
            return std::unexpected(errno);
    }
    return std::unexpected(EOVERFLOW);
}

std::expected<SnapshotHeader, int> SchedulerEvents::sample(Request request, std::span<ProcessCounters> records) {
    if (!(request.fields & scheduler))
        return std::unexpected(EOPNOTSUPP);
    if (auto result = attach(); !result)
        return std::unexpected(result.error());
    SnapshotHeader header{.request = request, .bootBeginNs = now(CLOCK_BOOTTIME), .awakeBeginNs = now(CLOCK_MONOTONIC)};
    std::array<RuntimeKey, 128> keys;
    std::array<RuntimeValue, keys.size()> values;
    std::array<RuntimeKey, runtimeLimit> expired;
    unsigned expireCount = 0, visited = 0;
    std::uint32_t cursor{}, next{};
    while (visited < runtimeLimit) {
        std::uint32_t count = keys.size();
        const int result = bpf_map_lookup_batch(rows_, visited ? &cursor : nullptr, &next, keys.data(), values.data(),
                                                &count, nullptr);
        if (result && result != -ENOENT)
            return std::unexpected(-result);
        for (std::size_t i = 0; i < count; ++i) {
            const auto& key = keys[i];
            const auto& row = values[i];
            if (row.exitedNs && header.bootBeginNs >= row.exitedNs + 2 * nsPerSecond) {
                if (expireCount < expired.size())
                    expired[expireCount++] = key;
                continue;
            }
            if (!row.cpuNs)
                continue;
            if (header.count == records.size()) {
                ++header.omitted;
                continue;
            }
            const auto start =
                key.startedNs / nsPerSecond * ticks_ + key.startedNs % nsPerSecond * ticks_ / nsPerSecond;
            const auto group = request.fields & cgroup ? row.groupId : 0;
            records[header.count++] = {.startTicks = start,
                                       .cpuNs = row.cpuNs,
                                       .cgroupId = group,
                                       .pid = key.pid,
                                       .available = cpu | (group ? cgroup : 0u)};
        }
        visited += count;
        if (result == -ENOENT)
            break;
        if (!count) {
            ++header.omitted;
            break;
        }
        cursor = next;
    }
    for (const auto& key : std::span(expired).first(expireCount))
        if (bpf_map_delete_elem(rows_, &key) != 0 && errno != ENOENT)
            return std::unexpected(errno);
    std::uint32_t zero = 0;
    std::uint64_t lost = 0;
    if (bpf_map_lookup_elem(loss_, &zero, &lost) != 0)
        return std::unexpected(errno);
    header.omitted += static_cast<unsigned>(
        std::min<std::uint64_t>(lost - lastLoss_, std::numeric_limits<std::uint32_t>::max() - header.omitted));
    lastLoss_ = lost;
    header.bootEndNs = now(CLOCK_BOOTTIME);
    header.awakeEndNs = now(CLOCK_MONOTONIC);
    return header;
}
} // namespace procglass::collector
