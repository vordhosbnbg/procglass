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
    bool before{}, after{};
};

inline bool stableCounters(const DeviceCounters& first, const DeviceCounters& last) {
    return first.identity == last.identity && first.generation == last.generation && last.read >= first.read &&
           last.written >= first.written;
}

// The writer is known from the controlled workload. Physical issuer identity
// is obtained independently from the transfer and its lifetime evidence.
struct WritebackCheck {
    TraceLifetime writer{};
    DWORD writerTid{};
    std::uint64_t byWriter{}, byHolder{}, byOther{}, otherRundown{}, unknown{};
    std::uint64_t duringWrite{}, deferred{}, duringFlush{}, afterExit{};
    LONGLONG earliest{};
    void add(const DiskTransfer& io, const DiskReference& ref, const TraceLifetime& holder, DWORD holderTid,
             std::uint64_t bytes) {
        if (io.join != DiskJoin::attributed || io.issued < ref.writeBegin) {
            unknown += bytes;
            return;
        }
        if (io.pid == writer.pid && io.processStart == writer.begin && io.tid == writerTid)
            byWriter += bytes;
        else if (io.pid == holder.pid && io.processStart == holder.begin && io.tid == holderTid)
            byHolder += bytes;
        else {
            byOther += bytes;
            if (io.usedRundown)
                otherRundown += bytes;
        }
        if (io.issued < ref.writeEnd)
            duringWrite += bytes;
        else if (io.issued < ref.flushBegin)
            deferred += bytes;
        else
            duringFlush += bytes;
        if (io.issued >= writer.end)
            afterExit += bytes;
        if (!earliest || io.issued < earliest)
            earliest = io.issued;
    }
};

// Compare the physical address range to the independently measured file
// extents. Count each 512-byte sector only once to expose holes and repeats.
struct DirectionCheck {
    std::uint64_t total{}, file{}, issuer{}, wrongOwner{}, unresolved{};
    std::bitset<largeBytes / 512> covered;
    bool add(const DiskTransfer& io, const DiskReference& ref, const TraceLifetime& process, DWORD tid,
             WritebackCheck* writeback = nullptr) {
        if (io.completed < ref.writeBegin || io.completed > ref.flushEnd)
            return true;
        std::uint64_t logical{};
        for (const auto& range : std::span(ref.layout.ranges).first(ref.layout.count)) {
            const auto first = std::max(range.begin, io.offset);
            const auto last = std::min(range.end, io.offset + io.bytes);
            if (last > first) {
                const auto length = last - first;
                file += length;
                if (writeback)
                    writeback->add(io, ref, process, tid, length);
                else if (io.join != DiskJoin::attributed)
                    unresolved += length;
                else if (io.pid != process.pid || io.processStart != process.begin || io.tid != tid)
                    wrongOwner += length;
                if (writeback ||
                    (io.join == DiskJoin::attributed && io.pid == process.pid && io.processStart == process.begin &&
                     io.tid == tid && io.issued >= (io.write ? ref.writeBegin : ref.readBegin) &&
                     io.completed <= (io.write ? ref.flushEnd : ref.readEnd))) {
                    const auto offset = logical + (first - range.begin);
                    if (offset % 512 || length % 512 || offset + length > largeBytes)
                        return false;
                    if (!writeback)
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

enum class DiskScenario { standard, boundaries, writeback };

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

    DiskScenario scenario{};
    Writeback writeback{};
    unsigned processSnapshots[2]{}, threadSnapshots[2]{};
    bool rundown() const {
        return scenario != DiskScenario::standard;
    }
    bool startWorker(unsigned i) {
        auto& t = targets[i];
        return t.worker.start(t.drive, t.device, (trial + i) % 2 ? smallBytes : largeBytes, cached, t.before, t.after,
                              writeback);
    }
    bool prepare(char a, char b, unsigned index, std::FILE* report, DiskScenario mode = DiskScenario::standard) {
        scenario = mode;
        output = report;
        trial = index;
        cached = (!rundown() && trial % 3 == 0) || scenario == DiskScenario::writeback;
        if (scenario == DiskScenario::writeback) {
            constexpr std::array phases{Writeback::waitWithWriter, Writeback::flushAfterExit, Writeback::waitAfterExit};
            writeback = phases[(trial - 1) % phases.size()];
        }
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
        if (targets[0].device.disk == targets[1].device.disk || !sampler.coverage().diskCountersAvailable)
            return false;
        if (scenario == DiskScenario::boundaries) {
            // Each disk sees all four combinations in four trials.
            for (unsigned i = 0; i < targets.size(); ++i) {
                auto& t = targets[i];
                t.before = (trial + i) % 2 != 0;
                t.after = trial <= 2 ? !t.before : t.before;
                if (t.before && !startWorker(i))
                    return false;
            }
        }
        return true;
    }
    void begin(LONGLONG origin, LONGLONG hz) {
        from = origin;
        frequency = hz;
        recording.reset(from, from + 10 * frequency, from + (rundown() ? 11 : 10) * frequency);
    }
    void lifetime(const EVENT_RECORD& record, bool process) {
        const auto opcode = record.EventHeader.EventDescriptor.Opcode;
        const bool snapshot = opcode == EVENT_TRACE_TYPE_DC_START || opcode == EVENT_TRACE_TYPE_DC_END;
        if (snapshot && !rundown())
            return;
        const bool start = opcode == EVENT_TRACE_TYPE_START || opcode == EVENT_TRACE_TYPE_DC_START;
        if (!snapshot && !start && opcode != EVENT_TRACE_TYPE_END)
            return;
        unsigned skipped{};
        const auto owner = decodeLifetime(record, process, skipped);
        if (skipped || (owner.pid && !process && !owner.tid)) {
            recording.invalidate(TraceFailure::schema);
            return;
        }
        if (!owner.pid)
            return;
        if (snapshot)
            ++(process ? processSnapshots : threadSnapshots)[start ? 0 : 1];
        recording.record({record.EventHeader.TimeStamp.QuadPart, owner.pid, owner.tid, start, snapshot});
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
                if (t.before)
                    InterlockedExchange(&t.worker.reference->run, 1);
                else if (!startWorker(i))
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
        if (!w.child.valid() || !w.reference || w.reference->stage != 7 || w.reference->device != target.device ||
            (target.before && w.child.created >= from))
            return false;
        const auto& ref = *w.reference;
        const auto [pid, tid] = w.child.identity;
        const auto& trace = recording.lifetimes();
        const auto process = trace.processAt(pid, ref.writeBegin);
        const auto thread = trace.threadAt(tid, ref.writeBegin);
        if (rundown())
            std::fprintf(output,
                         "binding=%u existing=%d surviving=%d process_seen=%d thread_seen=%d "
                         "process_dc_start=%d process_dc_end=%d thread_dc_start=%d thread_dc_end=%d\n",
                         index, int(target.before), int(target.after), int(bool(process)), int(bool(thread)),
                         int(process && process->startRundown), int(process && process->endRundown),
                         int(thread && thread->startRundown), int(thread && thread->endRundown));
        if (!process || !thread || process->startRundown != target.before || process->endRundown != target.after ||
            thread->startRundown != target.before || thread->endRundown != target.after ||
            (!target.before && process->begin > w.child.created))
            return false;
        if (process->begin < w.child.before || process->end > w.child.after ||
            trace.ownerAt(tid, ref.writeBegin) != process || trace.ownerAt(tid, ref.flushEnd) != process ||
            ref.writeBegin < counterBegin || ref.flushEnd >= counterEnd || ref.writeBegin >= ref.writeEnd ||
            ref.writeEnd > ref.readBegin || ref.readBegin >= ref.readEnd || ref.readEnd > ref.flushEnd)
            return false;
        WritebackCheck evidence{*process, tid};
        if (ref.writeback != writeback || ref.flushBegin < ref.readEnd || ref.flushBegin > ref.flushEnd)
            return false;
        if (separateWriter(writeback)) {
            const auto writer = trace.ownerAt(ref.writer.tid, ref.writeBegin);
            if (!writer || writer->pid != ref.writer.pid || writer->begin < ref.writerBefore ||
                writer->begin > ref.writerCreated || writer->end > ref.writerExited || writer->startRundown ||
                writer->endRundown || ref.writerExited > ref.readBegin ||
                trace.ownerAt(ref.writer.tid, ref.writeEnd) != writer || writer->pid == pid)
                return false;
            evidence.writer = *writer;
            evidence.writerTid = ref.writer.tid;
        }
        std::array<DirectionCheck, 2> check{};
        for (const auto& io : recording.transfers()) {
            if (io.disk != target.device.disk || io.completed < counterBegin || io.completed >= counterEnd)
                continue;
            auto& direction = check[io.write];
            direction.total += io.bytes;
            if (!direction.add(io, ref, *process, tid, io.write && writeback != Writeback::none ? &evidence : nullptr))
                return false;
        }
        if (writeback != Writeback::none) {
            const auto& writes = check[1];
            const bool covered = writes.file == w.expected && writes.covered.count() * 512 == w.expected;
            exact = exact && covered && !evidence.unknown;
            const auto millis = [&](LONGLONG tick) { return 1000. * (tick - ref.writeEnd) / frequency; };
            std::fprintf(output,
                         "target=%u disk=%lu mode=%u requested=%u extents=%u pdh_read=%llu etw_read=%llu "
                         "file_read=%llu pdh_write=%llu etw_write=%llu file_write=%llu unique_bytes=%zu "
                         "writer_bytes=%llu holder_bytes=%llu other_bytes=%llu other_rundown=%llu "
                         "unknown_bytes=%llu during_write=%llu deferred=%llu during_flush=%llu "
                         "after_exit=%llu exit_ms=%.3f flush_ms=%.3f first_issue_ms=%.3f covered=%d\n",
                         index, target.device.disk, unsigned(writeback), w.expected, ref.layout.count,
                         target.last.read - target.first.read, check[0].total, check[0].file,
                         target.last.written - target.first.written, writes.total, writes.file,
                         writes.covered.count() * 512, evidence.byWriter, evidence.byHolder, evidence.byOther,
                         evidence.otherRundown, evidence.unknown, evidence.duringWrite, evidence.deferred,
                         evidence.duringFlush, evidence.afterExit, millis(evidence.writer.end), millis(ref.flushBegin),
                         evidence.earliest ? millis(evidence.earliest) : 0., int(covered));
            return true;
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
        for (auto& t : targets)
            if (!t.worker.finish())
                return false;
        if (unsupported)
            recording.invalidate(TraceFailure::schema);
        const auto failure = recording.finish();
        unsigned attributed{}, missing{}, conflicts{}, unknownThread{}, unknownOwner{}, snapshotOwners{};
        for (const auto& io : recording.transfers()) {
            switch (io.join) {
            case DiskJoin::attributed:
                ++attributed;
                snapshotOwners += io.usedRundown;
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
        if (rundown())
            std::fprintf(output,
                         "process_dc_starts=%u process_dc_ends=%u thread_dc_starts=%u thread_dc_ends=%u "
                         "snapshot_owners=%u\n",
                         processSnapshots[0], processSnapshots[1], threadSnapshots[0], threadSnapshots[1],
                         snapshotOwners);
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
