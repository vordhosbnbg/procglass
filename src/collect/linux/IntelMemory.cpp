#include "collect/linux/IntelMemory.hpp"
#include "collect/linux/ProcFiles.hpp"
#include <dirent.h>

namespace procglass {
namespace {
struct Directory {
    int fd;
    Directory(int parent, const char* name)
        : fd(openat(parent, name, O_RDONLY | O_CLOEXEC | O_DIRECTORY | O_NOFOLLOW)) {}
    ~Directory() {
        if (fd >= 0)
            close(fd);
    }
    Directory(const Directory&) = delete;
    Directory& operator=(const Directory&) = delete;

    // Avoid allocating a directory stream per process. Bound the total traversal
    // even if descriptors are being created continuously during the scan.
    template <class Visit> void numbers(unsigned& budget, Visit visit) const {
        alignas(dirent64) std::array<char, 8192> scratch;
        while (budget) {
            const auto bytes = getdents64(fd, scratch.data(), scratch.size());
            if (bytes <= 0)
                return;
            for (ssize_t offset = 0; offset < bytes && budget;) {
                const auto* entry = reinterpret_cast<const dirent64*>(scratch.data() + offset);
                offset += entry->d_reclen;
                if (const auto number = proc::number<unsigned>(entry->d_name)) {
                    --budget;
                    visit(entry->d_name, *number);
                }
            }
        }
    }
};

std::optional<std::uint64_t> bytes(std::string_view text) {
    const auto value = proc::number<std::uint64_t>(proc::field(text));
    const auto unit = proc::field(text);
    if (!value || !proc::field(text).empty())
        return {};
    const unsigned shift = unit == "KiB" ? 10 : unit == "MiB" ? 20 : unit == "GiB" ? 30 : 0;
    if ((!shift && !unit.empty() && unit != "B") || *value > (UINT64_MAX >> shift))
        return {};
    return *value << shift;
}
struct Info {
    std::string_view driver, device;
    std::optional<std::uint64_t> id, resident;
};
Info parse(std::string_view text) {
    Info result;
    while (!text.empty()) {
        auto line = text.substr(0, text.find('\n'));
        text.remove_prefix(std::min(text.size(), line.size() + 1));
        const auto key = proc::field(line);
        if (key == "drm-driver:")
            result.driver = proc::field(line);
        else if (key == "drm-pdev:")
            result.device = proc::field(line);
        else if (key == "drm-client-id:")
            result.id = proc::number<std::uint64_t>(proc::field(line));
        else if (key == "drm-resident-system0:" || key == "drm-resident-system:")
            result.resident = bytes(line);
    }
    return result;
}
} // namespace

void IntelMemory::sample(std::string_view bus, GpuMemorySnapshot& output, std::span<const unsigned> candidates,
                         const char* root) {
    output.clients.clear();
    output.omitted = 0;
    output.available = false;
    // Access to another user's descriptors can be denied or hidden altogether.
    output.complete = false;
    Directory processes(AT_FDCWD, root);
    if (processes.fd < 0)
        return;
    unsigned tasks = 4096, descriptors = 32768;
    std::size_t count{};
    const auto scan = [&](const char* name, unsigned pid) {
        if (!descriptors)
            return;
        Directory task(processes.fd, name);
        if (task.fd < 0)
            return;
        Directory files(task.fd, "fd");
        if (files.fd < 0)
            return;
        files.numbers(descriptors, [&](const char* name, unsigned descriptor) {
            std::array<char, 64> path;
            const auto n = readlinkat(files.fd, name, path.data(), path.size());
            if (n <= 0 || !std::string_view(path.data(), n).starts_with("/dev/dri/"))
                return;
            char key[24] = "fdinfo/";
            std::to_chars(key + 7, key + sizeof(key) - 1, descriptor);
            std::array<char, 4097> text;
            const auto file = proc::readFile(task.fd, key, text);
            if (!file || file->clipped) {
                ++output.omitted;
                return;
            }
            const auto info = parse(file->text);
            if (info.driver != "i915" || info.device != bus)
                return;
            if (!info.id || !info.resident || count == clients_.size()) {
                ++output.omitted;
                return;
            }
            clients_[count++] = {*info.id, pid, *info.resident};
        });
    };
    if (candidates.empty()) {
        processes.numbers(tasks, scan);
    } else {
        // Only discovery changes. Reopen each directory and revalidate every
        // fdinfo record in this observation, including inherited descriptors.
        for (const auto pid : candidates) {
            if (!tasks || !descriptors)
                break;
            --tasks;
            char name[16]{};
            std::to_chars(name, name + sizeof(name) - 1, pid);
            scan(name, pid);
        }
    }
    if (!tasks || !descriptors)
        ++output.omitted;
    auto clients = std::span(clients_).first(count);
    std::ranges::sort(clients, {}, &Client::id);
    std::size_t unique{};
    for (const auto& client : clients) {
        if (unique && clients[unique - 1].id == client.id) {
            // A shared descriptor has no unique process owner. Retain the
            // bytes once, without assigning them to an arbitrary process.
            if (clients[unique - 1].pid != client.pid)
                clients[unique - 1].pid = 0;
        } else {
            clients[unique++] = client;
        }
    }
    clients = clients.first(unique);
    std::ranges::sort(clients, {}, &Client::pid);
    for (const auto& client : clients) {
        if (output.clients.empty() || output.clients.back().pid != client.pid)
            output.clients.emplace_back(client.pid, 0.);
        output.clients.back().amount += static_cast<double>(client.resident);
    }
    output.available = !output.clients.empty();
}
} // namespace procglass
