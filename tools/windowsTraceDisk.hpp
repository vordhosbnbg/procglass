#pragma once
#include "collect/windows/DiskEventDecoder.hpp"
#include "collect/windows/IoSampler.hpp"
#include "windowsDiskFixture.hpp"

#include <bitset>
#include <cstdio>

namespace procglass::windows::probe {
struct DiskTarget {
    char drive{};
    VolumeBinding device;
    std::size_t slot{};
    DeviceCounters first{}, last{};
    DiskWorker worker;
};

inline bool stableCounters(const DeviceCounters& first, const DeviceCounters& last) {
    return first.identity == last.identity && first.generation == last.generation && last.read >= first.read &&
           last.written >= first.written;
}

// Compare the physical address range to the independently measured file
// extents. Count each 512-byte sector only once to expose holes and repeats.
struct DirectionCheck {
    std::uint64_t total{}, file{}, issuer{}, wrongOwner{}, unresolved{};
    std::bitset<largeBytes / 512> covered;
    bool add(const DiskTransfer& io, const DiskReference& ref, const TraceLifetime& process, DWORD tid) {
        if (io.completed < ref.writeBegin || io.completed > ref.flushEnd)
            return true;
        std::uint64_t logical{};
        for (const auto& range : std::span(ref.layout.ranges).first(ref.layout.count)) {
            const auto first = std::max(range.begin, io.offset);
            const auto last = std::min(range.end, io.offset + io.bytes);
            if (last > first) {
                const auto length = last - first;
                file += length;
                if (io.join != DiskJoin::attributed)
                    unresolved += length;
                else if (io.pid != process.pid || io.processStart != process.begin || io.tid != tid)
                    wrongOwner += length;
                else if (io.issued >= (io.write ? ref.writeBegin : ref.readBegin) &&
                         io.completed <= (io.write ? ref.flushEnd : ref.readEnd)) {
                    const auto offset = logical + (first - range.begin);
                    if (offset % 512 || length % 512 || offset + length > largeBytes)
                        return false;
                    issuer += length;
                    for (auto sector = offset / 512; sector < (offset + length) / 512; ++sector)
                        covered.set(static_cast<std::size_t>(sector));
                }
            }
            logical += range.end - range.begin;
        }
        return true;
    }
    bool exact(unsigned expected) const {
        return file == expected && issuer == expected && covered.count() * 512 == expected;
    }
};

struct DiskTrial {
    DeviceNames names;
    IoSampler sampler{names};
    TrackingSources sources;
    std::array<DiskTarget, 2> targets{};
    TraceDiskIo recording;
    LONGLONG from{}, frequency{}, counterBegin{}, counterEnd{};
    unsigned starts{}, completions{}, unsupported{}, otherDisk{}, trial{};
    bool cached{}, launched{}, sampled{}, exact{true};
    std::FILE* output{};

    bool prepare(char a, char b, unsigned index, std::FILE* report) {
        output = report;
        trial = index;
        cached = trial % 3 == 0;
        targets[0].drive = a;
        targets[1].drive = b;
        for (auto& target : targets) {
            const auto device = binding(target.drive);
            if (!device)
                return false;
            target.device = *device;
            for (target.slot = 0; target.slot < names.disks.size(); ++target.slot)
                if (sampler.diskNumberAt(target.slot) == device->disk)
                    break;
            if (target.slot == names.disks.size())
                return false;
            sources.disks.set(target.slot);
        }
        return targets[0].device.disk != targets[1].device.disk && sampler.coverage().diskCountersAvailable;
    }
    void begin(LONGLONG origin, LONGLONG hz) {
        from = origin;
        frequency = hz;
        recording.reset(from, from + 10 * frequency);
    }
    void observe(const EVENT_RECORD& record) {
        DiskEvent event;
        switch (decodeDisk(record, event)) {
        case DiskDecode::decoded:
            starts += event.start;
            completions += !event.start;
            recording.disk(event);
            break;
        case DiskDecode::unsupported:
            if (!unsupported)
                firstBad = record.EventHeader.EventDescriptor.Version;
            ++unsupported;
            break;
        case DiskDecode::other:
            ++otherDisk;
            break;
        }
    }
    unsigned firstBad{};
    bool sample(bool first) {
        IoCounters disks, networks;
        const auto start = ticks();
        sampler.read(sources, disks, networks);
        const auto stamp = start + (ticks() - start) / 2;
        for (auto& target : targets) {
            const auto& counters = disks[target.slot];
            if (!counters || sampler.diskNumberAt(target.slot) != target.device.disk ||
                binding(target.drive) != target.device)
                return false;
            if (first)
                target.first = *counters;
            else if (!stableCounters(target.first, *counters))
                return false;
            target.last = *counters;
        }
        (first ? counterBegin : counterEnd) = stamp;
        return true;
    }
    bool tick(LONGLONG now) {
        const auto elapsed = now - from;
        if (!counterBegin && elapsed >= frequency / 2 && !sample(true))
            return false;
        if (!launched && elapsed >= frequency) {
            for (unsigned i = 0; i < targets.size(); ++i) {
                auto& t = targets[i];
                const auto length = (trial + i) % 2 ? smallBytes : largeBytes;
                if (!t.worker.start(t.drive, t.device, length, cached))
                    return false;
            }
            launched = true;
        }
        if (launched) {
            for (auto& t : targets) {
                auto& child = t.worker.child;
                child.poll();
                if (child.after && !child.valid()) {
                    std::fprintf(output, "worker_failed=1 stage=%u\n", t.worker.reference->stage);
                    return false;
                }
            }
        }
        if (!sampled && elapsed >= 9 * frequency)
            sampled = sample(false);
        return elapsed < 9 * frequency || sampled;
    }
    bool verifyTarget(const DiskTarget& target, unsigned index) {
        const auto& w = target.worker;
        if (!w.child.valid() || !w.reference || w.reference->stage != 7 || w.reference->device != target.device)
            return false;
        const auto& ref = *w.reference;
        const auto [pid, tid] = w.child.identity;
        const auto& trace = recording.lifetimes();
        const auto process = trace.processAt(pid, w.child.created);
        if (!process || process->begin < w.child.before || process->end > w.child.after ||
            trace.ownerAt(tid, ref.writeBegin) != process || trace.ownerAt(tid, ref.flushEnd) != process ||
            ref.writeBegin < counterBegin || ref.flushEnd >= counterEnd || ref.writeBegin >= ref.writeEnd ||
            ref.writeEnd > ref.readBegin || ref.readBegin >= ref.readEnd || ref.readEnd > ref.flushEnd)
            return false;
        std::array<DirectionCheck, 2> check{};
        for (const auto& io : recording.transfers()) {
            if (io.disk != target.device.disk || io.completed < counterBegin || io.completed >= counterEnd)
                continue;
            auto& direction = check[io.write];
            direction.total += io.bytes;
            if (!direction.add(io, ref, *process, tid))
                return false;
        }
        for (unsigned i = 0; i < 2; ++i) {
            const auto& c = check[i];
            const auto pdh = i ? target.last.written - target.first.written : target.last.read - target.first.read;
            const bool match = c.exact(w.expected);
            exact = exact && match;
            std::fprintf(output,
                         "target=%u disk=%lu write=%u requested=%u extents=%u pdh_bytes=%llu etw_bytes=%llu "
                         "file_bytes=%llu issuer_bytes=%llu unique_bytes=%zu wrong_owner_bytes=%llu "
                         "unresolved_bytes=%llu exact=%d\n",
                         index, target.device.disk, i, w.expected, ref.layout.count, pdh, c.total, c.file, c.issuer,
                         c.covered.count() * 512, c.wrongOwner, c.unresolved, int(match));
        }
        return true;
    }
    bool verify() {
        if (unsupported)
            recording.invalidate(TraceFailure::schema);
        const auto failure = recording.finish();
        unsigned attributed{}, missing{}, conflicts{}, unknownThread{}, unknownOwner{};
        for (const auto& io : recording.transfers()) {
            switch (io.join) {
            case DiskJoin::attributed:
                ++attributed;
                break;
            case DiskJoin::missingStart:
                ++missing;
                break;
            case DiskJoin::conflict:
                ++conflicts;
                break;
            case DiskJoin::unknownThread:
                ++unknownThread;
                break;
            case DiskJoin::unknownOwner:
                ++unknownOwner;
                break;
            }
        }
        std::fprintf(output,
                     "disk_starts=%u disk_completions=%u other_disk=%u unsupported=%u bad_version=%u "
                     "trace_error=%u owned=%u missing_init=%u conflicts=%u unknown_tid=%u unknown_owner=%u "
                     "counter_ms=%.3f\n",
                     starts, completions, otherDisk, unsupported, firstBad, unsigned(failure), attributed, missing,
                     conflicts, unknownThread, unknownOwner, 1000. * (counterEnd - counterBegin) / frequency);
        if (!launched || !sampled || failure != TraceFailure::none || !starts || !completions ||
            recording.transfers().size() != completions)
            return false;
        for (unsigned i = 0; i < targets.size(); ++i)
            if (!verifyTarget(targets[i], i))
                return false;
        return true;
    }
};
} // namespace procglass::windows::probe
