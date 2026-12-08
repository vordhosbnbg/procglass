#include "collect/linux/CgroupScan.hpp"
#include "collect/linux/ProcFiles.hpp"
#include <cstdio>
#include <dirent.h>
#include <sys/stat.h>

namespace procglass {
std::optional<std::uint64_t> cgroupCpuMicros(std::string_view text) {
    while (!text.empty()) {
        const auto key = proc::field(text), value = proc::field(text);
        if (key == "usage_usec")
            return proc::number<std::uint64_t>(value);
    }
    return {};
}
std::optional<ProcessIo> cgroupDeviceIo(std::string_view text, std::string_view device) {
    if (device.empty())
        return {};
    while (!text.empty()) {
        const auto newline = text.find('\n');
        auto line = text.substr(0, newline);
        text.remove_prefix(newline == text.npos ? text.size() : newline + 1);
        if (proc::field(line) != device)
            continue;
        std::optional<std::uint64_t> read, write;
        while (!line.empty()) {
            const auto part = proc::field(line);
            if (part.starts_with("rbytes="))
                read = proc::number<std::uint64_t>(part.substr(7));
            else if (part.starts_with("wbytes="))
                write = proc::number<std::uint64_t>(part.substr(7));
        }
        if (!read || !write)
            return {};
        return ProcessIo{*read, *write};
    }
    // A readable io.stat has no entry until this device accounts I/O for the group.
    return ProcessIo{};
}

CgroupScan::CgroupScan(const char* root) : root_(root) {
    slots_.reserve(limit);
    path_.reserve(1024);
    cachedDirectories_.fill(-1);
}
CgroupScan::~CgroupScan() {
    closeCachedDirectories();
}
void CgroupScan::closeCachedDirectories() {
    for (auto& directory : cachedDirectories_)
        if (directory >= 0) {
            close(directory);
            directory = -1;
        }
    if (cachedRoot_ >= 0) {
        close(cachedRoot_);
        cachedRoot_ = -1;
    }
}
void CgroupScan::setDisks(std::optional<std::uint64_t> disk, std::span<const TrackedDisk> others) {
    extraCount_ = 0;
    for (const auto& source : others.first(std::min(others.size(), extraKeys_.size()))) {
        auto& key = extraKeys_[extraCount_++];
        key.slot = source.slot;
        std::snprintf(key.name.data(), key.name.size(), "%u:%u", static_cast<unsigned>(source.identity >> 32),
                      static_cast<unsigned>(source.identity));
    }
    device_[0] = '\0';
    if (disk)
        std::snprintf(device_.data(), device_.size(), "%u:%u", static_cast<unsigned>(*disk >> 32),
                      static_cast<unsigned>(*disk));
}
bool CgroupScan::walk(bool cache) {
    used_ = 0;
    coverage_ = {};
    path_ = "/";
    const int fd = open(root_.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0)
        return false;
    if (cache)
        cachedRoot_ = fcntl(fd, F_DUPFD_CLOEXEC, 0);
    visit(fd, 0, 0, cache);
    return used_ != 0;
}
bool CgroupScan::sample(std::optional<std::uint64_t> disk, std::span<const TrackedDisk> others) {
    closeCachedDirectories();
    setDisks(disk, others);
    return walk(false);
}
bool CgroupScan::sampleCached(std::optional<std::uint64_t> disk, std::span<const TrackedDisk> others, bool reconcile) {
    setDisks(disk, others);
    if (reconcile || cachedRoot_ < 0) {
        ++topologyRevision_;
        closeCachedDirectories();
        if (!walk(true))
            return false;
        topologyCoverage_ = coverage_;
    }
    coverage_ = topologyCoverage_;
    struct stat rootIdentity{};
    const bool rootKnown = fstat(cachedRoot_, &rootIdentity) == 0;
    for (std::size_t i = 0; i < used_; ++i) {
        auto& node = slots_[i];
        const auto cached = i < descriptorLimit ? cachedDirectories_[i] : -1;
        int directory = cached;
        // Beyond the descriptor budget, reopen under the cached root and verify the original identity.
        if (directory < 0 && rootKnown)
            directory = openat(cachedRoot_, i == 0 ? "." : node.path.c_str() + 1,
                               O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        struct stat identity{};
        if (rootKnown && directory >= 0 && fstat(directory, &identity) == 0 && identity.st_dev == rootIdentity.st_dev &&
            identity.st_ino == node.id && identity.st_nlink)
            readCounters(node, directory);
        else {
            node.cpuMicros.reset();
            node.deviceIo.reset();
            node.otherDisks.clear();
            ++coverage_.missed;
            if (device_[0])
                ++coverage_.missingIo;
        }
        if (cached < 0 && directory >= 0)
            close(directory);
    }
    return used_ != 0;
}
void CgroupScan::readCounters(CgroupObservation& node, int directory) {
    const auto cpu = proc::readFile(directory, "cpu.stat", std::span(scratch_).first(2049));
    node.cpuMicros = cpu && !cpu->clipped ? cgroupCpuMicros(cpu->text) : std::nullopt;
    const auto io = device_[0] || extraCount_ ? proc::readFile(directory, "io.stat", scratch_) : std::nullopt;
    node.deviceIo = io && !io->clipped ? cgroupDeviceIo(io->text, device_.data()) : std::nullopt;
    node.otherDisks.clear();
    if (io && !io->clipped)
        for (const auto& key : std::span(extraKeys_).first(extraCount_))
            if (const auto counters = cgroupDeviceIo(io->text, key.name.data()))
                node.otherDisks.push_back({key.slot, *counters});
    if (device_[0] && !node.deviceIo)
        ++coverage_.missingIo;
}
void CgroupScan::visit(int fd, std::uint64_t parent, unsigned depth, bool cache) {
    struct stat identity{};
    if (fstat(fd, &identity) < 0) {
        ++coverage_.missed;
        close(fd);
        return;
    }
    DIR* dir = fdopendir(fd);
    if (!dir) {
        ++coverage_.missed;
        close(fd);
        return;
    }
    if (used_ == slots_.size())
        slots_.emplace_back();
    if (cache && used_ < descriptorLimit)
        cachedDirectories_[used_] = openat(fd, ".", O_PATH | O_DIRECTORY | O_CLOEXEC);
    auto& node = slots_[used_++];
    node.id = identity.st_ino;
    node.parent = parent;
    node.path = path_;
    if (!cache)
        readCounters(node, fd);
    for (;;) {
        errno = 0;
        const auto* entry = readdir(dir);
        if (!entry) {
            if (errno)
                ++coverage_.missed;
            break;
        }
        const std::string_view name = entry->d_name;
        if (name == "." || name == "..")
            continue;
        if (entry->d_type != DT_DIR) {
            if (entry->d_type != DT_UNKNOWN)
                continue;
            struct stat type{};
            if (fstatat(fd, entry->d_name, &type, AT_SYMLINK_NOFOLLOW) < 0 || !S_ISDIR(type.st_mode))
                continue;
        }
        ++coverage_.discovered;
        if (used_ == limit || depth == 63 || path_.size() + 1 + name.size() > 1024) {
            ++coverage_.overflow;
            continue;
        }
        const int child = openat(fd, entry->d_name, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        if (child < 0) {
            ++coverage_.missed;
            continue;
        }
        const auto length = path_.size();
        if (length != 1)
            path_ += '/';
        path_ += name;
        visit(child, identity.st_ino, depth + 1, cache);
        path_.resize(length);
    }
    closedir(dir);
}
} // namespace procglass
