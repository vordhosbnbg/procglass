#include "collect/linux/CollectorProtocol.hpp"

#include <array>
#include <cerrno>
#include <sys/socket.h>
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
    const auto snapshot = receiveSnapshot(client, request.sequence, storage);
    if (!snapshot || snapshot->count != recordLimit || snapshot->omitted != 17 || snapshot->unavailable != 1 ||
        snapshot->bootBeginNs != 102 || snapshot->awakeEndNs != 92 || storage.front().available ||
        storage.back().pid != recordLimit || storage.back().cpuNs != 100 + recordLimit - 1)
        return false;
    if (!sendSnapshot(server, reply, records) ||
        receiveSnapshot(client, request.sequence, std::span(storage).first(1)).error_or(0) != EMSGSIZE)
        return false;
    if (!sendSnapshot(server, reply, records) ||
        receiveSnapshot(client, request.sequence + 1, storage).error_or(0) != EPROTO)
        return false;

    auto foreign = request;
    ++foreign.protocolVersion;
    if (!sendRequest(client, foreign) || receiveRequest(server).error_or(0) != EPROTO)
        return false;
    if (send(client, &request, sizeof(request) - 1, 0) != sizeof(request) - 1 ||
        receiveRequest(server).error_or(0) != EPROTO)
        return false;
    reply.count = 0;
    reply.status = Status::unavailable;
    const auto attempted = sendSnapshot(server, reply, {});
    const auto unavailable = receiveSnapshot(client, request.sequence, storage);
    return attempted && unavailable && unavailable->status == Status::unavailable;
}

} // namespace

int main() {
    int sockets[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sockets) != 0)
        return 1;
    const bool ok = protocol(sockets[0], sockets[1]);
    close(sockets[1]);
    const bool closed = receiveSnapshot(sockets[0], 32, {}).error_or(0) == ECONNRESET;
    close(sockets[0]);
    return ok && closed ? 0 : 1;
}
