#include "core/WorkloadHistory.hpp"
#include <atomic>

namespace procglass {
namespace {
std::string_view basename(std::string_view path) {
    return path.substr(path.rfind('/') + 1);
}
template <class T> void copySuffix(const std::vector<T>& source, std::vector<T>& destination) {
    if (source.size() <= destination.size())
        destination.resize(source.size());
    else
        destination.insert(destination.end(), source.begin() + destination.size(), source.end());
}
} // namespace
std::string_view SubjectInfo::name() const {
    if (kind == SubjectKind::cgroup)
        return cgroup == "/" ? std::string_view{"System"} : basename(cgroup);
    if (!executable.empty() && !executableClipped)
        return basename(executable);
    return command.empty() ? std::string_view{"Process"} : command;
}
std::string_view SubjectInfo::unit() const {
    std::string_view path = cgroup;
    while (!path.empty()) {
        auto name = basename(path);
        if (name.ends_with(".service") || name.ends_with(".scope"))
            return name;
        const auto slash = path.rfind('/');
        if (slash == path.npos)
            break;
        path = path.substr(0, slash);
    }
    return {};
}
WorkloadHistory::WorkloadHistory(unsigned capacity, unsigned serviceCapacity)
    : serviceCapacity_(std::clamp(serviceCapacity, 1u, fastFrameLimit)) {
    processes_.frames.resize(std::clamp(capacity, 1u, fastFrameLimit));
    // Grow the catalog on discovery. Spare slots retain their bounded strings for future identities.
    free_.reserve(catalogLimit);
}
unsigned WorkloadHistory::FrameSeries::publishTo(FrameSeries& destination) const {
    destination.frames.resize(frames.size());
    unsigned copied = 0;
    auto i = first;
    for (std::size_t n = 0; n < count; ++n) {
        const auto& src = frames[i];
        auto& dst = destination.frames[i];
        if (src.id != dst.id) {
            dst = src;
            copied += static_cast<unsigned>(src.samples.size());
        } else {
            // Same scan, possibly clipped or published while still growing.
            copied += static_cast<unsigned>(src.samples.size() - std::min(src.samples.size(), dst.samples.size()));
            copySuffix(src.samples, dst.samples);
            copySuffix(src.devices, dst.devices);
            dst.begin = src.begin;
            dst.end = src.end;
            dst.coverage = src.coverage;
        }
        if (++i == frames.size())
            i = 0;
    }
    destination.first = first;
    destination.count = count;
    destination.current = current;
    destination.revision = revision;
    return copied;
}
unsigned WorkloadHistory::publishTo(WorkloadHistory& destination) const {
    if (this == &destination)
        return 0;
    destination.subjects_ = subjects_;
    destination.references_ = references_;
    destination.free_ = free_;
    const auto copied = processes_.publishTo(destination.processes_) + services_.publishTo(destination.services_);
    destination.latest_ = latest_;
    destination.publicationId_ = publicationId_;
    destination.nextSerial_ = nextSerial_;
    destination.writing_ = writing_;
    destination.serviceCapacity_ = serviceCapacity_;
    destination.writer_.owned = false;
    return copied;
}
const WorkloadHistory::FrameSeries& WorkloadHistory::series(SubjectKind kind) const {
    return kind == SubjectKind::cgroup ? services_ : processes_;
}
std::size_t WorkloadHistory::frameCapacity(SubjectKind kind) const {
    return series(kind).frames.size();
}
std::size_t WorkloadHistory::frameCount(SubjectKind kind) const {
    return series(kind).count;
}
std::uint64_t WorkloadHistory::frameRevision(SubjectKind kind) const {
    return series(kind).revision;
}
const WorkFrame& WorkloadHistory::frame(std::size_t chronological, SubjectKind kind) const {
    return series(kind).frame(chronological);
}
const WorkFrame* WorkloadHistory::at(Milliseconds time, SubjectKind kind) const {
    const auto& source = series(kind);
    std::size_t lo = 0, hi = source.count;
    while (lo < hi) {
        const auto mid = lo + (hi - lo) / 2;
        if (source.frame(mid).end <= time)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo < source.count && source.frame(lo).begin <= time ? &source.frame(lo) : nullptr;
}
SubjectSlot WorkloadHistory::owningUnit(SubjectSlot group) const {
    for (; group != noSubject; group = metadata(group).parent) {
        const auto& path = metadata(group).cgroup;
        if (path.ends_with(".service") || path.ends_with(".scope"))
            return group;
    }
    return noSubject;
}
bool WorkloadHistory::contains(SubjectRef ref) const {
    return ref.slot < subjects_.size() && ref.serial && subjects_[ref.slot].ref == ref;
}
void WorkloadHistory::release(SubjectSlot slot) {
    while (slot != noSubject && --references_[slot] == 0) {
        auto& info = subjects_[slot];
        info.ref = {};
        free_.push_back(slot);
        slot = info.parent;
    }
}
void WorkloadHistory::removeOldest(FrameSeries& series) {
    auto& old = series.frames[series.first];
    for (const auto& item : old.samples)
        release(item.subject);
    old.samples.clear();
    old.devices.clear();
    series.first = (series.first + 1) % series.frames.size();
    --series.count;
}
void WorkloadHistory::expire(FrameSeries& series, Milliseconds cutoff) {
    while (series.count && series.frame(0).end <= cutoff)
        removeOldest(series);
    if (series.count) {
        auto& first = series.frames[series.first];
        first.begin = std::max(first.begin, cutoff);
    }
}
WorkFrame& WorkloadHistory::currentFrame() {
    auto& current = writing_ == SubjectKind::process ? processes_ : services_;
    return current.frames[current.current];
}
void WorkloadHistory::identifyFrame(WorkFrame& frame) {
    static std::atomic_uint64_t next{1};
    frame.id = publicationId_ = next.fetch_add(1, std::memory_order_relaxed);
    writer_.owned = true;
}
void WorkloadHistory::beginFrame(Milliseconds begin, Milliseconds end, SubjectKind kind) {
    latest_ = std::max(latest_, end);
    const auto cutoff = latest_ - retention;
    expire(processes_, cutoff);
    expire(services_, cutoff);
    writing_ = kind;
    auto& source = kind == SubjectKind::process ? processes_ : services_;
    if (source.frames.empty())
        source.frames.resize(serviceCapacity_);
    if (source.count == source.frames.size())
        removeOldest(source);
    source.current = (source.first + source.count) % source.frames.size();
    ++source.count;
    ++source.revision;
    auto& latest = currentFrame();
    identifyFrame(latest);
    latest.begin = std::min(end, std::max(begin, cutoff));
    latest.end = end;
    latest.coverage = {};
}
WorkCoverage& WorkloadHistory::coverage() {
    auto& frame = currentFrame();
    if (!writer_.owned)
        identifyFrame(frame);
    return frame.coverage;
}
SubjectSlot WorkloadHistory::create(SubjectKind kind, SubjectSlot parent, LaneBoundary boundary) {
    SubjectSlot slot;
    if (!free_.empty()) {
        slot = free_.back();
        free_.pop_back();
    } else {
        if (subjects_.size() == catalogLimit) {
            ++coverage().omitted;
            return noSubject;
        }
        slot = static_cast<SubjectSlot>(subjects_.size());
        subjects_.emplace_back();
        references_.push_back(0);
    }
    auto& info = subjects_[slot];
    info.ref = {slot, nextSerial_++};
    info.kind = kind;
    info.parent = parent;
    info.boundary = boundary;
    info.lane = parent != noSubject && boundary == LaneBoundary::inherited ? subjects_[parent].lane : slot;
    info.first = info.last = currentFrame().end;
    info.invocationObserved.reset();
    info.process = {};
    info.parentPid = 0;
    info.groupId = 0;
    info.command.clear();
    info.executable.clear();
    info.arguments.clear();
    info.cgroup.clear();
    info.executableClipped = info.argumentsClipped = info.reparented = false;
    if (parent != noSubject)
        ++references_[parent];
    return slot;
}
void WorkloadHistory::updateAncestry(SubjectSlot slot, SubjectSlot parent, LaneBoundary boundary) {
    auto& subject = subjects_[slot];
    if (subject.parent != parent) {
        if (parent != noSubject)
            ++references_[parent];
        if (subject.parent != noSubject)
            release(subject.parent);
        subject.parent = parent;
    }
    subject.boundary = boundary;
    subject.lane = parent != noSubject && boundary == LaneBoundary::inherited ? subjects_[parent].lane : slot;
}
void WorkloadHistory::record(DeviceContributors contributors) {
    auto& frame = currentFrame();
    auto& devices = frame.devices;
    // At most one ranked summary per disk and two per graphics adapter in a scan.
    if (devices.size() < DeviceNames::maxIoDevices + 2 * GpuPercentages::capacity) {
        if (!writer_.owned)
            identifyFrame(frame);
        devices.push_back(std::move(contributors));
    }
}
void WorkloadHistory::record(WorkSample sample) {
    if (sample.subject == noSubject)
        return;
    auto& f = currentFrame();
    if (f.samples.size() == samplesPerFrame) {
        ++f.coverage.omitted;
        return;
    }
    if (!writer_.owned)
        identifyFrame(f);
    ++references_[sample.subject];
    subjects_[sample.subject].last = f.end;
    f.samples.push_back(sample);
}
} // namespace procglass
