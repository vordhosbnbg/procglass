#include "collect/linux/TaskIterator.hpp"
#include "collect/linux/bpf/TaskRow.h"

#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <limits>
#include <time.h>
#include <unistd.h>

#include <bpf/bpf.h>
#include <bpf/libbpf.h>

namespace procglass::collector {
namespace {

constexpr unsigned char programBytes[]{
#include "TasksBpf.inc"
};
constexpr unsigned char residentProgramBytes[]{
#include "TasksResidentBpf.inc"
};
constexpr std::uint64_t nsPerSecond = 1000000000;
static_assert(sizeof(TaskRow) == 32);
static_assert(sizeof(ResidentTaskRow) == 40);

std::uint64_t now(clockid_t clock) {
    timespec stamp{};
    clock_gettime(clock, &stamp);
    return stamp.tv_sec * nsPerSecond + stamp.tv_nsec;
}

struct Iteration {
    int fd;
    ~Iteration() {
        close(fd);
    }
};

} // namespace

TaskIterator::TaskIterator()
    : object_(nullptr, bpf_object__close), link_(nullptr, bpf_link__destroy), ticks_(sysconf(_SC_CLK_TCK)),
      pageSize_(sysconf(_SC_PAGESIZE)) {}
TaskIterator::~TaskIterator() = default;

std::expected<void, int> TaskIterator::attach() {
    if (ticks_ < 1 || ticks_ > static_cast<long>(nsPerSecond))
        return std::unexpected(EINVAL);
    if (link_)
        return {};
    const auto load = [&](std::span<const unsigned char> bytes) -> std::expected<void, int> {
        object_.reset(bpf_object__open_mem(bytes.data(), bytes.size(), nullptr));
        if (!object_)
            return std::unexpected(errno);
        auto* program = bpf_object__find_program_by_name(object_.get(), "sampleTasks");
        if (!program)
            return std::unexpected(EPROTO);
        if (const int result = bpf_object__load(object_.get()); result)
            return std::unexpected(-result);
        configuration_ = bpf_object__find_map_fd_by_name(object_.get(), ".bss");
        if (configuration_ < 0)
            return std::unexpected(-configuration_);
        link_.reset(bpf_program__attach_iter(program, nullptr));
        if (!link_)
            return std::unexpected(errno);
        return {};
    };
    if (pageSize_ > 0) {
        const auto result = load(residentProgramBytes);
        if (result) {
            residentSupported_ = true;
            return {};
        }
        std::fprintf(stderr, "procglass-collector: BPF RSS unavailable, loading the base iterator: %s\n",
                     std::strerror(result.error()));
    }
    return load(programBytes);
}

std::expected<SnapshotHeader, int> TaskIterator::sample(Request request, std::span<ProcessCounters> records) {
    if (!link_)
        return std::unexpected(ENOTCONN);
    if (request.fields & scheduler)
        return std::unexpected(EOPNOTSUPP);
    const bool includeResident = residentSupported_ && (request.fields & resident);
    const std::uint32_t sampleFields =
        ((request.fields & cgroup) ? taskCgroup : 0u) | (includeResident ? taskResident : 0u);
    if (sampleFields != sampleFields_) {
        // The helper serves one snapshot at a time. Consecutive requests for the same fields need no map update.
        const std::uint32_t key = 0;
        if (const int result = bpf_map_update_elem(configuration_, &key, &sampleFields, BPF_ANY); result)
            return std::unexpected(-result);
        sampleFields_ = sampleFields;
    }
    SnapshotHeader header{.request = request, .bootBeginNs = now(CLOCK_BOOTTIME), .awakeBeginNs = now(CLOCK_MONOTONIC)};
    Iteration stream{bpf_iter_create(bpf_link__fd(link_.get()))};
    if (stream.fd < 0)
        return std::unexpected(errno);
    // read() may end inside a record. Retain the suffix for the next chunk.
    const auto rowSize = includeResident ? sizeof(ResidentTaskRow) : sizeof(TaskRow);
    std::array<unsigned char, 4096 + sizeof(ResidentTaskRow)> chunk;
    std::size_t tail = 0;
    bool full = false;
    while (!full) {
        const auto bytes = read(stream.fd, chunk.data() + tail, 4096);
        if (bytes < 0) {
            if (errno == EINTR)
                continue;
            return std::unexpected(errno);
        }
        if (!bytes) {
            if (tail)
                return std::unexpected(EPROTO);
            break;
        }
        const auto used = tail + bytes;
        std::size_t offset = 0;
        for (; offset + rowSize <= used; offset += rowSize) {
            if (header.count == records.size()) {
                // The caller knows at least one record was omitted. Stop reading at the transport bound.
                header.omitted = 1;
                full = true;
                break;
            }
            TaskRow row;
            std::memcpy(&row, chunk.data() + offset, sizeof(row));
            if (!row.pid || row.cpuAvailable > 1)
                return std::unexpected(EPROTO);
            auto& record = records[header.count++];
            const auto start =
                row.startedNs / nsPerSecond * ticks_ + row.startedNs % nsPerSecond * ticks_ / nsPerSecond;
            record = {.startTicks = start,
                      .cpuNs = row.cpuNs,
                      .cgroupId = row.cgroupId,
                      .pid = row.pid,
                      .available = (row.cpuAvailable ? cpu : 0u) | (row.cgroupId ? cgroup : 0u)};
            if (includeResident) {
                std::uint64_t pages;
                std::memcpy(&pages, chunk.data() + offset + sizeof(row), sizeof(pages));
                if (pages != noResidentPages && pages <= std::numeric_limits<std::uint64_t>::max() / pageSize_) {
                    record.residentBytes = pages * pageSize_;
                    record.available |= resident;
                }
            }
            header.unavailable += !row.cpuAvailable;
        }
        if (!full) {
            tail = used - offset;
            std::memmove(chunk.data(), chunk.data() + offset, tail);
        }
    }
    header.bootEndNs = now(CLOCK_BOOTTIME);
    header.awakeEndNs = now(CLOCK_MONOTONIC);
    return header;
}

} // namespace procglass::collector
