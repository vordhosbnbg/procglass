#include "collect/linux/CollectorClient.hpp"

#include <cerrno>
#include <cstring>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace procglass::collector {

Client::~Client() {
    disconnect();
}

void Client::disconnect() {
    if (socket_ >= 0)
        close(socket_);
    socket_ = -1;
    pending_ = false;
}

std::expected<void, int> Client::connect(std::string_view path) {
    sockaddr_un address{.sun_family = AF_UNIX, .sun_path = {}};
    if (path.empty() || path.size() >= sizeof(address.sun_path))
        return std::unexpected(EINVAL);
    std::memcpy(address.sun_path, path.data(), path.size());
    socket_ = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (socket_ < 0)
        return std::unexpected(errno);
    if (::connect(socket_, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) < 0) {
        const auto error = errno;
        disconnect();
        return std::unexpected(error);
    }
    return {};
}

std::expected<void, int> Client::request(std::uint16_t fields) {
    if (pending_)
        return std::unexpected(EBUSY);
    if (socket_ < 0) {
        if (const auto primary = connect(path_); !primary) {
            if (alternate_.empty())
                return primary;
            if (const auto alternate = connect(alternate_); !alternate)
                return alternate.error() == ENOENT ? primary : alternate;
        }
    }
    request_.fields = fields;
    ++request_.sequence;
    const auto sent = sendRequest(socket_, request_);
    if (sent)
        pending_ = true;
    else
        disconnect();
    return sent;
}

std::expected<SnapshotHeader, int> Client::receive(std::span<ProcessCounters> records, IoBatch* io,
                                                   IntelSample* intel) {
    if (!pending_)
        return std::unexpected(ENOTCONN);
    auto result = receiveSnapshot(socket_, request_, records, io, intel);
    if (result)
        pending_ = false;
    else if (result.error() != EAGAIN && result.error() != EWOULDBLOCK)
        disconnect();
    return result;
}

} // namespace procglass::collector
