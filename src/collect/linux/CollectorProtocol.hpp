#pragma once

#include <cstdint>
#include <expected>
#include <span>

namespace procglass::collector {

inline constexpr char systemSocket[] = "/run/procglass/collector.sock";
inline constexpr char developmentSocket[] = "/run/procglass-dev/collector.sock";
inline constexpr char schedulerSocket[] = "/run/procglass-dev/scheduler.sock";
inline constexpr std::uint32_t magic = 0x50474331;
inline constexpr std::uint16_t version = 1;
inline constexpr unsigned recordLimit = 2048;

enum class Status : std::uint32_t { ok, unavailable };

enum Field : std::uint32_t { cpu = 1, resident = 2, storage = 4, cgroup = 8, scheduler = 16 };

// Host-local Unix socket ABI. These fixed-width layouts have no implicit padding.
struct Request {
    std::uint32_t identifier{magic};
    std::uint16_t protocolVersion{version};
    // The original CPU-only request used the same wire value, 1.
    std::uint16_t fields{cpu};
    std::uint64_t sequence{};
};

struct ProcessCounters {
    std::uint64_t startTicks{}, cpuNs{}, residentBytes{}, readBytes{}, writtenBytes{}, cgroupId{};
    std::uint32_t pid{}, available{};
};

struct SnapshotHeader {
    Request request;
    std::uint64_t bootBeginNs{}, bootEndNs{}, awakeBeginNs{}, awakeEndNs{};
    std::uint32_t count{}, omitted{}, unavailable{};
    Status status{Status::ok};
};

static_assert(sizeof(Request) == 16);
static_assert(sizeof(ProcessCounters) == 56);
static_assert(sizeof(SnapshotHeader) == 64);

[[nodiscard]] std::expected<void, int> sendRequest(int socket, const Request& request);
[[nodiscard]] std::expected<Request, int> receiveRequest(int socket);
[[nodiscard]] std::expected<void, int> sendSnapshot(int socket, const SnapshotHeader& header,
                                                    std::span<const ProcessCounters> records);
[[nodiscard]] std::expected<SnapshotHeader, int> receiveSnapshot(int socket, const Request& request,
                                                                 std::span<ProcessCounters> storage);

} // namespace procglass::collector
