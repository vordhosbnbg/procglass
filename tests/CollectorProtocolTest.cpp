#include "collect/linux/CollectorProtocol.hpp"
#include "collect/linux/CollectorClient.hpp"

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

bool clientRoundTrip() {
    char directory[] = "/tmp/procglass-client-XXXXXX";
    if (!mkdtemp(directory))
        return false;
    sockaddr_un address{.sun_family = AF_UNIX, .sun_path = {}};
    std::snprintf(address.sun_path, sizeof(address.sun_path), "%s/socket", directory);
    const int listenFd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    const auto run = [&] {
        Client client(address.sun_path);
        if (!client.request() || client.pendingFd() < 0 || client.request().error_or(0) != EBUSY ||
            client.receive({}).error_or(0) != EAGAIN)
            return false;
        const int server = accept4(listenFd, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
        if (server < 0)
            return false;
        const auto request = receiveRequest(server);
        const auto sent = request && sendSnapshot(server, SnapshotHeader{.request = *request}, {});
        close(server);
        const auto reply = client.receive({});
        return sent && reply && !reply->count && client.pendingFd() < 0;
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
    const bool ok = protocol(sockets[0], sockets[1]);
    close(sockets[1]);
    const bool closed = receiveSnapshot(sockets[0], 32, {}).error_or(0) == ECONNRESET;
    close(sockets[0]);
    return ok && closed && clientRoundTrip() ? 0 : 1;
}
