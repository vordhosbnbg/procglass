#include "collect/linux/CollectorProtocol.hpp"
#include "collect/linux/CollectorClient.hpp"
#include "collect/linux/DrmClients.hpp"

#include <array>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace {
using namespace procglass::collector;

bool protocol(int client, int server) {
    if (receiveRequest(server).error_or(0) != EAGAIN)
        return false;
    const Request request{.sequence = 32};
    if (!sendRequest(client, request))
        return false;
    const auto received = receiveRequest(server);
    if (!received || received->sequence != request.sequence)
        return false;

    std::array<ProcessCounters, recordLimit> records{}, storage{};
    for (unsigned i = 0; i < records.size(); ++i)
        records[i] = {.startTicks = 22, .cpuNs = 100 + i, .pid = 1 + i, .available = i ? cpu : 0u};
    SnapshotHeader reply{.request = *received,
                         .bootBeginNs = 102,
                         .bootEndNs = 104,
                         .awakeBeginNs = 90,
                         .awakeEndNs = 92,
                         .count = recordLimit,
                         .omitted = 17,
                         .unavailable = 1};
    if (!sendSnapshot(server, reply, records))
        return false;
    const auto snapshot = receiveSnapshot(client, request, storage);
    if (!snapshot || snapshot->count != recordLimit || snapshot->omitted != 17 || snapshot->unavailable != 1 ||
        snapshot->bootBeginNs != 102 || snapshot->awakeEndNs != 92 || storage.front().available ||
        storage.back().pid != recordLimit || storage.back().cpuNs != 100 + recordLimit - 1)
        return false;
    if (!sendSnapshot(server, reply, records) ||
        receiveSnapshot(client, request, std::span(storage).first(1)).error_or(0) != EMSGSIZE)
        return false;
    if (!sendSnapshot(server, reply, records) ||
        receiveSnapshot(client, Request{.sequence = request.sequence + 1}, storage).error_or(0) != EPROTO)
        return false;
    if (!sendSnapshot(server, reply, records) ||
        receiveSnapshot(client, Request{.fields = cpu | cgroup, .sequence = request.sequence}, storage).error_or(0) !=
            EPROTO)
        return false;

    auto foreign = request;
    ++foreign.protocolVersion;
    if (!sendRequest(client, foreign) || receiveRequest(server).error_or(0) != EPROTO)
        return false;
    records[0].swapAvailable = 1;
    if (!sendSnapshot(server, reply, records) || receiveSnapshot(client, request, storage).error_or(0) != EPROTO)
        return false;
    records[0].swapAvailable = 0;
    if (!sendRequest(client, Request{.fields = cgroup}) || receiveRequest(server).error_or(0) != EPROTO ||
        !sendRequest(client, Request{.fields = cpu | Field::storage}) || receiveRequest(server).error_or(0) != EPROTO)
        return false;
    if (send(client, &request, sizeof(request) - 1, 0) != sizeof(request) - 1 ||
        receiveRequest(server).error_or(0) != EPROTO)
        return false;
    reply.count = 0;
    reply.status = Status::unavailable;
    const auto attempted = sendSnapshot(server, reply, {});
    const auto unavailable = receiveSnapshot(client, request, storage);
    return attempted && unavailable && unavailable->status == Status::unavailable;
}

bool ioExtension(int client, int server) {
    const Request request{.fields = cpu | deviceIo, .sequence = 44};
    SnapshotHeader reply{.request = request, .count = recordLimit};
    std::array<ProcessCounters, recordLimit> records{};
    for (auto& row : records)
        row.pid = 1;
    IoBatch io{.count = IoBatch::limit, .sources = block | network, .blockLoss = 7, .records = {}};
    for (auto& row : io.records)
        row = {42, 3, 10, 55, 22, 1, block};
    io.records.back().source = network;
    IoBatch received{};
    if (!sendRequest(client, request) || !receiveRequest(server) || !sendSnapshot(server, reply, records, &io) ||
        !receiveSnapshot(client, request, records, &received) || received.count != io.count ||
        received.blockLoss != 7 || received.records.back().source != network || received.records[0].input != 55)
        return false;
    reply.count = 0;
    io.count = 0;
    if (!sendSnapshot(server, reply, {}, &io) || !receiveSnapshot(client, request, records, &received) ||
        received.count)
        return false;
    io.count = 1;
    io.sources = network;
    if (sendSnapshot(server, reply, {}, &io) || sendSnapshot(server, reply, {}) ||
        sendRequest(client, {.fields = cpu | deviceIo | scheduler}).error_or(0) ||
        receiveRequest(server).error_or(0) != EPROTO)
        return false;
    // A reply advertising the extension cannot omit it or trust a forged row count.
    if (send(server, &reply, sizeof(reply), 0) != sizeof(reply) ||
        receiveSnapshot(client, request, records, &received).error_or(0) != EPROTO)
        return false;
    struct {
        SnapshotHeader header;
        std::uint32_t fields[4];
    } truncated{reply, {IoBatch::limit + 1, block, 0, 0}};
    return send(server, &truncated, sizeof(truncated), 0) == sizeof(truncated) &&
           receiveSnapshot(client, request, records, &received).error_or(0) == EPROTO;
}

bool drmCandidates(int client, int server) {
    constexpr unsigned owner = 1000;
    std::array<ProcessCounters, 3> tasks{{{.pid = 8, .available = cpu}, {.pid = 3}, {.pid = 11}}};
    const auto marked = [&] { return (tasks[0].available | tasks[1].available | tasks[2].available) & drmClient; };
    // Empty, truncated, over budget, missing a process, wrong UID or root all leave the full scan intact.
    DrmRow truncated[]{{8, owner}};
    DrmRow overflow[]{{3, owner}, {UINT32_MAX, 0}, {}};
    DrmRow changed[]{{8, owner}, {4, owner}, {}};
    DrmRow foreign[]{{11, 1001}, {3, 0}, {}};
    markDrmClients({}, owner, tasks);
    markDrmClients(truncated, owner, tasks);
    markDrmClients(overflow, owner, tasks);
    markDrmClients(changed, owner, tasks);
    markDrmClients(foreign, owner, tasks);
    markDrmClients(foreign, 0, tasks);
    if (marked() || tasks[0].available != cpu)
        return false;
    DrmRow clients[]{{11, owner}, {3, 1001}, {8, owner}, {11, owner}, {}};
    markDrmClients(clients, owner, tasks);
    const Request request{.fields = cpu | drmClient, .sequence = 123};
    const SnapshotHeader reply{.request = request, .count = 3};
    std::array<ProcessCounters, 3> storage{};
    if (!sendRequest(client, request) || !receiveRequest(server) || !sendSnapshot(server, reply, tasks) ||
        !receiveSnapshot(client, request, storage) || storage[0].available != (cpu | drmClient) ||
        storage[1].available || storage[2].available != drmClient)
        return false;
    return sendRequest(client, {.fields = cpu | scheduler | drmClient}) &&
           receiveRequest(server).error_or(0) == EPROTO && sendSnapshot(server, {.request = {}, .count = 3}, tasks) &&
           receiveSnapshot(client, {}, storage).error_or(0) == EPROTO;
}

bool intelExtension(int client, int server) {
    using procglass::IntelSample;
    for (auto fields : std::array<unsigned, 4>{cpu | intelGpu | keepIntelGpu, cpu | scheduler | intelGpu,
                                               cpu | scheduler | keepIntelGpu, unsigned(intelGpu)})
        if (!sendRequest(client, {.fields = static_cast<std::uint16_t>(fields)}) ||
            receiveRequest(server).error_or(0) != EPROTO)
            return false;
    const Request request{.fields = cpu | intelGpu | deviceIo, .sequence = 51};
    SnapshotHeader reply{.request = request, .count = 1};
    ProcessCounters row{.cpuNs = 17, .pid = 25, .available = cpu};
    IoBatch io{.count = 1, .sources = block, .records = {}};
    io.records[0] = {1, 2, 3, 4, 5, 25, block};
    IntelSample gpu{.bootNs = 1000000, .awakeNs = 500000, .joulesPerTick = .5, .opened = 33, .measured = 32};
    gpu.counters.back() = {12, 1000000, 900000};
    IntelSample received;
    if (!sendRequest(client, request) || !receiveRequest(server) || sendSnapshot(server, reply, {&row, 1}, &io) ||
        !sendSnapshot(server, reply, {&row, 1}, &io, &gpu) ||
        receiveSnapshot(client, request, {&row, 1}, &io).error_or(0) != EINVAL ||
        !receiveSnapshot(client, request, {&row, 1}, &io, &received) || received.bootNs != gpu.bootNs ||
        received.measured != 32 || received.counters.back().value != 12 || row.cpuNs != 17 || io.records[0].output != 5)
        return false;
    reply.request.fields = cpu | intelGpu;
    reply.count = 0;
    struct Packet {
        SnapshotHeader header;
        IntelSample intel;
    } packet{reply, gpu};
    const auto rejected = [&](std::size_t length) {
        return send(server, &packet, length, 0) == static_cast<ssize_t>(length) &&
               receiveSnapshot(client, reply.request, {}, nullptr, &received).error_or(0) == EPROTO;
    };
    if (!rejected(sizeof(packet) - 1))
        return false;
    packet.intel.measured |= 2;
    if (!rejected(sizeof(packet)))
        return false;
    packet.intel = gpu;
    packet.intel.joulesPerTick = 0;
    if (!rejected(sizeof(packet)))
        return false;
    gpu = {};
    if (!sendSnapshot(server, reply, {}, nullptr, &gpu) ||
        !receiveSnapshot(client, reply.request, {}, nullptr, &received) || received.opened)
        return false;
    reply.request.fields = cpu | keepIntelGpu;
    return !sendSnapshot(server, reply, {}, nullptr, &gpu) && sendSnapshot(server, reply, {}) &&
           receiveSnapshot(client, reply.request, {});
}

bool clientRoundTrip() {
    char directory[] = "/tmp/procglass-client-XXXXXX";
    if (!mkdtemp(directory))
        return false;
    sockaddr_un address{.sun_family = AF_UNIX, .sun_path = {}};
    std::snprintf(address.sun_path, sizeof(address.sun_path), "%s/socket", directory);
    const int listenFd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    const auto run = [&] {
        Client client(address.sun_path);
        if (!client.request(cpu | cgroup | resident) || client.pendingFd() < 0 ||
            client.request().error_or(0) != EBUSY || client.receive({}).error_or(0) != EAGAIN)
            return false;
        const int server = accept4(listenFd, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
        if (server < 0)
            return false;
        const auto request = receiveRequest(server);
        const ProcessCounters row{.residentBytes = 8192, .cgroupId = 40, .pid = 25, .available = cgroup | resident};
        const auto sent = request && request->fields == (cpu | cgroup | resident) &&
                          sendSnapshot(server, SnapshotHeader{.request = *request, .count = 1}, {&row, 1});
        close(server);
        ProcessCounters received{};
        const auto reply = client.receive({&received, 1});
        return sent && reply && reply->count == 1 && received.cgroupId == 40 && received.residentBytes == 8192 &&
               !received.swapAvailable && received.available == (cgroup | resident) && client.pendingFd() < 0;
    };
    const bool ok = listenFd >= 0 &&
                    bind(listenFd, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0 &&
                    listen(listenFd, 1) == 0 && run();
    close(listenFd);
    unlink(address.sun_path);
    rmdir(directory);
    return ok;
}

} // namespace

int main() {
    int sockets[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sockets) != 0)
        return 1;
    const bool ok = protocol(sockets[0], sockets[1]) && ioExtension(sockets[0], sockets[1]) &&
                    intelExtension(sockets[0], sockets[1]) && drmCandidates(sockets[0], sockets[1]);
    close(sockets[1]);
    const bool closed = receiveSnapshot(sockets[0], Request{.sequence = 32}, {}).error_or(0) == ECONNRESET;
    close(sockets[0]);
    return ok && closed && clientRoundTrip() ? 0 : 1;
}
