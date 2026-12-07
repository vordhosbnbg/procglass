#include "core/WorkloadRanking.hpp"
#include <cmath>

namespace procglass {
namespace {
SubjectSlot owningUnit(const WorkloadHistory& work, SubjectSlot slot) {
    for (; slot != noSubject; slot = work.metadata(slot).parent) {
        const auto& group = work.metadata(slot);
        if (group.cgroup.ends_with(".service") || group.cgroup.ends_with(".scope"))
            return slot;
    }
    return noSubject;
}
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
} // namespace

void WorkloadRanking::prepare(const WorkloadHistory& work, const HardwareHistory& hardware, Milliseconds latest,
                              Milliseconds from, Milliseconds to, Resource resource) {
    if (revision_ == work.revision() && latest_ == latest && requestedFrom_ == from && requestedTo_ == to &&
        resource_ == resource)
        return;
    const bool rebuildOwners = work.revision() != revision_ || resource_ != resource;
    revision_ = work.revision();
    latest_ = latest;
    requestedFrom_ = from;
    requestedTo_ = to;
    resource_ = resource;
    if (from == to) {
        for (std::size_t n = 0; n < work.frameCount(); ++n) {
            const auto& f = work.frame(n);
            if (f.begin <= from && from < f.end) {
                from = f.begin;
                to = f.end;
                break;
            }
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
        for (SubjectSlot slot = 0; slot < work.slots(); ++slot) {
            const auto& m = work.metadata(slot);
            if (!m.ref.serial)
                continue;
            if (resource == Resource::disk && m.kind == SubjectKind::cgroup)
                owners_[slot] = owningUnit(work, slot);
            else if (resource != Resource::disk && m.kind == SubjectKind::process)
                owners_[slot] = m.lane;
        }
    }
    totals_.assign(work.slots(), 0);
    if (to <= from || resource == Resource::network)
        return;
    for (std::size_t i = 0; i < work.frameCount(); ++i) {
        const auto& f = work.frame(i);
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
    std::ranges::sort(ranked_, [](const Contribution& a, const Contribution& b) {
        return a.amount != b.amount ? a.amount > b.amount : a.subject.serial < b.subject.serial;
    });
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
