#include "collect/BackgroundReads.hpp"
#include "collect/linux/CgroupScan.hpp"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <semaphore>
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
bool cachedCgroups(const fs::path& tree) {
    const auto member = tree / "atlas.service/workers";
    CgroupScan scan(tree.c_str());
    const auto group = [&]() {
        return std::ranges::find(scan.groups(), "/atlas.service/workers", &CgroupObservation::path);
    };
    if (!scan.sampleCached({}, {}, true) || group() == scan.groups().end() || group()->cpuMicros != 321)
        return false;
    const auto originalId = group()->id;
    const auto topology = scan.topologyRevision();
    write(member / "cpu.stat", "usage_usec 444\n");
    const auto empty = tree / "empty.service";
    fs::create_directory(empty);
    write(empty / "cpu.stat", "usage_usec 25\n");
    if (!scan.sampleCached({}, {}, false) || scan.groups().size() != 3 || scan.topologyRevision() != topology ||
        group()->id != originalId || group()->cpuMicros != 444)
        return false;
    fs::remove_all(member);
    fs::create_directory(member);
    write(member / "cpu.stat", "usage_usec 55\n");
    if (!scan.sampleCached({}, {}, false) || group()->id != originalId || group()->cpuMicros || !scan.coverage().missed)
        return false;
    // Sample past the retained descriptor limit, including groups with accumulated work and no members.
    for (unsigned i = 0; i < CgroupScan::descriptorLimit; ++i) {
        const auto dir = tree / ("cached-" + std::to_string(i));
        fs::create_directory(dir);
        write(dir / "cpu.stat", "usage_usec 1\n");
    }
    if (!scan.sampleCached({}, {}, true) || scan.topologyRevision() == topology ||
        scan.groups().size() != 4 + CgroupScan::descriptorLimit || group() == scan.groups().end() ||
        group()->id == originalId || group()->cpuMicros != 55 || scan.coverage().missed)
        return false;
    const auto idle = std::ranges::find(scan.groups(), "/empty.service", &CgroupObservation::path);
    return idle != scan.groups().end() && idle->cpuMicros == 25 &&
           std::ranges::all_of(scan.groups(), [](const auto& entry) { return entry.cpuMicros.has_value(); });
}
bool boundedBackgroundReads() {
    struct Request {
        std::binary_semaphore* started{};
        std::binary_semaphore* resume{};
        unsigned value{};
    };
    std::binary_semaphore started{0}, resume{0};
    BackgroundReads<Request, unsigned, 2> reads([](Request item, unsigned& result) {
        if (item.started)
            item.started->release();
        if (item.resume)
            item.resume->acquire();
        result = item.value;
    });
    const Request item{&started, &resume, 91};
    if (reads.submit(std::array{item, item, item}))
        return false;
    while (!reads.submit(std::array{item}))
        std::this_thread::yield();
    started.acquire();
    const bool refusedWhileBusy = !reads.submit(std::array{Request{nullptr, nullptr, 92}});
    resume.release();
    std::array<unsigned, 2> results;
    unsigned delivered = 0;
    while (!(delivered = reads.receive(results)))
        std::this_thread::yield();
    return refusedWhileBusy && delivered == 1 && results[0] == item.value;
}
} // namespace
int main() {
    if (!boundedBackgroundReads())
        return 1;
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
    write(pid / "status", "Name:\tVmSwap:\nVmRSS:\t100 kB\nVmSwap:\t42 kB\n");
    write(pid / "io", "rchar: 55\nread_bytes: 4096\nwrite_bytes: 8192\n");
    write(pid / "cmdline", std::string_view{"unknown\0--copy\0", 15});
    fs::create_symlink("/usr/bin/unfamiliar", pid / "exe");
    write(pid / "cgroup", "8:cpu:/legacy\n0::/atlas.service/workers\n");
    ProcessScan scan(proc.c_str());
    if (!scan.sample() || scan.processes().size() != 1)
        return 1;
    const auto original = scan.processes().front();
    if (original.swapBytes != 42 * 1024)
        return 1;
    write(pid / "status", "VmSwap: 0 kB\n");
    if (!scan.sample() || scan.processes().front().swapBytes != 0)
        return 1;
    write(pid / "status", "VmSwap: 12 MB\n");
    if (!scan.sample() || scan.processes().front().swapBytes)
        return 1;
    fs::remove(pid / "status");
    if (original.key != stat->key || !original.io || original.io->readBytes != 4096 ||
        original.executable != "/usr/bin/unfamiliar" || original.arguments.size() != 15 ||
        original.arguments[7] != '\0' || original.cgroup != "/atlas.service/workers" || original.argumentsClipped)
        return 1;
    ProcessObservation invocation;
    if (!readProcessInvocation(original.key, false, invocation, proc.c_str()) || invocation.key != original.key ||
        invocation.io || !invocation.cgroup.empty() || invocation.executable != original.executable ||
        invocation.arguments != original.arguments)
        return 1;
    fs::remove(pid / "exe");
    fs::create_symlink("/usr/bin/new-invocation", pid / "exe");
    if (!readProcessInvocation(original.key, true, invocation, proc.c_str()) ||
        invocation.executable != "/usr/bin/new-invocation" || invocation.cgroup != original.cgroup)
        return 1;
    write(pid / "stat", taskStat(2000));
    if (readProcessInvocation(original.key, false, invocation, proc.c_str()))
        return 1;
    fs::remove(pid / "io");
    write(pid / "cmdline", std::string(500, 'x'));
    if (!scan.sample() || scan.processes().front().swapBytes || scan.processes().front().key == original.key ||
        scan.processes().front().io || !scan.processes().front().argumentsClipped || scan.coverage().missingIo != 1)
        return 1;
    fs::remove_all(pid);
    if (readProcessInvocation({123, 2000}, false, invocation, proc.c_str()))
        return 1;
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
    fs::create_directory(pid);
    std::string path;
    write(pid / "cgroup", "0::/atlas.service/workers\n");
    if (!readCgroupPath({groups[2].id, 123}, path, proc.c_str(), tree.c_str()) || path != groups[2].path ||
        readCgroupPath({groups[1].id, 123}, path, proc.c_str(), tree.c_str()) || !path.empty())
        return 1;
    write(pid / "cgroup", "0::/atlas.service\n");
    if (!readCgroupPath({groups[1].id, 123}, path, proc.c_str(), tree.c_str()) || path != groups[1].path)
        return 1;
    write(pid / "cgroup", "0::/atlas.service/../atlas.service\n");
    if (readCgroupPath({groups[1].id, 123}, path, proc.c_str(), tree.c_str()) || !path.empty())
        return 1;
    if (!cachedCgroups(tree))
        return 1;
}
