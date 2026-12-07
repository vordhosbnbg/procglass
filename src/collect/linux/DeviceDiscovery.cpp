#include "collect/linux/DeviceDiscovery.hpp"
#include "collect/linux/ProcFiles.hpp"

namespace procglass {
namespace {
namespace fs = std::filesystem;
std::string attribute(const fs::path& path) {
    std::array<char, 256> buffer;
    const auto text = proc::readFile(AT_FDCWD, path.c_str(), buffer);
    if (!text || text->clipped)
        return {};
    auto value = text->text;
    if (value.ends_with('\n'))
        value.remove_suffix(1);
    return std::string(value);
}
IoDevice describe(const fs::path& path, Resource resource) {
    IoDevice device;
    device.name = path.filename().string();
    std::error_code ec;
    const auto location = fs::canonical(path, ec);
    if (ec)
        return {};
    const auto partition = resource == Resource::disk ? attribute(path / "partition") : std::string{};
    const auto base = partition.empty() ? location : location.parent_path();
    const bool physical = fs::exists(base / "device", ec);
    if (resource == Resource::disk) {
        device.kind =
            !partition.empty() ? DeviceKind::partition : (physical ? DeviceKind::disk : DeviceKind::virtualDisk);
        auto id = attribute(base / "wwid");
        if (id.empty())
            id = attribute(base / "device/wwid");
        if (id.empty())
            id = attribute(base / "dm/uuid");
        if (id.empty())
            id = attribute(base / "md/uuid");
        device.id = id.empty() ? "block-path:" + base.string() : "block-id:" + id;
        if (!partition.empty())
            device.id += "/part" + partition;
    } else {
        device.kind = physical ? DeviceKind::interface : DeviceKind::virtualInterface;
        const auto address =
            physical && attribute(path / "addr_assign_type") == "0" ? attribute(path / "address") : std::string{};
        device.id = address.empty() ? "net-path:" + location.string()
                                    : "net-mac:" + address + "/" + fs::weakly_canonical(path / "device", ec).string() +
                                          "/" + attribute(path / "dev_port");
    }
    return device;
}

void discover(const fs::path& directory, Resource resource, const std::string& preferred,
              std::vector<IoDevice>& output) {
    output.clear();
    // Keep the configured default, then physical devices, partitions and virtual devices in kernel-name order.
    const auto earlier = [&](const IoDevice& a, const IoDevice& b) {
        if ((a.name == preferred) != (b.name == preferred))
            return a.name == preferred;
        if (a.kind != b.kind)
            return a.kind < b.kind;
        return a.name < b.name;
    };
    std::error_code ec;
    for (fs::directory_iterator it(directory, ec), end; !ec && it != end; it.increment(ec)) {
        const auto& path = it->path();
        std::error_code present;
        if (!fs::is_directory(path, present))
            continue;
        auto device = describe(path, resource);
        if (device.id.empty())
            continue;
        const auto index = std::lower_bound(output.begin(), output.end(), device, earlier) - output.begin();
        if (output.size() == DeviceNames::maxIoDevices) {
            if (static_cast<std::size_t>(index) == output.size())
                continue;
            output.pop_back();
        }
        output.insert(output.begin() + index, std::move(device));
    }
    // Multipath and cloned volumes can advertise the same hardware identifier.
    // Qualify every ambiguous entry before exposing any of them to the graph picker.
    std::array<bool, DeviceNames::maxIoDevices> ambiguous{};
    for (std::size_t i = 0; i < output.size(); ++i)
        for (std::size_t j = 0; j < i; ++j)
            if (output[i].id == output[j].id)
                ambiguous[i] = ambiguous[j] = true;
    for (std::size_t i = 0; i < output.size(); ++i)
        if (ambiguous[i])
            output[i].id += "/path/" + output[i].name;
}
} // namespace
void discoverIoDevices(DeviceNames& devices, const fs::path& sysClass) {
    discover(sysClass / "block", Resource::disk, devices.disk, devices.disks);
    discover(sysClass / "net", Resource::network, devices.network, devices.interfaces);
}
} // namespace procglass
