#include "collect/linux/CgroupScan.hpp"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;
using namespace procglass;
namespace {
void write(const fs::path& path, std::string_view contents) {
    std::ofstream out(path, std::ios::binary);
    out.write(contents.data(), static_cast<std::streamsize>(contents.size()));
}
struct Fixture {
    fs::path root;
    ~Fixture() {
        std::error_code e;
        fs::remove_all(root, e);
    }
};
std::string taskStat(unsigned start) {
    // Includes spaces, an internal ')' and a newline in the kernel command name.
    return "123 (odd ) name\n) R 21 22 20 33 -1 0 0 0 0 0 12 4 99 88 20 0 1 0 " + std::to_string(start) + " 65536 3\n";
}
} // namespace
int main() {
    const auto row = taskStat(1000);
    const auto stat = parseProcessStat(row);
    if (!stat || stat->key != ProcessKey{123, 1000} || stat->parent != 21 || stat->group != 22 || stat->session != 20 ||
        stat->terminal != 33 || stat->cpuTicks != 16 || stat->residentPages != 3 || stat->command != "odd ) name\n" ||
        parseProcessStat("123 (unterminated") || parseProcessIo("rchar: 99\nwchar: 50\n"))
        return 1;
    char pattern[] = "/tmp/procglass-scan-XXXXXX";
    if (!mkdtemp(pattern))
        return 1;
    Fixture fixture{pattern};
    const auto proc = fixture.root / "proc", pid = proc / "123", tree = fixture.root / "cgroup";
    fs::create_directories(pid);
    fs::create_directories(tree / "atlas.service/workers");
    write(pid / "stat", row);
    write(pid / "io", "rchar: 55\nread_bytes: 4096\nwrite_bytes: 8192\n");
    write(pid / "cmdline", std::string_view{"unknown\0--copy\0", 15});
    fs::create_symlink("/usr/bin/unfamiliar", pid / "exe");
    write(pid / "cgroup", "8:cpu:/legacy\n0::/atlas.service/workers\n");
    ProcessScan scan(proc.c_str());
    if (!scan.sample() || scan.processes().size() != 1)
        return 1;
    const auto original = scan.processes().front();
    if (original.key != stat->key || !original.io || original.io->readBytes != 4096 ||
        original.executable != "/usr/bin/unfamiliar" || original.arguments.size() != 15 ||
        original.arguments[7] != '\0' || original.cgroup != "/atlas.service/workers" || original.argumentsClipped)
        return 1;
    write(pid / "stat", taskStat(2000));
    fs::remove(pid / "io");
    write(pid / "cmdline", std::string(500, 'x'));
    if (!scan.sample() || scan.processes().front().key == original.key || scan.processes().front().io ||
        !scan.processes().front().argumentsClipped || scan.coverage().missingIo != 1)
        return 1;
    fs::remove_all(pid);
    if (!scan.sample() || !scan.processes().empty() || original.key != ProcessKey{123, 1000})
        return 1;
    for (const auto& dir : {tree, tree / "atlas.service", tree / "atlas.service/workers"}) {
        write(dir / "cpu.stat", "user_usec 1\nusage_usec 321\nsystem_usec 2\n");
        write(dir / "io.stat", "8:10 rbytes=99 wbytes=100\n8:1 wbytes=200 rbytes=120 rios=22\n");
    }
    fs::remove(tree / "atlas.service/workers" / "io.stat");
    CgroupScan cg(tree.c_str());
    const std::array extras{TrackedDisk{5, (std::uint64_t{8} << 32) | 10, 123}};
    if (!cg.sample((std::uint64_t{8} << 32) | 1, extras))
        return 1;
    const auto groups = cg.groups();
    if (groups.size() != 3 || groups[2].parent != groups[1].id || groups[1].parent != groups[0].id ||
        groups[2].path != "/atlas.service/workers" || groups[1].cpuMicros != 321 || !groups[1].deviceIo ||
        groups[1].deviceIo->readBytes != 120 || groups[1].deviceIo->writtenBytes != 200 || groups[2].deviceIo ||
        cg.coverage().missingIo != 1)
        return 1;
    if (groups[1].otherDisks.size() != 1 || groups[1].otherDisks[0].slot != 5 ||
        groups[1].otherDisks[0].io.readBytes != 99 || groups[1].otherDisks[0].io.writtenBytes != 100 ||
        !groups[2].otherDisks.empty())
        return 1;
    const auto quiet = cgroupDeviceIo("8:1 rbytes=5 wbytes=9\n", "8:0");
    if (!quiet || quiet->readBytes != 0 || cgroupDeviceIo("8:1 rbytes=5\n", "8:1"))
        return 1;
}
