#include "collect/linux/IoSampler.hpp"
#include "collect/linux/ProcFiles.hpp"
#include <sys/stat.h>

namespace procglass {
namespace {
std::string_view field(int fd, const char* name, std::span<char> buffer) {
    const auto value = proc::readFile(fd, name, buffer);
    if (!value || value->clipped)
        return {};
    auto text = value->text;
    if (text.ends_with('\n'))
        text.remove_suffix(1);
    return text;
}
std::optional<std::uint64_t> number(int fd, const char* name) {
    std::array<char, 32> buffer;
    return proc::number<std::uint64_t>(field(fd, name, buffer));
}
} // namespace
IoSampler::~IoSampler() {
    for (const auto* devices : {&disks_, &interfaces_})
        for (const auto& device : *devices)
            if (device.fd >= 0)
                close(device.fd);
}
void IoSampler::bind(const DeviceNames& devices, const std::filesystem::path& sysClass) {
    struct stat ns{};
    const auto netNamespace = stat("/proc/self/ns/net", &ns) == 0 ? ns.st_ino : 0;
    auto bindSet = [&](Resource resource, const auto& catalog, auto& targets) {
        const bool block = resource == Resource::disk;
        for (std::size_t i = 0; i < targets.size(); ++i) {
            auto& target = targets[i];
            if (target.fd >= 0)
                close(target.fd);
            target = {};
            if (i >= catalog.size())
                continue;
            const auto path = sysClass / (block ? "block" : "net") / catalog[i].name;
            target.fd = open(path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
            if (target.fd < 0)
                continue;
            if (block) {
                std::array<char, 32> buffer;
                auto dev = field(target.fd, "dev", buffer);
                const auto sep = dev.find(':');
                if (sep == dev.npos)
                    continue;
                const auto major = proc::number<std::uint32_t>(dev.substr(0, sep)),
                           minor = proc::number<std::uint32_t>(dev.substr(sep + 1));
                if (!major || !minor)
                    continue;
                target.identity = (std::uint64_t{*major} << 32) | *minor;
                target.partition = catalog[i].kind == DeviceKind::partition;
                target.generation = number(target.fd, target.partition ? "../diskseq" : "diskseq").value_or(0);
            } else {
                target.identity = number(target.fd, "ifindex").value_or(0);
                target.generation = netNamespace;
            }
        }
        return std::min(catalog.size(), targets.size());
    };
    diskCount_ = bindSet(Resource::disk, devices.disks, disks_);
    interfaceCount_ = bindSet(Resource::network, devices.interfaces, interfaces_);
}
std::optional<DeviceCounters> IoSampler::disk(std::size_t slot) const {
    if (slot >= diskCount_)
        return {};
    const auto& d = disks_[slot];
    if (d.fd < 0 || !d.identity)
        return {};
    const char* stamp = d.partition ? "../diskseq" : "diskseq";
    if (d.generation && number(d.fd, stamp) != d.generation)
        return {};
    std::array<char, 1024> buffer;
    auto counters = diskStatCounters(field(d.fd, "stat", buffer), d.identity);
    if (!counters || (d.generation && number(d.fd, stamp) != d.generation))
        return {};
    counters->generation = d.generation;
    return counters;
}
void IoSampler::read(const TrackingSources& sources, IoCounters& disks, IoCounters& interfaces) const {
    disks.fill({});
    interfaces.fill({});
    for (std::size_t i = 0; i < diskCount_; ++i)
        if (sources.disks[i])
            disks[i] = disk(i);
    for (std::size_t i = 0; i < interfaceCount_; ++i) {
        const auto& d = interfaces_[i];
        if (!sources.interfaces[i] || d.fd < 0 || !d.identity)
            continue;
        const auto rx = number(d.fd, "statistics/rx_bytes"), tx = number(d.fd, "statistics/tx_bytes");
        if (rx && tx)
            interfaces[i] = DeviceCounters{d.identity, *rx, *tx};
    }
}
} // namespace procglass
