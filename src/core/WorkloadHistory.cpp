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
std::uint64_t nextPublication() {
    static std::atomic_uint64_t next{1};
    return next.fetch_add(1, std::memory_order_relaxed);
}
constexpr unsigned windowsMemoryCapacity(unsigned frames) {
    // Dedicated memory follows every process deadline. WDDM engine activity
    // stays at one second, so it only needs the original 16,384-value ring.
    return std::max(8192u, frames * 32);
}
static_assert((windowsMemoryCapacity(WorkloadHistory::fastFrameLimit) + 16384) * sizeof(DeviceClientValue) <=
              2 * 1024 * 1024);
std::size_t deviceIndex(Resource resource, std::size_t slot) {
    return slot + (resource == Resource::vram ? GpuPercentages::capacity : 0);
}
template <class T> std::array<std::span<T>, 2> ringValues(std::span<T> values, std::uint64_t first, std::size_t count) {
    if (!count)
        return {};
    const auto offset = first % values.size();
    const auto tail = std::min(count, values.size() - offset);
    return {values.subspan(offset, tail), values.first(count - tail)};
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
    const bool sameCapacity = destination.frames.size() == frames.size();
    if (!sameCapacity) {
        destination.frames.resize(frames.size());
        destination.sampleCapacity = destination.transferCapacity = 0;
    }
    if (sampleCapacity)
        destination.reserveSamples(sampleCapacity);
    destination.reserveTransfers(transferCapacity);
    unsigned copied = 0;
    const auto copyFrame = [&](std::size_t i) {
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
            copySuffix(src.transfers, dst.transfers);
            dst.begin = src.begin;
            dst.end = src.end;
            dst.coverage = src.coverage;
        }
    };
    // A globally unique ID at the previous writer position proves shared history.
    // Revisit that scan (possibly still growing) and the oldest (possibly clipped).
    // Only completed frames strictly between them are immutable.
    std::size_t start = 0;
    if (sameCapacity && revision >= destination.revision) {
        const auto added = revision - destination.revision;
        if (added < count && count - added <= destination.count) {
            const auto prior = count - added - 1;
            if (prior > 1 && (first + prior) % frames.size() == destination.current &&
                frames[destination.current].id == destination.frames[destination.current].id) {
                copyFrame(first);
                start = prior;
            }
        }
    }
    auto i = start ? destination.current : first;
    for (auto n = start; n < count; ++n) {
        copyFrame(i);
        if (++i == frames.size())
            i = 0;
    }
    destination.first = first;
    destination.count = count;
    destination.current = current;
    destination.revision = revision;
    return copied;
}
void WorkloadHistory::FrameSeries::reserveSamples(std::size_t count) {
    if (count <= sampleCapacity)
        return;
    for (auto& frame : frames)
        frame.samples.reserve(count);
    sampleCapacity = count;
}
void WorkloadHistory::FrameSeries::reserveTransfers(std::size_t count) {
    if (count <= transferCapacity)
        return;
    transferCapacity =
        std::min<std::size_t>(transfersPerFrame, std::max({std::size_t{4}, count, 2 * transferCapacity}));
    for (auto& frame : frames)
        frame.transfers.reserve(transferCapacity);
}
void WorkloadHistory::ensureProcessFrames(unsigned count) {
    count = std::min(count, fastFrameLimit);
    auto& series = processes_;
    if (count <= series.frames.size())
        return;
    std::rotate(series.frames.begin(), series.frames.begin() + series.first, series.frames.end());
    series.first = 0;
    series.current = series.count ? series.count - 1 : 0;
    const auto oldSize = series.frames.size();
    series.frames.resize(count);
    for (auto& frame : std::span(series.frames).subspan(oldSize)) {
        frame.samples.reserve(series.sampleCapacity);
        frame.transfers.reserve(series.transferCapacity);
    }
    const auto capacity = windowsMemoryCapacity(count);
    for (auto& device : std::span(deviceClients_).subspan(deviceIndex(Resource::vram, 0))) {
        auto& values = device.values;
        if (values.empty() || values.size() >= capacity)
            continue;
        // A retained frame stores absolute sequence numbers. Re-map just
        // its live values to the new modulus, including a wrapped suffix.
        std::vector<DeviceClientValue> larger(capacity);
        const auto frames = device.frames.intervals()[0];
        if (!frames.empty())
            for (auto i = frames.front().firstSample; i < device.nextValue; ++i)
                larger[i % capacity] = values[i % values.size()];
        values.swap(larger);
    }
    publicationId_ = nextPublication();
}
void WorkloadHistory::reserveProcessSamples(std::size_t count) {
    processes_.reserveSamples(std::min<std::size_t>(count, samplesPerFrame));
}
template <class Frame, class Value>
void WorkloadHistory::ObservationSeries<Frame, Value>::publishTo(ObservationSeries& destination) const {
    const auto retained = frames.intervals();
    if (!retained[0].empty() && !values.empty()) {
        const auto first = retained[0].front().firstSample;
        const auto copyFrom = destination.frames.canUpdateFrom(frames) && values.size() == destination.values.size()
                                  ? std::max(first, destination.nextValue)
                                  : first;
        destination.values.resize(values.size());
        const auto count = nextValue - copyFrom;
        const auto from = ringValues(std::span(values), copyFrom, count);
        const auto to = ringValues(std::span(destination.values), copyFrom, count);
        std::ranges::copy(from[0], to[0].begin());
        std::ranges::copy(from[1], to[1].begin());
    }
    destination.nextValue = nextValue;
    destination.frames = frames;
}
unsigned WorkloadHistory::publishTo(WorkloadHistory& destination) const {
    if (this == &destination)
        return 0;
    destination.subjects_ = subjects_;
    destination.references_ = references_;
    destination.free_ = free_;
    const auto copied = processes_.publishTo(destination.processes_) + services_.publishTo(destination.services_);
    for (std::size_t i = 0; i < deviceClients_.size(); ++i)
        deviceClients_[i].publishTo(destination.deviceClients_[i]);
    network_.publishTo(destination.network_);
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
std::size_t WorkloadHistory::firstEndingAfter(Milliseconds time, SubjectKind kind) const {
    const auto& source = series(kind);
    std::size_t lo = 0, hi = source.count;
    while (lo < hi) {
        const auto mid = lo + (hi - lo) / 2;
        if (source.frame(mid).end <= time)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}
const WorkFrame* WorkloadHistory::at(Milliseconds time, SubjectKind kind) const {
    const auto& source = series(kind);
    const auto lo = firstEndingAfter(time, kind);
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
    for (const auto& item : old.transfers)
        release(item.subject);
    old.transfers.clear();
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
template <class Frame, class Value>
void WorkloadHistory::expire(ObservationSeries<Frame, Value>& series, decltype(Frame::begin) cutoff,
                             std::uint64_t valueFloor) {
    for (;;) {
        const auto frames = series.frames.intervals()[0];
        if (frames.empty())
            return;
        const auto& first = frames.front();
        if (first.end > cutoff && first.firstSample >= valueFloor)
            return;
        for (auto part : ringValues(std::span(series.values), first.firstSample, first.count))
            for (const auto& client : part)
                if (client.subject != noSubject)
                    release(client.subject);
        series.frames.discardBefore(first.end);
    }
}
WorkFrame& WorkloadHistory::currentFrame() {
    auto& current = writing_ == SubjectKind::process ? processes_ : services_;
    return current.frames[current.current];
}
void WorkloadHistory::identifyFrame(WorkFrame& frame) {
    frame.id = publicationId_ = nextPublication();
    writer_.owned = true;
}
void WorkloadHistory::advance(Milliseconds time) {
    if (time <= latest_)
        return;
    latest_ = time;
    const auto cutoff = latest_ - retention;
    bool changed = false;
    const auto network = network_.frames.intervals()[0];
    if (!network.empty() && network.front().begin < cutoff) {
        expire(network_, cutoff);
        network_.frames.discardBefore(cutoff);
        changed = true;
    }
    for (auto* series : {&processes_, &services_})
        if (series->count && series->frame(0).begin < cutoff) {
            expire(*series, cutoff);
            changed = true;
        }
    for (auto& series : deviceClients_) {
        const auto frames = series.frames.intervals()[0];
        if (!frames.empty() && frames.front().begin < cutoff) {
            expire(series, cutoff);
            series.frames.discardBefore(cutoff);
            changed = true;
        }
    }
    if (changed)
        publicationId_ = nextPublication();
}
void WorkloadHistory::beginFrame(Milliseconds begin, Milliseconds end, SubjectKind kind) {
    advance(end);
    const auto cutoff = latest_ - retention;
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
    latest.observedPeriod = end - begin;
    latest.coverage = {};
}
bool WorkloadHistory::recordNetwork(NetworkFrame frame, std::span<const NetworkCharge> charges) {
    auto& series = network_;
    const auto parts = series.frames.intervals();
    const auto tail = parts[1].empty() ? parts[0] : parts[1];
    frame.begin = std::max(frame.begin, latest_ - retention);
    if (frame.begin < Milliseconds::zero() || frame.end <= frame.begin ||
        (!tail.empty() && frame.begin < tail.back().end) || charges.size() > frame.measured ||
        frame.exited > frame.measured)
        return false;
    // Validate before expiring old frames. The process samples own these slots
    // until the new interval acquires its own references.
    const auto count = std::min<std::size_t>(samplesPerFrame, charges.size());
    for (const auto& charge : charges.first(count))
        if (charge.subject >= subjects_.size() || !subjects_[charge.subject].ref.serial ||
            subjects_[charge.subject].kind != SubjectKind::process)
            return false;
    if (!series.frames.capacity())
        series.frames.ensureCapacity(fastFrameLimit);
    if (series.values.empty() && !charges.empty())
        series.values.resize(networkChargeLimit);
    frame.omitted += static_cast<unsigned>(charges.size() - count);
    frame.count = static_cast<unsigned>(count);
    frame.firstSample = series.nextValue;
    for (const auto& charge : charges.first(count))
        ++references_[charge.subject];
    const auto past = series.nextValue + count;
    expire(series, latest_ - retention, past - std::min<std::uint64_t>(past, networkChargeLimit));
    const auto retained = series.frames.intervals();
    if (retained[0].size() + retained[1].size() == series.frames.capacity())
        expire(series, retained[0].front().end);
    frame.id = nextPublication();
    if (!series.frames.append(frame)) {
        for (const auto& charge : charges.first(count))
            release(charge.subject);
        return false;
    }
    std::size_t index{};
    for (auto part : ringValues(std::span(series.values), series.nextValue, count))
        for (auto& value : part)
            value = charges[index++];
    series.nextValue = past;
    publicationId_ = frame.id;
    return true;
}
std::array<std::span<const NetworkCharge>, 2> WorkloadHistory::charges(const NetworkFrame& frame) const {
    const auto* stored = network_.frames.at(frame.begin);
    if (!stored || *stored != frame)
        return {};
    return ringValues(std::span(network_.values), frame.firstSample, frame.count);
}
bool WorkloadHistory::recordClients(Resource resource, std::size_t device, Microseconds time,
                                    std::span<const DeviceClientValue> values, bool available, bool complete,
                                    unsigned omitted, Milliseconds period, std::optional<Microseconds> intervalBegin) {
    const auto begin = intervalBegin.value_or(time);
    if (intervalBegin &&
        (resource != Resource::gpu || begin < Microseconds::zero() || begin >= time || time <= latest_ - retention))
        return false;
    if (!usesGpuAdapter(resource) || device >= GpuPercentages::capacity || time < Microseconds::zero() ||
        time < latest_ - retention)
        return false;
    auto& series = deviceClients_[deviceIndex(resource, device)];
    const auto parts = series.frames.intervals();
    const auto tail = parts[1].empty() ? parts[0] : parts[1];
    if (!tail.empty() && begin < tail.back().end)
        return false;
    advance(std::chrono::floor<Milliseconds>(time));
    if (!series.frames.capacity())
        series.frames.ensureCapacity(fastFrameLimit);
    if (series.values.empty() && !values.empty()) {
        auto capacity = resource == Resource::gpu ? 16384u : 8192u;
        if (resource == Resource::vram && hasWindowsProcesses())
            capacity = windowsMemoryCapacity(static_cast<unsigned>(frameCapacity()));
        series.values.resize(capacity);
    }
    const auto count = std::min(values.size(), series.values.size());
    omitted += static_cast<unsigned>(values.size() - count);
    const auto past = series.nextValue + count;
    expire(series, latest_ - retention, past - std::min<std::uint64_t>(past, series.values.size()));
    const auto retained = series.frames.intervals();
    if (retained[0].size() + retained[1].size() == series.frames.capacity())
        expire(series, retained[0].front().end);
    const auto id = nextPublication();
    const DeviceWorkFrame frame{std::max(begin, Microseconds{latest_ - retention}),
                                intervalBegin ? time : time + Microseconds{1},
                                id,
                                series.nextValue,
                                static_cast<unsigned>(count),
                                omitted,
                                available,
                                complete && omitted == 0,
                                intervalBegin.has_value(),
                                period};
    if (!series.frames.append(frame))
        return false;
    std::size_t index = 0;
    for (const auto part : ringValues(std::span(series.values), series.nextValue, count))
        for (auto& client : part) {
            client = values[index++];
            if (client.subject >= subjects_.size() || !subjects_[client.subject].ref.serial)
                client.subject = noSubject;
            if (client.subject != noSubject)
                ++references_[client.subject];
        }
    series.nextValue = past;
    publicationId_ = id;
    return true;
}
void WorkloadHistory::endClientGeneration(Microseconds time) {
    for (const auto resource : {Resource::gpu, Resource::vram})
        for (std::size_t slot = 0; slot < GpuPercentages::capacity; ++slot) {
            const auto* prior = deviceObservation(resource, slot, time).reading;
            if (prior && prior->available)
                (void)recordClients(resource, slot, std::max(time, prior->end), {}, false, false);
        }
}
bool WorkloadHistory::contains(Resource resource, std::size_t device, const DeviceWorkFrame& frame) const {
    // An offset alone aliases other adapters, captures and recycled entries. A
    // publication preserves the unique ID, including across reader-owned copies.
    if (!hasClientObservations(resource, device))
        return false;
    const auto* stored = deviceClients_[deviceIndex(resource, device)].frames.at(frame.begin);
    return stored && *stored == frame;
}
const DeviceWorkFrame* WorkloadHistory::deviceAt(Resource resource, std::size_t device, Microseconds begin,
                                                 Microseconds end) const {
    if (!usesGpuAdapter(resource) || device >= GpuPercentages::capacity || end <= begin)
        return nullptr;
    const auto parts = deviceClients_[deviceIndex(resource, device)].frames.intervals(begin, end);
    const auto tail = parts[1].empty() ? parts[0] : parts[1];
    return tail.empty() ? nullptr : &tail.back();
}
DeviceWorkObservation WorkloadHistory::deviceObservation(Resource resource, std::size_t device,
                                                         Microseconds time) const {
    DeviceWorkObservation result;
    if (!hasClientObservations(resource, device))
        return result;
    for (const auto part : deviceClients_[deviceIndex(resource, device)].frames.intervals()) {
        const auto next = std::partition_point(part.begin(), part.end(),
                                               [time](const DeviceWorkFrame& frame) { return frame.begin <= time; });
        if (next != part.begin())
            result.reading = &*(next - 1);
        if (next != part.end()) {
            result.next = &*next;
            break;
        }
    }
    return result;
}
bool WorkloadHistory::hasClientObservations(Resource resource, std::size_t device) const {
    return usesGpuAdapter(resource) && device < GpuPercentages::capacity &&
           deviceClients_[deviceIndex(resource, device)].frames.capacity() != 0;
}
std::array<std::span<const DeviceClientValue>, 2> WorkloadHistory::clients(Resource resource, std::size_t device,
                                                                           const DeviceWorkFrame& frame) const {
    if (!contains(resource, device, frame))
        return {};
    return ringValues(std::span(deviceClients_[deviceIndex(resource, device)].values), frame.firstSample, frame.count);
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
void WorkloadHistory::recordTransfer(ProcessTransfer transfer) {
    auto& frame = currentFrame();
    auto& coverage = frame.coverage.transfers;
    if (transfer.device >= DeviceNames::maxIoDevices)
        return;
    if (!writer_.owned)
        identifyFrame(frame);
    if (transfer.subject == noSubject || frame.transfers.size() == transfersPerFrame) {
        (transfer.network ? coverage.partialInterfaces : coverage.partialDisks).set(transfer.device);
        return;
    }
    processes_.reserveTransfers(frame.transfers.size() + 1);
    ++references_[transfer.subject];
    frame.transfers.push_back(transfer);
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
