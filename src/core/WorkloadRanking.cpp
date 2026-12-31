#include "core/WorkloadRanking.hpp"
#include <cmath>

namespace procglass {
namespace {
// Windows reports user and kernel CPU time in 100 ns units. Recover the integral
// count before adding rates from different workers so equal work stays tied.
constexpr double windowsTicksPerSecond = 10000000.;
double scanTicks(const WorkFrame& frame) {
    return frame.observedPeriod.count() * (windowsTicksPerSecond / 1000.);
}
double measurement(const WorkSample& sample, Resource resource, CpuMetric cpu, WorkloadCounterSource source) {
    switch (resource) {
    case Resource::cpu:
        if (cpu == CpuMetric::cycles) {
            const auto delta = sample.cpuCycles(source);
            return delta ? static_cast<double>(*delta) : noReading;
        }
        return sample.cpuCores;
    case Resource::disk:
        return sample.readRate + sample.writeRate;
    case Resource::memory:
        return sample.residentBytes;
    default:
        return noReading;
    }
}
SubjectSlot owner(const WorkloadHistory& work, SubjectSlot slot, Resource resource) {
    const auto& m = work.metadata(slot);
    if (!m.ref.serial)
        return noSubject;
    if (resource == Resource::disk && m.kind == SubjectKind::cgroup)
        return work.owningUnit(slot);
    if (resource != Resource::disk && m.kind == SubjectKind::process)
        return m.lane;
    return noSubject;
}
bool ranksBefore(const Contribution& a, const Contribution& b) {
    return a.amount != b.amount ? a.amount > b.amount : a.subject.serial < b.subject.serial;
}
// Identity gives a stable display order, never evidence of a larger measurement.
void considerWorker(const WorkloadHistory& work, JobLeader& leader, Contribution candidate, double previous,
                    std::uint16_t index = 0) {
    if (leader.subject == noSubject || candidate.amount > previous) {
        leader = {candidate.subject.slot, index, false};
    } else if (candidate.amount == previous && candidate.subject.slot != leader.subject) {
        leader.tied = true;
        if (candidate.subject.serial < work.metadata(leader.subject).ref.serial)
            leader = {candidate.subject.slot, index, true};
    }
}
} // namespace
void ContributorList::add(Contribution item) {
    if (!std::isfinite(item.amount))
        return;
    measured = true;
    if (item.amount <= 0)
        return;
    const auto pos = std::lower_bound(ranked.begin(), ranked.begin() + count, item, ranksBefore);
    if (pos == ranked.end())
        return;
    count = std::min<unsigned>(count + 1, ranked.size());
    std::move_backward(pos, ranked.begin() + count - 1, ranked.begin() + count);
    *pos = item;
}
SubjectKind contributorKind(const WorkloadHistory& work, ContributorScope scope) {
    if (work.contains(scope.lane))
        return work.metadata(scope.lane.slot).kind;
    return scope.resource == Resource::disk && scope.io == IoScope::device ? SubjectKind::cgroup : SubjectKind::process;
}
void MemoryContributors::reset(std::size_t slots) {
    totals_.assign(slots, {});
    observed_ = {};
    partial_ = {};
    estimated_ = false;
}

void MemoryContributors::add(const WorkloadHistory& work, const WorkFrame& frame, Milliseconds overlap, SubjectRef lane,
                             SubjectRef member) {
    if (!frame.coverage.processScan || overlap.count() <= 0)
        return;
    std::array<bool, 2> measured{};
    for (const auto& sample : frame.samples) {
        const auto& meta = work.metadata(sample.subject);
        if (meta.kind != SubjectKind::process || meta.lane == noSubject ||
            (lane.serial && (meta.lane != lane.slot || (member.serial && meta.ref != member))))
            continue;
        auto& row = totals_[lane.serial ? sample.subject : meta.lane];
        const std::array values{sample.residentBytes, sample.swapBytes(frame.coverage.source)};
        for (unsigned i = 0; i < values.size(); ++i) {
            if (!std::isfinite(values[i])) {
                // Kernel threads have no address space.
                partial_[i] |= !i || sample.residentBytes != 0;
                continue;
            }
            auto& total = row[i];
            total.byteMs += values[i] * overlap.count();
            if (total.lastEnd != frame.end) {
                total.duration += overlap;
                total.lastEnd = frame.end;
            }
            measured[i] = true;
        }
    }
    for (unsigned i = 0; i < measured.size(); ++i) {
        if (measured[i])
            observed_[i] += overlap;
        partial_[i] |= frame.coverage.missedProcesses || frame.coverage.omitted;
    }
    estimated_ |= measured[1] && frame.coverage.source == WorkloadCounterSource::bpf;
}

double MemoryContributors::value(SubjectSlot slot, MemoryMetric metric) const {
    if (slot >= totals_.size())
        return noReading;
    const auto& value = totals_[slot][static_cast<unsigned>(metric)];
    return value.duration.count() ? value.byteMs / value.duration.count() : noReading;
}

const ContributorList& HoverContributors::prepare(const WorkloadHistory& work, const WorkFrame& frame,
                                                  ContributorScope scope) {
    if (history_ == &work && revision_ == work.publicationId() && frameId_ == frame.id && scope_ == scope)
        return list_;
    history_ = &work;
    revision_ = work.publicationId();
    frameId_ = frame.id;
    scope_ = scope;
    list_ = {};
    leaders_.clear();
    const bool cycles = scope.cpu == CpuMetric::cycles;
    if (cycles && (scope.resource != Resource::cpu || frame.coverage.source != WorkloadCounterSource::windows ||
                   !frame.coverage.processScan || frame.observedPeriod.count() <= 0))
        return list_;
    if (scope.io == IoScope::allInterfaces)
        return list_; // Independent windows require a NetworkFrame.
    const bool charges = scope.io == IoScope::allDisks;
    if (charges) {
        if (scope.resource != Resource::disk || scope.device != primaryIoDevice || !frame.coverage.diskCharges)
            return list_;
        list_.partial = frame.coverage.partialDiskCharges();
    }
    const bool transfers = jobTransfers(frame, scope);
    if (!charges && !transfers && scope.resource == Resource::disk &&
        frame.coverage.source == WorkloadCounterSource::windows)
        return list_;
    if (!transfers &&
        (usesGpuAdapter(scope.resource) || (scope.resource == Resource::disk && scope.device != primaryIoDevice))) {
        const auto it = std::ranges::find_if(frame.devices, [&](const auto& source) {
            return source.resource == scope.resource && source.device == scope.device;
        });
        if (it != frame.devices.end())
            list_ = it->list;
        return list_;
    }
    const bool scoped = scope.lane.serial;
    if (scoped && (!work.contains(scope.lane) || (scope.member.serial && !work.contains(scope.member))))
        return list_;
    if (scope.resource == Resource::memory && frame.coverage.source != WorkloadCounterSource::windows) {
        memory_.reset(work.slots());
        memory_.add(work, frame, frame.end - frame.begin, scope.lane, scope.member);
        for (SubjectSlot slot = 0; slot < work.slots(); ++slot)
            list_.add({work.metadata(slot).ref, memory_.value(slot, scope.memory)});
        list_.partial = list_.measured && memory_.partial(scope.memory);
        return list_;
    }
    if (!scoped)
        totals_.assign(work.slots(), noReading);
    const bool windows = frame.coverage.source == WorkloadCounterSource::windows;
    const bool jobs = !scoped && (transfers || charges || scope.resource == Resource::cpu ||
                                  (windows && scope.resource == Resource::memory));
    const bool processMetric = windows && (scope.resource == Resource::cpu || scope.resource == Resource::memory);
    if (processMetric)
        list_.partial = frame.coverage.partialProcesses(scope.resource, cycles);
    if (jobs)
        leaders_.assign(work.slots(), {});
    const auto& coverage = frame.coverage.transfers;
    const auto slot = coverage.slot(scope.resource, scope.device);
    const bool network = scope.resource == Resource::network;
    if (transfers) {
        list_.measured = true;
        list_.partial = (network ? coverage.partialInterfaces : coverage.partialDisks)[slot];
    }
    static_assert(WorkloadHistory::samplesPerFrame <= UINT16_MAX && WorkloadHistory::transfersPerFrame <= UINT16_MAX);
    const double fraction = cycles ? double((frame.end - frame.begin).count()) / frame.observedPeriod.count() : 1.;
    const auto amountAt = [&](std::size_t i) {
        return transfers ? frame.transfers[i].rate()
                         : measurement(frame.samples[i], scope.resource, scope.cpu, frame.coverage.source) * fraction;
    };
    const auto count = transfers ? frame.transfers.size() : frame.samples.size();
    for (std::size_t i = 0; i < count; ++i) {
        if (transfers && (frame.transfers[i].device != slot || frame.transfers[i].network != network))
            continue;
        const auto subject = transfers ? frame.transfers[i].subject : frame.samples[i].subject;
        const auto& m = work.metadata(subject);
        const auto amount = amountAt(i);
        if (!std::isfinite(amount)) {
            list_.partial |= processMetric;
            continue;
        }
        if (scoped) {
            if (m.kind != work.metadata(scope.lane.slot).kind ||
                (m.kind == SubjectKind::process ? m.lane : work.owningUnit(subject)) != scope.lane.slot ||
                (scope.member.serial && m.ref != scope.member))
                continue;
            // Linux task I/O can include waited-for children. Windows charges belong to each worker.
            if (!charges && scope.resource == Resource::disk && m.kind == SubjectKind::process &&
                !scope.member.serial && m.ref != scope.lane)
                continue;
            list_.add({m.ref, amount});
        } else {
            const auto lane = transfers || charges ? m.lane : owner(work, subject, scope.resource);
            if (lane == noSubject)
                continue;
            totals_[lane] = std::fmax(0., totals_[lane]) + amount;
            if (jobs && amount > 0) {
                auto& leader = leaders_[lane];
                considerWorker(work, leader, {m.ref, amount},
                               leader.subject == noSubject ? 0. : amountAt(leader.sample),
                               static_cast<std::uint16_t>(i));
            }
        }
    }
    if (!scoped) {
        const auto ticks = windows && scope.resource == Resource::cpu && !cycles ? scanTicks(frame) : 0.;
        for (SubjectSlot slot = 0; slot < totals_.size(); ++slot) {
            const auto value = totals_[slot];
            list_.add({work.metadata(slot).ref, ticks > 0 ? std::round(value * ticks) / ticks : value});
        }
    }
    return list_;
}
const ContributorList& HoverContributors::prepareNetwork(const WorkloadHistory& work, const NetworkFrame& frame,
                                                         SubjectRef lane) {
    const ContributorScope scope{.resource = Resource::network, .lane = lane, .io = IoScope::allInterfaces};
    if (history_ == &work && revision_ == work.publicationId() && frameId_ == frame.id && scope_ == scope)
        return list_;
    history_ = &work;
    revision_ = work.publicationId();
    frameId_ = frame.id;
    scope_ = scope;
    list_ = {};
    leaders_.clear();
    if (lane.serial && !work.contains(lane))
        return list_;
    const auto* stored = work.network().at(frame.begin);
    if (!stored || *stored != frame)
        return list_;
    list_.measured = !lane.serial && frame.measured;
    list_.partial = frame.partial();
    list_.omitted = frame.omitted;
    if (!lane.serial) {
        totals_.assign(work.slots(), 0);
        leaders_.assign(work.slots(), {});
    }
    const auto parts = work.charges(frame);
    const auto rate = [&](unsigned i) {
        return (i < parts[0].size() ? parts[0][i] : parts[1][i - parts[0].size()]).rate();
    };
    static_assert(WorkloadHistory::samplesPerFrame <= UINT16_MAX);
    std::uint16_t index{};
    for (const auto part : parts)
        for (const auto& charge : part) {
            const auto& m = work.metadata(charge.subject);
            if (lane.serial) {
                if (m.lane == lane.slot)
                    list_.add({m.ref, charge.rate()});
            } else {
                totals_[m.lane] += charge.rate();
                auto& leader = leaders_[m.lane];
                considerWorker(work, leader, {m.ref, charge.rate()},
                               leader.subject == noSubject ? 0. : rate(leader.sample), index);
            }
            ++index;
        }
    if (!lane.serial)
        for (SubjectSlot slot = 0; slot < totals_.size(); ++slot)
            if (totals_[slot] > 0)
                list_.add({work.metadata(slot).ref, totals_[slot]});
    return list_;
}

const NetworkCharge* HoverContributors::networkLeader(const WorkloadHistory& work, const NetworkFrame& frame,
                                                      SubjectSlot root) const {
    if (history_ != &work || revision_ != work.publicationId() || frameId_ != frame.id ||
        scope_.io != IoScope::allInterfaces || root >= leaders_.size() || leaders_[root].subject == noSubject)
        return nullptr;
    const auto parts = work.charges(frame);
    const auto index = leaders_[root].sample;
    if (index >= parts[0].size() + parts[1].size())
        return nullptr;
    return index < parts[0].size() ? &parts[0][index] : &parts[1][index - parts[0].size()];
}

const ContributorList& HoverContributors::prepareDevice(const WorkloadHistory& work, const DeviceWorkFrame& frame,
                                                        ContributorScope scope, ClientMetric metric) {
    // The two GPU signals have the same timestamp and lifetime checks. Rank them in
    // one pass so changing sections never evicts the other result from the cache.
    const auto& result = metric == ClientMetric::memoryActivity ? memoryActivity_ : list_;
    if (history_ == &work && revision_ == work.publicationId() && frameId_ == frame.id && scope_ == scope)
        return result;
    history_ = &work;
    revision_ = work.publicationId();
    frameId_ = frame.id;
    scope_ = scope;
    list_ = {};
    leaders_.clear();
    memoryActivity_ = {};
    if (!work.contains(scope.resource, scope.device, frame))
        return result;
    list_.measured = frame.available && frame.complete && !frame.count;
    list_.partial = frame.available && !frame.complete;
    list_.omitted = frame.omitted;
    memoryActivity_ = scope.resource == Resource::gpu ? list_ : ContributorList{};
    if (!frame.available)
        return result;
    const auto add = [&](ContributorList& list, SubjectSlot subject, double amount) {
        if (!std::isfinite(amount)) {
            list.partial = true;
            ++list.omitted;
        } else if (subject == noSubject)
            ++list.unresolved;
        else
            list.add({work.metadata(subject).ref, amount});
    };
    for (auto part : work.clients(scope.resource, scope.device, frame))
        for (const auto& client : part) {
            add(list_, client.subject, client.amount);
            if (scope.resource == Resource::gpu)
                add(memoryActivity_, client.subject,
                    client.memoryPercent <= 100 ? client.memoryPercent / 100. : noReading);
        }
    return result;
}

void WorkloadRanking::prepare(const WorkloadHistory& work, const HardwareHistory& hardware, Milliseconds latest,
                              Milliseconds from, Milliseconds to, Resource resource, std::size_t device, IoScope io,
                              CpuMetric cpu, MemoryMetric memory) {
    if (revision_ == work.publicationId() && latest_ == latest && requestedFrom_ == from && requestedTo_ == to &&
        resource_ == resource && device_ == device && io_ == io && cpu_ == cpu && memoryMetric_ == memory)
        return;
    // A selection uses one accounting source. Never add unit and process bytes for the same disk.
    bool transfers = false;
    const bool charges = io == IoScope::allDisks;
    const bool network = io == IoScope::allInterfaces;
    const bool point = from == to;
    if (io == IoScope::device && (resource == Resource::disk || resource == Resource::network)) {
        for (auto i = work.firstEndingAfter(from); i < work.frameCount(); ++i) {
            const auto& frame = work.frame(i);
            if (point ? frame.begin > from : frame.begin >= to)
                break;
            if (frame.coverage.transfers.covers(resource, device)) {
                transfers = true;
                break;
            }
        }
    }
    const bool rebuildOwners =
        work.publicationId() != revision_ || resource_ != resource || transfers_ != transfers || io_ != io;
    const bool cycles = cpu == CpuMetric::cycles;
    cpu_ = cpu;
    memoryMetric_ = memory;
    hasCycles_ = estimatedCycles_ = false;
    io_ = io;
    transfers_ = transfers;
    partial_ = false;
    device_ = device;
    revision_ = work.publicationId();
    latest_ = latest;
    requestedFrom_ = from;
    requestedTo_ = to;
    resource_ = resource;
    const auto kind = transfers || charges ? SubjectKind::process : contributorKind(work, {resource});
    if (point && network) {
        if (const auto* frame = work.network().at(from)) {
            from = frame->begin;
            to = frame->end;
        }
    } else if (point) {
        if (const auto* frame = work.at(from, kind)) {
            from = frame->begin;
            to = frame->end;
        }
        if (from == to && !charges && !cycles)
            if (const auto* interval = hardware.at(from)) {
                from = interval->begin;
                to = interval->end;
            }
    }
    from_ = from;
    to_ = to;
    observed_ = {};
    attributed_ = 0;
    machine_ = noReading;
    ranked_.clear();
    leaders_.clear();
    members_.clear();
    workerTotals_.clear();
    if (rebuildOwners) {
        owners_.assign(work.slots(), noSubject);
        for (SubjectSlot slot = 0; slot < work.slots(); ++slot)
            owners_[slot] = procglass::owner(work, slot, transfers || charges ? Resource::cpu : resource);
    }
    if (resource == Resource::memory && !work.hasWindowsProcesses()) {
        memory_.reset(work.slots());
        if (to <= from)
            return;
        for (auto i = work.firstEndingAfter(from); i < work.frameCount(); ++i) {
            const auto& frame = work.frame(i);
            if (frame.begin >= to)
                break;
            memory_.add(work, frame, std::min(frame.end, to) - std::max(frame.begin, from));
        }
        observed_ = memory_.observed(memory);
        partial_ = observed_ < to - from || memory_.partial(memory);
        for (SubjectSlot slot = 0; slot < work.slots(); ++slot) {
            const auto amount = memory_.value(slot, memory);
            if (amount > 0) {
                ranked_.push_back({work.metadata(slot).ref, amount});
                attributed_ += amount;
            }
        }
        std::ranges::sort(ranked_, ranksBefore);
        return;
    }
    totals_.assign(work.slots(), 0);
    if (to <= from || usesGpuAdapter(resource) ||
        (cycles && (resource != Resource::cpu || !work.hasWindowsProcesses())) ||
        (network && (resource != Resource::network || device != primaryIoDevice)) ||
        (charges && (resource != Resource::disk || device != primaryIoDevice)) ||
        (!transfers && io == IoScope::device &&
         (resource == Resource::network ||
          (resource == Resource::disk && (device != primaryIoDevice || work.hasWindowsProcesses())))))
        return;
    const bool processMetric =
        work.hasWindowsProcesses() && (resource == Resource::cpu || resource == Resource::memory);
    const bool cpuTime = processMetric && resource == Resource::cpu && !cycles;
    if (network || charges || processMetric)
        leaders_.assign(work.slots(), {});
    if (network || charges)
        members_.assign(work.slots(), {});
    if (processMetric)
        workerTotals_.assign(work.slots(), 0);
    if (network) {
        for (auto part : work.network().intervals(from, to))
            for (const auto& frame : part) {
                const auto overlap = std::min(to, frame.end) - std::max(from, frame.begin);
                partial_ |= frame.partial();
                if (!frame.measured)
                    continue;
                observed_ += overlap;
                const auto weight = point ? 1. : overlap.count() / 1000.;
                for (auto values : work.charges(frame))
                    for (const auto& charge : values) {
                        auto& member = members_[charge.subject];
                        member.input += charge.received * weight;
                        member.output += charge.sent * weight;
                    }
            }
        partial_ |= observed_ < to - from;
    }
    for (auto i = work.firstEndingAfter(from, kind); !network && i < work.frameCount(kind); ++i) {
        const auto& f = work.frame(i, kind);
        if (f.begin >= to)
            break;
        const auto overlap = std::min(to, f.end) - std::max(from, f.begin);
        if (overlap.count() <= 0)
            continue;
        if (transfers) {
            const auto& coverage = f.coverage.transfers;
            if (!coverage.covers(resource, device))
                continue;
            observed_ += overlap;
            const auto slot = coverage.slot(resource, device);
            const bool nic = resource == Resource::network;
            partial_ |= (nic ? coverage.partialInterfaces : coverage.partialDisks)[slot];
            for (const auto& pair : f.transfers)
                if (pair.network == nic && pair.device == slot && owners_[pair.subject] != noSubject)
                    totals_[owners_[pair.subject]] += pair.rate() * (overlap.count() / 1000.);
            continue;
        }
        if (charges) {
            if (!f.coverage.diskCharges)
                continue;
            observed_ += overlap;
            partial_ |= f.coverage.partialDiskCharges();
        } else if (processMetric) {
            if (!f.coverage.processScan ||
                ((cycles || cpuTime) &&
                 (f.coverage.source != WorkloadCounterSource::windows || f.observedPeriod.count() <= 0)))
                continue;
            partial_ |= f.coverage.partialProcesses(resource, cycles);
        } else if ((resource == Resource::disk && f.coverage.groupScan) ||
                   (resource != Resource::disk && f.coverage.processScan))
            observed_ += overlap;
        bool measured = false;
        const auto ticks = cpuTime ? scanTicks(f) : 0.;
        const double weight = (cycles || cpuTime) ? double(overlap.count()) / f.observedPeriod.count()
                              : charges && point  ? 1.
                                                  : overlap.count() / 1000.;
        for (const auto& sample : f.samples) {
            const auto lane = owners_[sample.subject];
            if (lane == noSubject)
                continue;
            if (processMetric && resource == Resource::cpu && !hasCycles_ && sample.cpuCycles(f.coverage.source))
                hasCycles_ = true;
            const auto value = measurement(sample, resource, cpu, f.coverage.source);
            if (processMetric) {
                if (std::isfinite(value)) {
                    workerTotals_[sample.subject] += (cpuTime ? std::round(value * ticks) : value) * weight;
                    measured = true;
                } else
                    partial_ = true;
            } else if (charges && std::isfinite(value)) {
                auto& member = members_[sample.subject];
                member.input += sample.readRate * weight;
                member.output += sample.writeRate * weight;
            } else if (std::isfinite(value))
                totals_[lane] += value * weight;
        }
        if (measured) {
            observed_ += overlap;
            estimatedCycles_ |= cycles && overlap != f.observedPeriod;
        }
    }
    if (processMetric && observed_ < to - from)
        partial_ = true;
    const auto memberValue = [&](SubjectSlot slot) {
        return processMetric ? workerTotals_[slot] : members_[slot].total();
    };
    for (SubjectSlot slot = 0; slot < leaders_.size(); ++slot) {
        const auto value = memberValue(slot);
        const auto lane = owners_[slot];
        if (value <= 0 || lane == noSubject)
            continue;
        totals_[lane] += value;
        auto& leader = leaders_[lane];
        considerWorker(work, leader, {work.metadata(slot).ref, value},
                       leader.subject == noSubject ? 0. : memberValue(leader.subject));
    }
    for (SubjectSlot slot = 0; slot < totals_.size(); ++slot) {
        if (totals_[slot] <= 0)
            continue;
        const auto duration = processMetric ? observed_ : to - from;
        const auto amount = resource == Resource::memory ? totals_[slot] * 1000. / duration.count()
                            : cpuTime                    ? totals_[slot] / windowsTicksPerSecond
                                                         : totals_[slot];
        ranked_.push_back({work.metadata(slot).ref, amount});
        attributed_ += amount;
    }
    std::ranges::sort(ranked_, ranksBefore);
    if (cycles)
        return; // Hardware CPU totals are measured in core-seconds.
    if (transfers || charges) {
        if (work.hasWindowsProcesses() && observed_ < to - from)
            partial_ = true;
        return; // Charges, socket payload and submitted bytes need not equal hardware totals.
    }
    if (resource == Resource::cpu || resource == Resource::disk) {
        const auto summary =
            summarizeHardware(hardware, resource == Resource::cpu ? Metric::cores : Metric::diskRead, from, to);
        if (summary.covered != to - from)
            return;
        if (resource == Resource::cpu)
            machine_ = summary.integral;
        else {
            const auto written = summarizeHardware(hardware, Metric::diskWrite, from, to);
            if (written.covered == to - from)
                machine_ = summary.integral + written.integral;
        }
    }
}
} // namespace procglass
