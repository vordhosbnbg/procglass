#include "collect/linux/CollectorProtocol.hpp"
#include "collect/linux/DeviceIo.hpp"
#include "collect/linux/IntelGpu.hpp"
#include "collect/linux/ProcFiles.hpp"
#include "collect/linux/SchedulerEvents.hpp"
#include "collect/linux/TaskIterator.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <grp.h>
#include <limits.h>
#include <optional>
#include <poll.h>
#include <signal.h>
#include <string_view>
#include <sys/file.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <systemd/sd-login.h>
#include <unistd.h>
#include <utility>
#include <vector>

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

// Only this server-chosen integrated adapter and its six known events are exposed.
// A failed discovery is cached for as long as clients keep requesting it.
class IntegratedGpu {
  public:
    IntegratedGpu() {
        constexpr auto pci = "/sys/bus/pci/devices/0000:00:02.0";
        directory_ = File{open(pci, O_RDONLY | O_CLOEXEC | O_DIRECTORY)};
        std::array<char, 32> buffer;
        const auto vendor = proc::readFile(directory_.get(), "vendor", buffer);
        if (!vendor || vendor->text != "0x8086\n")
            return;
        GpuAdapter adapter;
        gpu_ = IntelGpu::discover(pci, adapter, "/sys/bus/event_source/devices");
    }
    IntelSample sample() {
        if (!gpu_ || faccessat(directory_.get(), "class", F_OK, 0) != 0)
            return {};
        std::array<char, 32> buffer;
        const auto state = proc::readFile(directory_.get(), "power/runtime_status", buffer);
        return gpu_->sample(!state || state->text != "active\n");
    }

  private:
    File directory_;
    std::unique_ptr<IntelGpu> gpu_;
};

int report(const char* operation, int error) {
    std::fprintf(stderr, "procglass-collector: %s: %s\n", operation, std::strerror(error));
    return 1;
}

struct DevSocket {
    File directory, lock, listener;
    const char* name{};
    bool bound{};
    ~DevSocket() {
        if (bound)
            unlinkat(directory.get(), name, 0);
    }

    std::expected<void, int> open(uid_t uid, bool events) {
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
        name = events ? "scheduler.sock" : "collector.sock";
        const auto* lockName = events ? "scheduler.lock" : "collector.lock";
        lock = File{openat(directory.get(), lockName, O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600)};
        if (!lock || flock(lock.get(), LOCK_EX | LOCK_NB) < 0)
            return std::unexpected(errno);
        if (fstatat(directory.get(), name, &st, AT_SYMLINK_NOFOLLOW) == 0) {
            if (!S_ISSOCK(st.st_mode))
                return std::unexpected(EEXIST);
            if (unlinkat(directory.get(), name, 0) < 0)
                return std::unexpected(errno);
        } else if (errno != ENOENT) {
            return std::unexpected(errno);
        }

        listener = File{socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0)};
        if (!listener)
            return std::unexpected(errno);
        sockaddr_un address{.sun_family = AF_UNIX, .sun_path = {}};
        static_assert(sizeof(developmentSocket) <= sizeof(address.sun_path));
        static_assert(sizeof(schedulerSocket) <= sizeof(address.sun_path));
        const auto* path = events ? schedulerSocket : developmentSocket;
        std::strcpy(address.sun_path, path);
        const auto mask = umask(0077);
        const int result = bind(listener.get(), reinterpret_cast<const sockaddr*>(&address), sizeof(address));
        const int bindError = errno;
        umask(mask);
        if (result < 0)
            return std::unexpected(bindError);
        bound = true;
        if (fchownat(directory.get(), name, uid, -1, AT_SYMLINK_NOFOLLOW) < 0 ||
            fchmodat(directory.get(), name, 0600, 0) < 0 || listen(listener.get(), 8) < 0)
            return std::unexpected(errno);
        return {};
    }
};

bool inMonitorGroup(int client, gid_t primary, gid_t monitorGroup) {
    if (primary == monitorGroup)
        return true;
    std::array<gid_t, 16> groups;
    socklen_t size = sizeof(groups);
    if (getsockopt(client, SOL_SOCKET, SO_PEERGROUPS, groups.data(), &size) == 0)
        return std::ranges::contains(std::span(groups).first(size / sizeof(gid_t)), monitorGroup);
    if (errno != ERANGE || size > NGROUPS_MAX * sizeof(gid_t) || size % sizeof(gid_t) != 0)
        return false;
    std::vector<gid_t> extraGroups(size / sizeof(gid_t));
    return getsockopt(client, SOL_SOCKET, SO_PEERGROUPS, extraGroups.data(), &size) == 0 &&
           std::ranges::contains(std::span(extraGroups).first(size / sizeof(gid_t)), monitorGroup);
}

bool authorized(int client, std::optional<uid_t> developmentUid, std::optional<gid_t> monitorGroup) {
    ucred peer{};
    socklen_t size = sizeof(peer);
    if (getsockopt(client, SOL_SOCKET, SO_PEERCRED, &peer, &size) < 0 || size != sizeof(peer) ||
        peer.uid == static_cast<uid_t>(-1) || peer.pid <= 0)
        return false;
    if (developmentUid)
        return peer.uid == *developmentUid;
    // KDE can launch the desktop from a user-manager scope outside the login session's cgroup.
    return peer.uid == 0 || sd_uid_get_seats(peer.uid, 1, nullptr) > 0 ||
           (monitorGroup && inMonitorGroup(client, peer.gid, *monitorGroup));
}

template <typename Number> std::optional<Number> parseNumber(const char* text) {
    if (!text)
        return {};
    Number value{};
    const auto* end = text + std::strlen(text);
    const auto parsed = std::from_chars(text, end, value);
    if (parsed.ec != std::errc{} || parsed.ptr != end)
        return {};
    return value;
}

std::expected<File, int> activatedSocket() {
    // systemd sets these values and hands off a single listening FD at index 3.
    if (parseNumber<pid_t>(std::getenv("LISTEN_PID")) != getpid() ||
        parseNumber<unsigned>(std::getenv("LISTEN_FDS")) != 1)
        return std::unexpected(ENOTCONN);
    File socket{3};
    int accepting{}, type{};
    socklen_t size = sizeof(accepting);
    if (getsockopt(socket.get(), SOL_SOCKET, SO_ACCEPTCONN, &accepting, &size) < 0)
        return std::unexpected(errno);
    size = sizeof(type);
    if (getsockopt(socket.get(), SOL_SOCKET, SO_TYPE, &type, &size) < 0)
        return std::unexpected(errno);
    sockaddr_un address{};
    size = sizeof(address);
    if (getsockname(socket.get(), reinterpret_cast<sockaddr*>(&address), &size) < 0)
        return std::unexpected(errno);
    if (!accepting || type != SOCK_SEQPACKET || address.sun_family != AF_UNIX ||
        std::string_view(address.sun_path, strnlen(address.sun_path, sizeof(address.sun_path))) != systemSocket)
        return std::unexpected(EPROTO);
    if (fcntl(socket.get(), F_SETFD, FD_CLOEXEC) < 0 || fcntl(socket.get(), F_SETFL, O_NONBLOCK) < 0)
        return std::unexpected(errno);
    return socket;
}

int serve(int listener, std::optional<uid_t> uid, auto& backend, int signals) {
    const auto* group = uid ? nullptr : getgrnam("procglass-monitor");
    const auto monitorGroup = group ? std::optional(group->gr_gid) : std::nullopt;
    std::array<ProcessCounters, recordLimit> records{};
    std::array<File, 8> clients;
    std::array<bool, clients.size()> wantsIo{};
    std::optional<DeviceIo> io;
    std::array<bool, clients.size()> wantsIntel{};
    std::optional<IntegratedGpu> intel;
    std::optional<DrmIterator> drm;
    for (;;) {
        std::array<pollfd, clients.size() + 2> pollItems{};
        pollItems[0] = {signals, POLLIN, 0};
        pollItems[1] = {listener, POLLIN, 0};
        for (std::size_t i = 0; i < clients.size(); ++i) {
            pollItems[i + 2] = {clients[i].get(), POLLIN, 0};
            if (!clients[i])
                wantsIo[i] = wantsIntel[i] = false;
        }
        if (std::ranges::none_of(wantsIo, std::identity{}))
            io.reset();
        if (std::ranges::none_of(wantsIntel, std::identity{}))
            intel.reset();
        const bool idle = std::ranges::none_of(clients, [](const File& client) { return bool(client); });
        if constexpr (requires { backend.quiesce(); })
            if (idle)
                if (auto stopped = backend.quiesce(); !stopped)
                    return report("stop scheduler event accounting", stopped.error());
        const int ready = poll(pollItems.data(), pollItems.size(), !uid && idle ? 15000 : -1);
        if (ready < 0) {
            if (errno == EINTR)
                continue;
            return report("wait for a request", errno);
        }
        if (!ready || pollItems[0].revents)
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
                wantsIo[i] = request->fields & deviceIo;
                if (wantsIo[i] && !io)
                    io.emplace();
                std::optional<IntelSample> gpu;
                if (request->fields & intelGpu) {
                    wantsIntel[i] = true;
                    if (!intel)
                        intel.emplace();
                    gpu = intel->sample();
                } else if (!(request->fields & keepIntelGpu)) {
                    wantsIntel[i] = false;
                }
                const auto result = backend.sample(*request, records);
                if (!result)
                    report("sample process counters", result.error());
                const auto reply = result.value_or(SnapshotHeader{.request = *request, .status = Status::unavailable});
                const auto tasks = std::span(records).first(reply.count);
                if ((request->fields & drmClient) && !reply.omitted && !tasks.empty()) {
                    if (!drm)
                        drm.emplace();
                    drm->mark(client.get(), tasks);
                }
                const auto* batch = wantsIo[i] ? &io->sample(reply, tasks) : nullptr;
                if (!sendSnapshot(client.get(), reply, tasks, batch, gpu ? &*gpu : nullptr))
                    client.reset();
            }
        }
        if (!(pollItems[1].revents & POLLIN))
            continue;
        File client{accept4(listener, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK)};
        if (!client || !authorized(client.get(), uid, monitorGroup))
            continue;
        const auto slot = std::ranges::find_if(clients, [](const File& slot) { return !slot; });
        if (slot == clients.end())
            continue;
        if constexpr (requires { backend.attach(); })
            if (!uid)
                if (const auto loaded = backend.attach(); !loaded)
                    return report("load the bundled BPF task iterator", loaded.error());
        // A slot can be reused in the same poll cycle that retired its previous peer.
        const auto index = slot - clients.begin();
        wantsIo[index] = wantsIntel[index] = false;
        *slot = std::move(client);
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
        const auto result = iterator.sample({.fields = cpu | cgroup | resident}, records);
        if (!result)
            return report("sample the task iterator", result.error());
        DeviceIo io;
        const auto& activity = io.sample(*result, std::span(records).first(result->count));
        std::printf("Block submissions: %s, TCP/UDP: %s\n", activity.sources & block ? "available" : "unavailable",
                    activity.sources & network ? "available" : "unavailable");
        const auto gpu = IntegratedGpu{}.sample();
        std::printf("Intel i915 events (render/copy/video/enhancement/traffic/power): opened 0x%02x, read 0x%02x\n",
                    gpu.opened, gpu.measured);
        const auto residentCount = std::ranges::count_if(std::span(records).first(result->count),
                                                         [](const auto& row) { return row.available & resident; });
        const auto swapCount = std::ranges::count_if(std::span(records).first(result->count),
                                                     [](const auto& row) { return row.swapAvailable; });
        std::printf(
            "%u process records, %u missing CPU values, %td RSS readings, %td swap readings, %u or more omitted\n",
            result->count, result->unavailable, residentCount, swapCount, result->omitted);
        return 0;
    }
    const bool systemd = argc == 2 && std::string_view(argv[1]) == "--systemd";
    const bool events = argc == 3 && std::string_view(argv[1]) == "--manual-events";
    const auto uid =
        argc == 3 && (events || std::string_view(argv[1]) == "--manual") ? parseNumber<uid_t>(argv[2]) : std::nullopt;
    if (!systemd && (!uid || !*uid || *uid == static_cast<uid_t>(-1))) {
        std::fputs("Usage: procglass-collector --manual CLIENT_UID | --manual-events CLIENT_UID | --systemd | --check "
                   "| --version\n",
                   stderr);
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
    File inherited;
    if (systemd) {
        auto result = activatedSocket();
        if (!result)
            return report("receive the systemd collector socket", result.error());
        inherited = std::move(*result);
    } else if (auto result = endpoint.open(*uid, events); !result) {
        return report("open the manual collector socket", result.error());
    }
    if (events) {
        SchedulerEvents backend;
        if (auto result = backend.prepare(); !result)
            return report("load scheduler event accounting", result.error());
        std::fprintf(stderr, "procglass-collector: listening on %s\n", schedulerSocket);
        return serve(endpoint.listener.get(), uid, backend, signals.get());
    }
    TaskIterator iterator;
    if (!systemd)
        if (auto result = iterator.attach(); !result)
            return report("load the bundled BPF task iterator", result.error());
    std::fprintf(stderr, "procglass-collector: listening on %s\n", systemd ? systemSocket : developmentSocket);
    return serve(systemd ? inherited.get() : endpoint.listener.get(), uid, iterator, signals.get());
}
