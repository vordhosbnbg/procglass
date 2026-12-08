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
    return command;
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
WorkloadHistory::WorkloadHistory(unsigned capacity) : frames_(std::clamp(capacity, 1u, fastFrameLimit)) {
    // Grow the catalog on discovery. Spare slots retain their bounded strings for future identities.
    free_.reserve(catalogLimit);
}
unsigned WorkloadHistory::publishTo(WorkloadHistory& destination) const {
    if (this == &destination)
        return 0;
    destination.subjects_ = subjects_;
    destination.references_ = references_;
    destination.free_ = free_;
    destination.frames_.resize(frames_.size());
    unsigned copied = 0;
    for (std::size_t i = 0; i < frames_.size(); ++i) {
        const auto& src = frames_[i];
        auto& dst = destination.frames_[i];
        if (src.id != dst.id) {
            dst = src;
            copied += static_cast<unsigned>(src.samples.size());
        } else {
            // Same scan, possibly clipped, expired or published while still growing.
            copied += static_cast<unsigned>(src.samples.size() - std::min(src.samples.size(), dst.samples.size()));
            copySuffix(src.samples, dst.samples);
            copySuffix(src.devices, dst.devices);
            dst.begin = src.begin;
            dst.end = src.end;
            dst.coverage = src.coverage;
        }
    }
    destination.first_ = first_;
    destination.count_ = count_;
    destination.current_ = current_;
    destination.revision_ = revision_;
    destination.nextSerial_ = nextSerial_;
    destination.writer_.owned = false;
    return copied;
}
const WorkFrame* WorkloadHistory::at(Milliseconds time) const {
    std::size_t lo = 0, hi = count_;
    while (lo < hi) {
        const auto mid = lo + (hi - lo) / 2;
        if (frame(mid).end <= time)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo < count_ && frame(lo).begin <= time ? &frame(lo) : nullptr;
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
void WorkloadHistory::removeOldest() {
    auto& old = frames_[first_];
    for (const auto& item : old.samples)
        release(item.subject);
    old.samples.clear();
    old.devices.clear();
    first_ = (first_ + 1) % frames_.size();
    --count_;
}
void WorkloadHistory::identifyFrame() {
    static std::atomic_uint64_t next{1};
    frames_[current_].id = next.fetch_add(1, std::memory_order_relaxed);
    writer_.owned = true;
}
void WorkloadHistory::beginFrame(Milliseconds begin, Milliseconds end) {
    const auto cutoff = end - retention;
    while (count_ && (frame(0).end <= cutoff || count_ == frames_.size()))
        removeOldest();
    current_ = (first_ + count_) % frames_.size();
    ++count_;
    auto& latest = frames_[current_];
    identifyFrame();
    latest.begin = std::max(begin, cutoff);
    latest.end = end;
    latest.coverage = {};
    if (count_ > 1)
        frames_[first_].begin = std::max(frames_[first_].begin, cutoff);
    ++revision_;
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
    info.first = info.last = frames_[current_].end;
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
void WorkloadHistory::record(DeviceContributors contributors) {
    auto& devices = frames_[current_].devices;
    // At most one ranked summary per disk and two per graphics adapter in a scan.
    if (devices.size() < DeviceNames::maxIoDevices + 2 * GpuPercentages::capacity) {
        if (!writer_.owned)
            identifyFrame();
        devices.push_back(std::move(contributors));
    }
}
void WorkloadHistory::record(WorkSample sample) {
    if (sample.subject == noSubject)
        return;
    auto& f = frames_[current_];
    if (f.samples.size() == samplesPerFrame) {
        ++f.coverage.omitted;
        return;
    }
    if (!writer_.owned)
        identifyFrame();
    ++references_[sample.subject];
    subjects_[sample.subject].last = f.end;
    f.samples.push_back(sample);
}
} // namespace procglass
