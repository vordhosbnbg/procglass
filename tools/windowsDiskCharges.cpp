#include "collect/windows/IoSampler.hpp"
#include "collect/windows/ProcessSnapshot.hpp"
#include "windowsDiskFixture.hpp"

#include <cstdio>

namespace {
using namespace procglass;
using namespace procglass::windows;
using namespace procglass::windows::probe;
using windows::detail::chargeDelta;
using windows::detail::DiskCharges;
using windows::detail::ProcessCharges;
using windows::detail::SnapshotProcess;

bool selfTest() {
    // The extension begins after all threads, and ends where the counted name begins.
    constexpr unsigned tail = 256 + 2 * 80;
    std::array<std::byte, tail + 368 + 8> bytes{};
    const auto put = [&](unsigned offset, auto value) { std::memcpy(bytes.data() + offset, &value, sizeof(value)); };
    put(4, 2u);
    put(32, 99ull);
    put(80, 17ull);
    put(56, std::uint16_t{8});
    put(58, std::uint16_t{8});
    put(64, reinterpret_cast<std::uintptr_t>(bytes.data() + tail + 368));
    const DiskCharges expected{0x100000001ull, 2, 3, 4, 5};
    put(tail, expected);
    std::array<SnapshotProcess, 1> rows;
    if (!windows::detail::decodeProcessSnapshot(bytes, rows) || rows[0].charges(0) || rows[0].charges(26100))
        return false;
    const auto before = rows[0].charges(26200);
    if (!before || before->key != ProcessKey{17, 99} || before->total != expected ||
        chargeDelta(*before, *before) != DiskCharges{})
        return false;
    for (auto length : {0u, 32u, 40u, 360u}) {
        put(64, reinterpret_cast<std::uintptr_t>(bytes.data() + tail + length));
        if (!windows::detail::decodeProcessSnapshot(bytes, rows) || rows[0].charges(26200))
            return false;
    }
    auto after = *before;
    after.total = {expected.read + 512, 3, 4, 5, 6};
    if (chargeDelta(*before, after) != DiskCharges{512, 1, 1, 1, 1})
        return false;
    ++after.key.started;
    if (chargeDelta(*before, after))
        return false;
    for (const auto field : {&DiskCharges::read, &DiskCharges::written, &DiskCharges::reads, &DiskCharges::writes,
                             &DiskCharges::flushes}) {
        after = *before;
        --(after.total.*field);
        if (chargeDelta(*before, after))
            return false;
    }
    return true;
}

class Samples {
    windows::detail::ProcessSnapshot snapshot_;
    std::array<SnapshotProcess, 2048> rows_;
    unsigned build_ = windows::detail::systemBuild();

  public:
    std::optional<ProcessCharges> self() {
        const auto count = snapshot_.read(rows_);
        if (!count || *count > rows_.size())
            return {};
        const auto rows = std::span(rows_).first(*count);
        const auto it = std::ranges::find(rows, GetCurrentProcessId(), [](const auto& row) { return row.key.pid; });
        return it == rows.end() ? std::nullopt : it->charges(build_);
    }
};

// The existing fixture verifies the file identity, contents, extents and writer
// lifetime. The extra bytes in this mapping let the original writer report its
// own before/after counters even when it exits before the next 100 ms scan.
struct Trial {
    DiskReference ref;
    DiskCharges writer;
    bool measured{};
};
static_assert(offsetof(Trial, ref) == 0);
struct UnmapTrial {
    void operator()(Trial* trial) const {
        UnmapViewOfFile(trial);
    }
};
using View = std::unique_ptr<Trial, UnmapTrial>;
View mapTrial(HANDLE mapping) {
    return View(static_cast<Trial*>(MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, sizeof(Trial))));
}

int writer(std::string_view mapping, std::string_view file) {
    const auto trial = mapTrial(parseHandle(mapping));
    if (!trial)
        return 2;
    Samples samples;
    const auto before = samples.self();
    if (!before || writeChild(mapping, file))
        return 1;
    const auto after = samples.self();
    if (!after)
        return 1;
    const auto delta = chargeDelta(*before, *after);
    if (!delta)
        return 1;
    trial->writer = *delta;
    trial->measured = true;
    return 0;
}

void report(const DiskCharges& delta) {
    std::printf(",%llu,%llu,%llu,%llu,%llu", delta.read, delta.written, delta.reads, delta.writes, delta.flushes);
}

bool compare(char a, char b) {
    const auto first = binding(a), second = binding(b);
    if (!first || !second || first->disk == second->disk)
        return false;
    DeviceNames names;
    IoSampler sampler(names);
    TrackingSources sources;
    sources.disks.set();
    IoCounters disks, networks;
    Samples samples;
    if (!samples.self() || !sampler.coverage().diskCountersAvailable)
        return false;
    std::printf("build=%u\n", windows::detail::systemBuild());
    std::puts("disk,mode,file_bytes,holder_read,holder_write,holder_reads,holder_writes,holder_flushes,"
              "writer_read,writer_write,writer_reads,writer_writes,writer_flushes,device_read,device_write");
    struct Mode {
        const char* name;
        bool cached;
        Writeback writeback;
    };
    constexpr Mode modes[]{{"direct", false, Writeback::none},
                           {"cached", true, Writeback::none},
                           {"holder-wait", true, Writeback::waitWithWriter},
                           {"writer-exit", true, Writeback::flushAfterExit},
                           {"writer-exit-wait", true, Writeback::waitAfterExit}};
    for (const auto mode : modes) {
        for (const auto drive : {a, b}) {
            const auto& device = drive == a ? *first : *second;
            std::size_t slot{};
            while (slot < names.disks.size() && sampler.diskNumberAt(slot) != device.disk)
                ++slot;
            if (slot == names.disks.size())
                return false;
            auto mapping = windows::detail::ownHandle(
                CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Trial), nullptr));
            const auto view = mapTrial(mapping.get());
            if (!view)
                return false;
            std::construct_at(view.get());
            auto& ref = view->ref;
            ref.privateDirectory = true;
            ref.writeback = mode.writeback;
            ref.device = device;
            sampler.read(sources, disks, networks);
            const auto physical = disks[slot];
            const auto before = samples.self();
            if (!before || !physical || !exerciseFile(ref, mapping.get(), drive, smallBytes, mode.cached)) {
                std::fprintf(stderr, "Disk %lu %s stage %u failed, error %lu\n", device.disk, mode.name, ref.stage,
                             GetLastError());
                return false;
            }
            const auto after = samples.self();
            sampler.read(sources, disks, networks);
            const auto& end = disks[slot];
            if (!after || !end || physical->identity != end->identity || physical->generation != end->generation ||
                physical->read > end->read || physical->written > end->written ||
                sampler.diskNumberAt(slot) != device.disk || binding(drive) != device ||
                (separateWriter(mode.writeback) &&
                 (!view->measured || ref.writerExited > ref.flushBegin || !ref.writer.pid)))
                return false;
            const auto delta = chargeDelta(*before, *after);
            if (!delta)
                return false;
            std::printf("%lu,%s,%u", device.disk, mode.name, ref.length);
            report(*delta);
            if (view->measured)
                report(view->writer);
            else
                std::printf(",,,,,");
            std::printf(",%llu,%llu\n", end->read - physical->read, end->written - physical->written);
            std::fflush(stdout);
        }
    }
    return true;
}
} // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--self-test")
        return selfTest() ? 0 : 1;
    if (argc == 4 && std::string_view(argv[1]) == "--disk-fill")
        return writer(argv[2], argv[3]);
    if (argc == 4 && std::string_view(argv[1]) == "--compare" && std::string_view(argv[2]).size() == 1 &&
        std::string_view(argv[3]).size() == 1)
        return compare(argv[2][0], argv[3][0]) ? 0 : 1;
    std::fputs("Use --self-test or --compare C E with two distinct fixed NTFS disks. "
               "Compares new 4 MiB delete-on-close files without tracing.\n",
               stderr);
    return 2;
}
