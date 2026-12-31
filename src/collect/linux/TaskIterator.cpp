#include "collect/linux/TaskIterator.hpp"
#include "collect/linux/DrmClients.hpp"
#include "collect/linux/bpf/TaskRow.h"

#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <limits>
#include <sys/socket.h>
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
constexpr unsigned char batchProgramBytes[]{
#include "TasksBatchBpf.inc"
};
constexpr std::uint64_t nsPerSecond = 1000000000;
static_assert(batchLimit == recordLimit);
static_assert(sizeof(TaskRow) == 32);
static_assert(sizeof(ResidentTaskRow) == 48);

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

DrmIterator::DrmIterator() : link_(nullptr, bpf_link__destroy) {
    constexpr static unsigned char program[]{
#include "DrmFilesBpf.inc"
    };
    std::unique_ptr<bpf_object, decltype(&bpf_object__close)> object(
        bpf_object__open_mem(program, sizeof(program), nullptr), bpf_object__close);
    if (object && !bpf_object__load(object.get()))
        if (auto* files = bpf_object__find_program_by_name(object.get(), "drmFiles"))
            link_.reset(bpf_program__attach_iter(files, nullptr));
}

void DrmIterator::mark(int client, std::span<ProcessCounters> tasks) {
    ucred peer{};
    socklen_t size = sizeof(peer);
    if (!link_ || getsockopt(client, SOL_SOCKET, SO_PEERCRED, &peer, &size) || size != sizeof(peer) || !peer.uid)
        return;
    Iteration stream{bpf_iter_create(bpf_link__fd(link_.get()))};
    if (stream.fd < 0)
        return;
    std::array<DrmRow, recordLimit + 1> rows;
    const auto bytes = read(stream.fd, rows.data(), sizeof(rows));
    if (bytes > 0 && bytes % sizeof(DrmRow) == 0)
        markDrmClients(std::span(rows).first(bytes / sizeof(DrmRow)), peer.uid, tasks);
}

TaskIterator::TaskIterator()
    : object_(nullptr, bpf_object__close), link_(nullptr, bpf_link__destroy), ticks_(sysconf(_SC_CLK_TCK)),
      pageSize_(sysconf(_SC_PAGESIZE)) {}
TaskIterator::~TaskIterator() = default;

std::expected<void, int> TaskIterator::attach() {
    if (ticks_ < 1 || ticks_ > static_cast<long>(nsPerSecond))
        return std::unexpected(EINVAL);
    if (link_)
        return {};
    const auto load = [&](std::span<const unsigned char> bytes, bool batch = false) -> std::expected<void, int> {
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
        // One trigger per snapshot. Only the streaming fallback needs unfiltered iter/task.
        union bpf_iter_link_info target{};
        target.task.tid = getpid();
        bpf_iter_attach_opts options{};
        options.sz = sizeof(options);
        options.link_info = &target;
        options.link_info_len = sizeof(target);
        link_.reset(bpf_program__attach_iter(program, batch ? &options : nullptr));
        if (!link_)
            return std::unexpected(errno);
        return {};
    };
    if (pageSize_ > 0) {
        // libbpf remaps the initial BSS image onto the live map on load. The object
        // owns that mapping for the lifetime of the link. Fall back on older kernels.
        if (load(batchProgramBytes, true)) {
            std::size_t size{};
            auto* data = bpf_object__find_map_by_name(object_.get(), ".bss");
            auto* mapped = data && (bpf_map__map_flags(data) & BPF_F_MMAPABLE)
                               ? static_cast<TaskBatch*>(bpf_map__initial_value(data, &size))
                               : nullptr;
            if (mapped && size == sizeof(TaskBatch)) {
                batch_ = mapped;
                residentSupported_ = true;
                return {};
            }
            link_.reset();
        }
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
    if (batch_) {
        // The helper serves one snapshot at a time. An absent trigger must never replay old rows.
        batch_->fields = sampleFields;
        batch_->count = UINT32_MAX;
    } else if (sampleFields != sampleFields_) {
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
    const auto append = [&](const ResidentTaskRow& result) {
        const auto& row = result.task;
        if (!row.pid || row.cpuAvailable > 1)
            return false;
        auto& record = records[header.count++];
        const auto start = row.startedNs / nsPerSecond * ticks_ + row.startedNs % nsPerSecond * ticks_ / nsPerSecond;
        record = {.startTicks = start,
                  .cpuNs = row.cpuNs,
                  .cgroupId = row.cgroupId,
                  .pid = row.pid,
                  .available = (row.cpuAvailable ? cpu : 0u) | (row.cgroupId ? cgroup : 0u)};
        if (includeResident) {
            if (result.swapPages != noResidentPages &&
                result.swapPages <= std::numeric_limits<std::uint64_t>::max() / pageSize_) {
                record.swapBytes = result.swapPages * pageSize_;
                record.swapAvailable = 1;
            }
            const auto pages = result.residentPages;
            if (pages != noResidentPages && pages <= std::numeric_limits<std::uint64_t>::max() / pageSize_) {
                record.residentBytes = pages * pageSize_;
                record.available |= resident;
            }
        }
        header.unavailable += !row.cpuAvailable;
        return true;
    };
    if (batch_) {
        // read() runs the program synchronously. All output is in the shared map.
        char unused;
        ssize_t bytes;
        do {
            bytes = read(stream.fd, &unused, 1);
        } while (bytes < 0 && errno == EINTR);
        if (bytes < 0)
            return std::unexpected(errno);
        if (bytes || batch_->count > batchLimit + 1)
            return std::unexpected(EPROTO);
        for (unsigned i = 0; i < batch_->count; ++i) {
            if (i == records.size() || i == batchLimit) {
                header.omitted = 1;
                break;
            }
            if (!append(batch_->rows[i]))
                return std::unexpected(EPROTO);
        }
    } else {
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
                ResidentTaskRow result{};
                std::memcpy(&result, chunk.data() + offset, rowSize);
                if (!append(result))
                    return std::unexpected(EPROTO);
            }
            if (!full) {
                tail = used - offset;
                std::memmove(chunk.data(), chunk.data() + offset, tail);
            }
        }
    }
    header.bootEndNs = now(CLOCK_BOOTTIME);
    header.awakeEndNs = now(CLOCK_MONOTONIC);
    return header;
}

} // namespace procglass::collector
