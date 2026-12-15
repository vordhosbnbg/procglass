#pragma once
#include "collect/windows/TraceLifetimes.hpp"
#include "windowsTraceChurn.hpp"

#include <cstdio>

namespace procglass::windows::probe {
// These references are collected by the controller. The ETW consumer never
// reads them. Close the original handles once checked to permit real ID reuse.
struct ProcessReference {
    Identity identity;
    LONGLONG before, created, after;
};
struct ReferenceWorkload {
    static constexpr unsigned target = 100;
    std::array<ProcessReference, target> references{};
    std::array<Worker, 2> active{};
    unsigned completed{};
    ThreadTrial threads;

    bool tick() {
        for (auto& worker : active) {
            if (!worker.identity.pid)
                continue;
            worker.poll(500);
            if (!worker.valid())
                return false;
            references[completed++] = {worker.identity, worker.before, worker.created, worker.after};
            worker = Worker{};
        }
        if (completed < target) {
            for (auto& worker : active)
                if (worker.start())
                    return false;
        }
        for (unsigned i = 0; i < 20 && threads.launched < ThreadTrial::target; ++i)
            if (!threads.launch())
                return false;
        return true;
    }
};

// Feed both reconstructions the identical decoded stream. A late loss report
// in the second copy tests recovery without intentionally dropping system data.
struct Reconstruction {
    TraceLifetimes clean, interrupted;
    TraceGap hole{};
    unsigned skipped{};

    void begin(LONGLONG from, LONGLONG until, LONGLONG frequency) {
        clean.reset(from, until);
        interrupted.reset(from, until);
        hole = {from + frequency * 2, from + frequency * 3};
        skipped = 0;
    }
    void record(TraceBoundary boundary) {
        clean.record(boundary);
        interrupted.record(boundary);
    }
    bool finish() {
        if (skipped) {
            clean.invalidate(TraceFailure::schema);
            interrupted.invalidate(TraceFailure::schema);
        }
        interrupted.gap(hole);
        return clean.finish() == TraceFailure::none && interrupted.finish() == TraceFailure::none;
    }

    // Only consult the reference brackets after both sets of intervals are
    // fixed. A recovered thread must fit its bracket without another candidate.
    std::optional<TraceLifetime> thread(DWORD pid, DWORD tid, LONGLONG before, LONGLONG after) const {
        const auto all = clean.lifetimes();
        const auto it = std::lower_bound(
            all.begin(), all.end(), std::pair{tid, before}, [](const TraceLifetime& life, auto needle) {
                return !life.tid || std::pair{static_cast<DWORD>(life.tid), life.begin} < needle;
            });
        if (it == all.end() || it->tid != tid || it->pid != pid || it->end > after)
            return {};
        const auto next = it + 1;
        if (next != all.end() && next->tid == tid && next->begin <= after)
            return {};
        return *it;
    }

    struct Results {
        unsigned matched{}, beforeLoss{}, rejected{}, recovered{}, reusedPids{}, reusedTids{};
    };
    Results checkProcesses(std::span<const ProcessReference> workers) const {
        Results result;
        for (std::size_t i = 0; i < workers.size(); ++i) {
            const auto& ref = workers[i];
            const auto [pid, tid] = ref.identity;
            const auto process = clean.processAt(pid, ref.created);
            const auto initial = thread(pid, tid, ref.before, ref.after);
            if (!process || process->begin < ref.before || process->end > ref.after || !initial ||
                clean.ownerAt(tid, initial->begin) != process)
                continue;
            ++result.matched;
            const auto prior = workers.first(i);
            result.reusedPids += std::ranges::any_of(prior, [&](const auto& w) { return w.identity.pid == pid; });
            result.reusedTids += std::ranges::any_of(
                prior, [&](const auto& w) { return w.identity.tid == tid && w.identity.pid != pid; });
            const auto captured = interrupted.processAt(pid, ref.created);
            const auto owner = interrupted.ownerAt(tid, initial->begin);
            if (process->begin < hole.end && process->end >= hole.begin) {
                result.rejected += !captured && !owner;
            } else if (captured == process && owner == process) {
                if (process->end < hole.begin)
                    ++result.beforeLoss;
                else
                    ++result.recovered;
            }
        }
        return result;
    }

    bool verify(ReferenceWorkload& workload, std::FILE* output) {
        const auto started = ticks();
        const auto valid = finish();
        const auto stopped = ticks();
        std::fprintf(output, "schema_skips=%u trace_error=%u replay_error=%u finalized_ticks=%lld lifetimes=%zu\n",
                     skipped, unsigned(clean.failure()), unsigned(interrupted.failure()), stopped - started,
                     clean.lifetimes().size());
        if (!valid)
            return false;
        const auto result = checkProcesses(std::span(workload.references).first(workload.completed));
        auto& threads = workload.threads;
        unsigned matched{};
        for (const auto& ref : std::span(threads.references).first(threads.launched)) {
            const auto life = thread(threads.pid, ref.tid, ref.before, ref.after);
            // The probe predates this trace. Claiming its process generation
            // from the thread PID alone is an attribution error.
            if (life && !clean.ownerAt(ref.tid, life->begin))
                ++matched;
        }
        const auto repeats = threads.check().reused;
        interrupted.invalidate(TraceFailure::unlocatedLoss);
        const bool cleared = interrupted.lifetimes().empty();
        std::fprintf(output,
                     "workers=%u owner_matches=%u reused_pids=%u cross_process_tids=%u "
                     "threads=%u thread_matches=%u reused_tids=%u "
                     "before_gap=%u rejected=%u recovered=%u unknown_loss_cleared=%d\n",
                     workload.completed, result.matched, result.reusedPids, result.reusedTids, threads.launched,
                     matched, repeats, result.beforeLoss, result.rejected, result.recovered, int(cleared));
        return workload.completed == ReferenceWorkload::target && result.matched == workload.completed &&
               threads.launched == ThreadTrial::target && matched == threads.launched && cleared && result.beforeLoss &&
               result.rejected && result.recovered &&
               result.beforeLoss + result.rejected + result.recovered == result.matched;
    }
};
} // namespace procglass::windows::probe
