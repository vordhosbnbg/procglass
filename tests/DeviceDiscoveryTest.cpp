#include "collect/linux/DeviceDiscovery.hpp"
#include <cstdlib>
#include <fstream>

using namespace procglass;
namespace fs = std::filesystem;
int main() {
    char dir[] = "/tmp/procglass-devices-XXXXXX";
    if (!mkdtemp(dir))
        return 1;
    struct Fixture {
        fs::path root;
        ~Fixture() {
            std::error_code error;
            fs::remove_all(root, error);
        }
    } fixture{dir};
    const auto cls = fixture.root / "class", disk = fixture.root / "pci/block/sda", net = fixture.root / "pci/net/eth0";
    fs::create_directories(cls / "net");
    fs::create_directories(cls / "block");
    fs::create_directories(disk / "device");
    fs::create_directories(disk / "sda1");
    fs::create_directories(net);
    fs::create_directory_symlink(fixture.root / "pci", net / "device");
    std::ofstream(disk / "device/wwid") << "0001\n";
    std::ofstream(disk / "sda1/partition") << "1\n";
    std::ofstream(net / "address") << "00:01:02:03:04:05\n";
    std::ofstream(net / "addr_assign_type") << "0\n";
    fs::create_directory_symlink(net, cls / "net/eth0");
    fs::create_directories(cls / "net/lo");
    fs::create_directory_symlink(disk, cls / "block/sda");
    fs::create_directory_symlink(disk / "sda1", cls / "block/sda1");
    for (int i = 0; i < 60; ++i)
        fs::create_directory(cls / "block" / ("loop" + std::to_string(i)));
    DeviceNames names{"loop59", "eth0"};
    discoverIoDevices(names, cls);
    if (names.disks.size() != DeviceNames::maxIoDevices || names.disks[0].name != "loop59" ||
        names.disks[0].kind != DeviceKind::virtualDisk || names.disks[1].id != "block-id:0001" ||
        names.disks[2].id != "block-id:0001/part1" || names.disks[2].kind != DeviceKind::partition ||
        names.interfaces.size() != 2 || names.interfaces[0].kind != DeviceKind::interface ||
        names.interfaces[1].kind != DeviceKind::virtualInterface)
        return 1;
    const auto networkId = names.interfaces[0].id;
    fs::rename(cls / "net/eth0", cls / "net/eth1");
    fs::rename(cls / "block/sda", cls / "block/sdb");
    discoverIoDevices(names, cls);
    if (names.disks[1].id != "block-id:0001" || names.disks[1].name != "sdb" || names.interfaces[0].id != networkId ||
        names.interfaces[0].name != "eth1")
        return 1;
    std::ofstream(disk / "device/wwid") << "0002\n";
    discoverIoDevices(names, cls);
    if (names.disks[1].id != "block-id:0002")
        return 1;
    const auto duplicate = cls / "block/sdc";
    fs::create_directories(duplicate / "device");
    std::ofstream(duplicate / "device/wwid") << "0002\n";
    discoverIoDevices(names, cls);
    return names.disks[1].id == names.disks[2].id || names.disks[1].id == "block-id:0002";
}
