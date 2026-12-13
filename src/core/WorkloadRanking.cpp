#include "core/WorkloadRanking.hpp"
#include <cmath>

namespace procglass {
namespace {
double measurement(const WorkSample& sample, Resource resource) {
    switch (resource) {
    case Resource::cpu:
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
    return scope.resource == Resource::disk ? SubjectKind::cgroup : SubjectKind::process;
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
    if (usesGpuAdapter(scope.resource) || (scope.resource == Resource::disk && scope.device != primaryIoDevice)) {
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
    if (!scoped)
        totals_.assign(work.slots(), noReading);
    const bool cpuJobs = !scoped && scope.resource == Resource::cpu;
    if (cpuJobs)
        leaders_.assign(work.slots(), {});
    static_assert(WorkloadHistory::samplesPerFrame <= UINT16_MAX);
    for (std::size_t i = 0; i < frame.samples.size(); ++i) {
        const auto& sample = frame.samples[i];
        const auto& m = work.metadata(sample.subject);
        const auto amount = measurement(sample, scope.resource);
        if (!std::isfinite(amount))
            continue;
        if (scoped) {
            if (m.kind != work.metadata(scope.lane.slot).kind ||
                (m.kind == SubjectKind::process ? m.lane : work.owningUnit(sample.subject)) != scope.lane.slot ||
                (scope.member.serial && m.ref != scope.member))
                continue;
            // Job I/O includes waited-for children, so only the root accounts for whole-job storage.
            if (scope.resource == Resource::disk && m.kind == SubjectKind::process && !scope.member.serial &&
                m.ref != scope.lane)
                continue;
            list_.add({m.ref, amount});
        } else {
            const auto lane = owner(work, sample.subject, scope.resource);
            if (lane == noSubject)
                continue;
            totals_[lane] = std::fmax(0., totals_[lane]) + amount;
            if (cpuJobs && amount > 0) {
                auto& leader = leaders_[lane];
                if (leader.subject == noSubject ||
                    ranksBefore({m.ref, amount},
                                {work.metadata(leader.subject).ref, frame.samples[leader.sample].cpuCores}))
                    leader = {sample.subject, static_cast<std::uint16_t>(i)};
            }
        }
    }
    if (!scoped)
        for (SubjectSlot slot = 0; slot < totals_.size(); ++slot)
            list_.add({work.metadata(slot).ref, totals_[slot]});
    return list_;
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
                              Milliseconds from, Milliseconds to, Resource resource) {
    if (revision_ == work.publicationId() && latest_ == latest && requestedFrom_ == from && requestedTo_ == to &&
        resource_ == resource)
        return;
    const bool rebuildOwners = work.publicationId() != revision_ || resource_ != resource;
    revision_ = work.publicationId();
    latest_ = latest;
    requestedFrom_ = from;
    requestedTo_ = to;
    resource_ = resource;
    const auto kind = contributorKind(work, {resource});
    if (from == to) {
        if (const auto* frame = work.at(from, kind)) {
            from = frame->begin;
            to = frame->end;
        }
        if (from == to)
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
    if (rebuildOwners) {
        owners_.assign(work.slots(), noSubject);
        for (SubjectSlot slot = 0; slot < work.slots(); ++slot)
            owners_[slot] = procglass::owner(work, slot, resource);
    }
    totals_.assign(work.slots(), 0);
    if (to <= from || resource == Resource::network || usesGpuAdapter(resource))
        return;
    for (std::size_t i = 0; i < work.frameCount(kind); ++i) {
        const auto& f = work.frame(i, kind);
        const auto overlap = std::min(to, f.end) - std::max(from, f.begin);
        if (overlap.count() <= 0)
            continue;
        if ((resource == Resource::disk && f.coverage.groupScan) ||
            (resource != Resource::disk && f.coverage.processScan))
            observed_ += overlap;
        const double seconds = overlap.count() / 1000.;
        for (const auto& sample : f.samples) {
            const auto lane = owners_[sample.subject];
            if (lane == noSubject)
                continue;
            const auto value = measurement(sample, resource);
            if (std::isfinite(value))
                totals_[lane] += value * seconds;
        }
    }
    for (SubjectSlot slot = 0; slot < totals_.size(); ++slot) {
        if (totals_[slot] <= 0)
            continue;
        const auto amount = resource == Resource::memory ? totals_[slot] * 1000. / (to - from).count() : totals_[slot];
        ranked_.push_back({work.metadata(slot).ref, amount});
        attributed_ += amount;
    }
    std::ranges::sort(ranked_, ranksBefore);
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
