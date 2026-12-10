#include "collect/linux/CollectorProtocol.hpp"

#include <algorithm>
#include <cerrno>
#include <sys/socket.h>

namespace procglass::collector {
namespace {

bool valid(const Request& request) {
    return request.identifier == magic && request.protocolVersion == version && (request.fields & cpu) &&
           !(request.fields & ~(cpu | resident | cgroup | scheduler));
}

bool valid(const SnapshotHeader& header) {
    return valid(header.request) && header.count <= recordLimit && header.bootBeginNs <= header.bootEndNs &&
           header.awakeBeginNs <= header.awakeEndNs &&
           (header.status == Status::ok || (header.status == Status::unavailable && !header.count));
}

std::expected<void, int> sendPacket(int socket, std::span<iovec> parts, std::size_t size) {
    msghdr packet{};
    packet.msg_iov = parts.data();
    packet.msg_iovlen = parts.size();
    ssize_t sent;
    do {
        sent = sendmsg(socket, &packet, MSG_NOSIGNAL | MSG_DONTWAIT);
    } while (sent < 0 && errno == EINTR);
    if (sent < 0)
        return std::unexpected(errno);
    if (static_cast<std::size_t>(sent) != size)
        return std::unexpected(EPROTO);
    return {};
}

std::expected<std::size_t, int> receivePacket(int socket, std::span<iovec> parts) {
    msghdr packet{};
    packet.msg_iov = parts.data();
    packet.msg_iovlen = parts.size();
    ssize_t received;
    do {
        received = recvmsg(socket, &packet, MSG_DONTWAIT);
    } while (received < 0 && errno == EINTR);
    if (received < 0)
        return std::unexpected(errno);
    if (!received)
        return std::unexpected(ECONNRESET);
    if (packet.msg_flags & (MSG_TRUNC | MSG_CTRUNC))
        return std::unexpected(EMSGSIZE);
    return static_cast<std::size_t>(received);
}

} // namespace

std::expected<void, int> sendRequest(int socket, const Request& request) {
    iovec part{const_cast<Request*>(&request), sizeof(request)};
    return sendPacket(socket, {&part, 1}, sizeof(request));
}

std::expected<Request, int> receiveRequest(int socket) {
    Request request;
    iovec part{&request, sizeof(request)};
    const auto size = receivePacket(socket, {&part, 1});
    if (!size)
        return std::unexpected(size.error());
    if (*size != sizeof(request) || !valid(request))
        return std::unexpected(EPROTO);
    return request;
}

std::expected<void, int> sendSnapshot(int socket, const SnapshotHeader& header,
                                      std::span<const ProcessCounters> records) {
    if (!valid(header) || header.count != records.size())
        return std::unexpected(EPROTO);
    iovec parts[]{{const_cast<SnapshotHeader*>(&header), sizeof(header)},
                  {const_cast<ProcessCounters*>(records.data()), records.size_bytes()}};
    return sendPacket(socket, parts, sizeof(header) + records.size_bytes());
}

std::expected<SnapshotHeader, int> receiveSnapshot(int socket, const Request& request,
                                                   std::span<ProcessCounters> storage) {
    storage = storage.first(std::min<std::size_t>(storage.size(), recordLimit));
    SnapshotHeader header;
    iovec parts[]{{&header, sizeof(header)}, {storage.data(), storage.size_bytes()}};
    const auto size = receivePacket(socket, parts);
    if (!size)
        return std::unexpected(size.error());
    if (*size < sizeof(header) || !valid(header) || header.request.sequence != request.sequence ||
        header.request.fields != request.fields || header.count > storage.size() ||
        *size != sizeof(header) + header.count * sizeof(ProcessCounters))
        return std::unexpected(EPROTO);
    for (const auto& record : storage.first(header.count))
        if (!record.pid || (record.available & ~request.fields))
            return std::unexpected(EPROTO);
    return header;
}

} // namespace procglass::collector
