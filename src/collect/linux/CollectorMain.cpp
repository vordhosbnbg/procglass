#include "collect/linux/CollectorProtocol.hpp"
#include "collect/linux/TaskIterator.hpp"

#include <array>
#include <cerrno>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <string_view>
#include <sys/file.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <utility>

namespace procglass::collector {
namespace {

class File {
  public:
    File() = default;
    explicit File(int fd) : fd_(fd) {}
    File(File&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}
    File& operator=(File&& other) noexcept {
        reset();
        fd_ = std::exchange(other.fd_, -1);
        return *this;
    }
    ~File() {
        reset();
    }
    void reset() {
        if (fd_ >= 0)
            close(std::exchange(fd_, -1));
    }
    int get() const {
        return fd_;
    }
    explicit operator bool() const {
        return fd_ >= 0;
    }

  private:
    int fd_{-1};
};

int report(const char* operation, int error) {
    std::fprintf(stderr, "procglass-collector: %s: %s\n", operation, std::strerror(error));
    return 1;
}

struct DevSocket {
    File directory, lock, listener;
    bool bound{};
    ~DevSocket() {
        if (bound)
            unlinkat(directory.get(), "collector.sock", 0);
    }

    std::expected<void, int> open(uid_t uid) {
        if (geteuid() != 0)
            return std::unexpected(EPERM);
        if (mkdir("/run/procglass-dev", 0755) < 0 && errno != EEXIST)
            return std::unexpected(errno);
        directory = File{::open("/run/procglass-dev", O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW)};
        struct stat st{};
        if (!directory || fstat(directory.get(), &st) < 0)
            return std::unexpected(errno);
        if (st.st_uid != 0 || (st.st_mode & (S_IWGRP | S_IWOTH)))
            return std::unexpected(EPERM);
        lock = File{openat(directory.get(), "collector.lock", O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600)};
        if (!lock || flock(lock.get(), LOCK_EX | LOCK_NB) < 0)
            return std::unexpected(errno);
        if (fstatat(directory.get(), "collector.sock", &st, AT_SYMLINK_NOFOLLOW) == 0) {
            if (!S_ISSOCK(st.st_mode))
                return std::unexpected(EEXIST);
            if (unlinkat(directory.get(), "collector.sock", 0) < 0)
                return std::unexpected(errno);
        } else if (errno != ENOENT) {
            return std::unexpected(errno);
        }

        listener = File{socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0)};
        if (!listener)
            return std::unexpected(errno);
        sockaddr_un address{.sun_family = AF_UNIX, .sun_path = {}};
        static_assert(sizeof(developmentSocket) <= sizeof(address.sun_path));
        std::memcpy(address.sun_path, developmentSocket, sizeof(developmentSocket));
        const auto mask = umask(0077);
        const int result = bind(listener.get(), reinterpret_cast<const sockaddr*>(&address), sizeof(address));
        const int bindError = errno;
        umask(mask);
        if (result < 0)
            return std::unexpected(bindError);
        bound = true;
        if (fchownat(directory.get(), "collector.sock", uid, -1, AT_SYMLINK_NOFOLLOW) < 0 ||
            fchmodat(directory.get(), "collector.sock", 0600, 0) < 0 || listen(listener.get(), 8) < 0)
            return std::unexpected(errno);
        return {};
    }
};

bool authorized(int client, uid_t uid) {
    ucred peer{};
    socklen_t size = sizeof(peer);
    return getsockopt(client, SOL_SOCKET, SO_PEERCRED, &peer, &size) == 0 && size == sizeof(peer) && peer.uid == uid;
}

int serve(int listener, uid_t uid, const TaskIterator& iterator, int signals) {
    std::array<ProcessCounters, recordLimit> records{};
    std::array<File, 8> clients;
    for (;;) {
        std::array<pollfd, clients.size() + 2> pollItems{};
        pollItems[0] = {signals, POLLIN, 0};
        pollItems[1] = {listener, POLLIN, 0};
        for (std::size_t i = 0; i < clients.size(); ++i)
            pollItems[i + 2] = {clients[i].get(), POLLIN, 0};
        if (poll(pollItems.data(), pollItems.size(), -1) < 0) {
            if (errno == EINTR)
                continue;
            return report("wait for a request", errno);
        }
        if (pollItems[0].revents)
            return 0;
        if (pollItems[1].revents & (POLLERR | POLLHUP | POLLNVAL))
            return report("listen for clients", EIO);
        for (std::size_t i = 0; i < clients.size(); ++i) {
            const auto events = pollItems[i + 2].revents;
            auto& client = clients[i];
            if (events & (POLLHUP | POLLERR | POLLNVAL)) {
                client.reset();
            } else if (events & POLLIN) {
                const auto request = receiveRequest(client.get());
                if (!request) {
                    if (request.error() != EAGAIN)
                        client.reset();
                    continue;
                }
                const auto result = iterator.sample(*request, records);
                if (!result)
                    report("sample the task iterator", result.error());
                const auto reply = result.value_or(SnapshotHeader{.request = *request, .status = Status::unavailable});
                if (!sendSnapshot(client.get(), reply, std::span(records).first(reply.count)))
                    client.reset();
            }
        }
        if (pollItems[1].revents & POLLIN) {
            File client{accept4(listener, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK)};
            if (client && authorized(client.get(), uid))
                for (auto& slot : clients)
                    if (!slot) {
                        slot = std::move(client);
                        break;
                    }
        }
    }
}

} // namespace
} // namespace procglass::collector

int main(int argc, char** argv) {
    using namespace procglass::collector;
    if (argc == 2 && std::string_view(argv[1]) == "--version") {
        std::puts("ProcGlass collector " PROCGLASS_VERSION);
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--check") {
        TaskIterator iterator;
        if (auto result = iterator.attach(); !result)
            return report("load the bundled BPF task iterator", result.error());
        std::array<ProcessCounters, recordLimit> records{};
        const auto result = iterator.sample({}, records);
        if (!result)
            return report("sample the task iterator", result.error());
        std::printf("%u process records, %u missing CPU values, %u or more omitted\n", result->count,
                    result->unavailable, result->omitted);
        return 0;
    }
    uid_t uid{};
    if (argc != 3 || std::string_view(argv[1]) != "--manual" ||
        std::from_chars(argv[2], argv[2] + std::strlen(argv[2]), uid).ptr != argv[2] + std::strlen(argv[2]) || !uid ||
        uid == static_cast<uid_t>(-1)) {
        std::fputs("Usage: procglass-collector --manual CLIENT_UID | --check | --version\n", stderr);
        return argc == 2 && std::string_view(argv[1]) == "--help" ? 0 : 2;
    }

    sigset_t watched{};
    sigemptyset(&watched);
    sigaddset(&watched, SIGTERM);
    sigaddset(&watched, SIGINT);
    if (sigprocmask(SIG_BLOCK, &watched, nullptr) < 0)
        return report("block stop signals", errno);
    File signals{signalfd(-1, &watched, SFD_CLOEXEC | SFD_NONBLOCK)};
    if (!signals)
        return report("watch stop signals", errno);

    DevSocket endpoint;
    if (auto result = endpoint.open(uid); !result)
        return report("open the manual collector socket", result.error());
    TaskIterator iterator;
    if (auto result = iterator.attach(); !result)
        return report("load the bundled BPF task iterator", result.error());
    std::fprintf(stderr, "procglass-collector: listening on %s for UID %u\n", developmentSocket, uid);
    return serve(endpoint.listener.get(), uid, iterator, signals.get());
}
