#include "collect/linux/DeviceDiscovery.hpp"
#include "collect/linux/IoSampler.hpp"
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
    std::ofstream(disk / "dev") << "8:0\n";
    std::ofstream(disk / "diskseq") << "15\n";
    std::ofstream(disk / "stat") << "1 0 42 0 1 0 13 0 0 0 0\n";
    std::ofstream(net / "ifindex") << "3\n";
    fs::create_directories(net / "statistics");
    std::ofstream(net / "statistics/rx_bytes") << "1024\n";
    std::ofstream(net / "statistics/tx_bytes") << "4096\n";
    IoSampler sampler;
    sampler.bind(names, cls);
    TrackingSources tracked;
    tracked.disks.set(1);
    tracked.interfaces.set(0);
    IoCounters block, network;
    sampler.read(tracked, block, network);
    if (!block[1] || !network[0] || block[1]->read != 42 * 512 || block[1]->written != 13 * 512 ||
        network[0]->read != 1024 || network[0]->written != 4096)
        return 1;
    tracked.interfaces.reset();
    std::ofstream(disk / "diskseq") << "16\n";
    sampler.read(tracked, block, network);
    if (block[1] || network[0])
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
