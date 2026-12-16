#include "collect/windows/ProcessSnapshot.hpp"
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winternl.h>

#include <algorithm>
#include <bit>
#include <cstring>
#include <limits>

namespace procglass::windows::detail {
namespace {
// SystemProcessInformation on Windows x64. The SDK reserves the time fields and some
// versions also reserve the parent ID. Keep these offsets local to this reader.
struct ProcessHeader {
    std::uint32_t next, threads;
    std::byte reserved[16];
    std::uint64_t cycles;
    std::int64_t created, user, kernel;
    std::uint16_t length, maximum;
    std::uintptr_t name;
    std::int32_t priority;
    std::uintptr_t pid, parent;
    std::byte counters[48];
    std::uint64_t workingSet;
};
static_assert(sizeof(SYSTEM_PROCESS_INFORMATION) == 256 && sizeof(SYSTEM_THREAD_INFORMATION) == 80);
static_assert(offsetof(ProcessHeader, cycles) == 24);
static_assert(offsetof(ProcessHeader, created) == 32 && offsetof(ProcessHeader, parent) == 88);
static_assert(offsetof(ProcessHeader, length) == offsetof(SYSTEM_PROCESS_INFORMATION, ImageName));
static_assert(offsetof(ProcessHeader, pid) == offsetof(SYSTEM_PROCESS_INFORMATION, UniqueProcessId));
static_assert(offsetof(ProcessHeader, workingSet) == 144);
} // namespace

unsigned systemBuild() {
    using Version = LONG(WINAPI*)(OSVERSIONINFOW*);
    const auto version = reinterpret_cast<Version>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"));
    OSVERSIONINFOW info{};
    info.dwOSVersionInfoSize = sizeof(info);
    return version && version(&info) == 0 ? info.dwBuildNumber : 0;
}

std::optional<ProcessCharges> SnapshotProcess::charges(unsigned build) const {
    // Private layout, explicitly qualified by OS build and distance to the image name.
    // The five counters precede the rest of SYSTEM_PROCESS_INFORMATION_EXTENSION.
    static_assert(sizeof(DiskCharges) == 40);
    if (build != 26200 || extension.size() != 368)
        return {};
    ProcessCharges result{key, {}};
    std::memcpy(&result.total, extension.data(), sizeof(result.total));
    return result;
}

std::optional<DiskCharges> chargeDelta(const ProcessCharges& before, const ProcessCharges& after) {
    const auto& a = before.total;
    const auto& b = after.total;
    if (before.key != after.key || !before.key.pid || !before.key.started || b.read < a.read || b.written < a.written ||
        b.reads < a.reads || b.writes < a.writes || b.flushes < a.flushes)
        return {};
    return DiskCharges{b.read - a.read, b.written - a.written, b.reads - a.reads, b.writes - a.writes,
                       b.flushes - a.flushes};
}

std::optional<unsigned> decodeProcessSnapshot(std::span<const std::byte> bytes, std::span<SnapshotProcess> output) {
    constexpr auto headerBytes = sizeof(SYSTEM_PROCESS_INFORMATION), threadBytes = sizeof(SYSTEM_THREAD_INFORMATION);
    constexpr auto maxPid = std::numeric_limits<std::uint32_t>::max();
    unsigned count{};
    for (;;) {
        if (bytes.size() < headerBytes)
            return {};
        ProcessHeader h;
        std::memcpy(&h, bytes.data(), sizeof(h));
        const auto size = h.next ? h.next : bytes.size();
        if (size < headerBytes || size > bytes.size() || size % 8 || h.threads > (size - headerBytes) / threadBytes ||
            h.pid > maxPid || h.parent > maxPid || (h.pid && h.created <= 0) || h.user < 0 || h.kernel < 0)
            return {};
        const auto tail = headerBytes + threadBytes * h.threads;
        std::span<const std::byte> image, extension;
        if (h.length || h.maximum) {
            const auto offset = h.name - reinterpret_cast<std::uintptr_t>(bytes.data());
            if (h.length % 2 || h.maximum % 2 || h.length > h.maximum || offset % 2 || offset < tail || offset > size ||
                h.maximum > size - offset)
                return {};
            image = bytes.subspan(offset, h.length);
            if (h.length)
                extension = bytes.subspan(tail, offset - tail);
        }
        if (h.pid) {
            if (count < output.size())
                output[count] = {{static_cast<unsigned>(h.pid), static_cast<std::uint64_t>(h.created)},
                                 static_cast<unsigned>(h.parent),
                                 static_cast<std::uint64_t>(h.user) + static_cast<std::uint64_t>(h.kernel),
                                 h.workingSet,
                                 h.cycles,
                                 image,
                                 extension};
            ++count;
        }
        if (!h.next)
            break;
        bytes = bytes.subspan(size);
    }
    auto rows = output.first(std::min<std::size_t>(output.size(), count));
    const auto pid = [](const SnapshotProcess& row) { return row.key.pid; };
    std::ranges::sort(rows, {}, pid);
    if (!count || std::ranges::adjacent_find(rows, {}, pid) != rows.end())
        return {};
    return count;
}

std::optional<unsigned> ProcessSnapshot::read(std::span<SnapshotProcess> output) {
    using Query = decltype(&NtQuerySystemInformation);
    static const auto query =
        reinterpret_cast<Query>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformation"));
    if (!query)
        return {};
    constexpr unsigned maxBytes = 8 * 1024 * 1024;
    constexpr auto mismatch = static_cast<NTSTATUS>(0xc0000004u);
    if (buffer_.empty())
        buffer_.resize(512 * 1024);
    for (;;) {
        ULONG used{};
        const auto status = query(SystemProcessInformation, buffer_.data(), static_cast<ULONG>(buffer_.size()), &used);
        if (status == 0 && used <= buffer_.size())
            return decodeProcessSnapshot(std::span(buffer_).first(used), output);
        if (status != mismatch || used > maxBytes || buffer_.size() == maxBytes)
            return {};
        buffer_.resize(std::max(2 * buffer_.size(), std::bit_ceil(static_cast<std::size_t>(used))));
    }
}
} // namespace procglass::windows::detail
