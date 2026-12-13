#include "collect/linux/CollectorProtocol.hpp"

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <sys/socket.h>

namespace procglass::collector {
namespace {

bool valid(const Request& request) {
    return request.identifier == magic && request.protocolVersion == version && (request.fields & cpu) &&
           !(request.fields & ~(cpu | resident | cgroup | scheduler | deviceIo)) &&
           !((request.fields & scheduler) && (request.fields & deviceIo));
}

std::size_t ioBytes(const IoBatch& batch) {
    return offsetof(IoBatch, records) + batch.count * sizeof(IoRecord);
}

bool valid(const IoBatch& batch) {
    if (batch.count > batch.records.size() || (batch.sources & ~(block | network)))
        return false;
    for (const auto& row : std::span(batch.records).first(batch.count))
        if (!row.pid || !row.identity || !row.generation || (row.source != block && row.source != network) ||
            !(batch.sources & row.source))
            return false;
    return true;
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
                                      std::span<const ProcessCounters> records, const IoBatch* io) {
    if (!valid(header) || header.count != records.size() || bool(header.request.fields & deviceIo) != bool(io) ||
        (io && !valid(*io)))
        return std::unexpected(EPROTO);
    iovec parts[]{{const_cast<SnapshotHeader*>(&header), sizeof(header)},
                  {const_cast<ProcessCounters*>(records.data()), records.size_bytes()},
                  {const_cast<IoBatch*>(io), io ? ioBytes(*io) : 0}};
    return sendPacket(socket, parts, sizeof(header) + records.size_bytes() + parts[2].iov_len);
}

std::expected<SnapshotHeader, int> receiveSnapshot(int socket, const Request& request,
                                                   std::span<ProcessCounters> storage, IoBatch* io) {
    storage = storage.first(std::min<std::size_t>(storage.size(), recordLimit));
    SnapshotHeader header;
    // Peek the variable-length process prefix to scatter the extension directly into reusable storage.
    if (request.fields & deviceIo) {
        if (!io)
            return std::unexpected(EINVAL);
        ssize_t n;
        do {
            n = recv(socket, &header, sizeof(header), MSG_PEEK | MSG_DONTWAIT);
        } while (n < 0 && errno == EINTR);
        if (n <= 0)
            return std::unexpected(n ? errno : ECONNRESET);
        if (n != sizeof(header) || header.count > storage.size())
            return std::unexpected(EPROTO);
        storage = storage.first(header.count);
    } else {
        io = nullptr;
    }
    iovec parts[]{{&header, sizeof(header)}, {storage.data(), storage.size_bytes()}, {io, io ? sizeof(*io) : 0}};
    const auto size = receivePacket(socket, parts);
    if (!size)
        return std::unexpected(size.error());
    if (*size < sizeof(header) || !valid(header) || header.request.sequence != request.sequence ||
        header.request.fields != request.fields || header.count > storage.size() ||
        (io &&
         (header.count != storage.size() ||
          *size < sizeof(header) + storage.size_bytes() + offsetof(IoBatch, records) || io->count > IoBatch::limit)) ||
        *size != sizeof(header) + header.count * sizeof(ProcessCounters) + (io ? ioBytes(*io) : 0) ||
        (io && !valid(*io)))
        return std::unexpected(EPROTO);
    for (const auto& record : storage.first(header.count))
        if (!record.pid || (record.available & ~request.fields))
            return std::unexpected(EPROTO);
    return header;
}

} // namespace procglass::collector
