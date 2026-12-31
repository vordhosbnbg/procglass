#pragma once

#include "core/HardwareHistory.hpp"
#include "core/ProcessKey.hpp"
#include <bitset>
#include <cstdint>
#include <span>
#include <string_view>

namespace procglass {
using SubjectSlot = std::uint16_t;
inline constexpr SubjectSlot noSubject = UINT16_MAX;

enum class WorkloadCounterSource { procfs, bpf, missing, scheduler, windows };
enum class SubjectKind { process, cgroup };
enum class LaneBoundary { inherited, terminalSession, processGroup, unit, missingParent, root };

struct SubjectRef {
    SubjectSlot slot{noSubject};
    std::uint64_t serial{};
    bool operator==(const SubjectRef&) const = default;
};
struct SubjectInfo {
    SubjectRef ref;
    SubjectKind kind{};
    ProcessKey process;
    std::uint64_t groupId{}; // Cgroup inode or sampled process membership.
    std::uint32_t parentPid{};
    SubjectSlot parent{noSubject}, lane{noSubject};
    LaneBoundary boundary{LaneBoundary::root};
    Milliseconds first{}, last{};
    std::optional<Milliseconds> invocationObserved;
    std::string command, executable, arguments, cgroup;
    bool executableClipped{}, argumentsClipped{}, reparented{};
    [[nodiscard]] std::string_view name() const;
    [[nodiscard]] std::string_view unit() const;
};

// Each process contributes its own work. Group records use the residual after observed descendants.
// Process I/O is across devices. Group I/O uses the hardware row's selected device.
struct WorkSample {
    SubjectSlot subject{noSubject};

  private:
    // The frame source tags this 48-bit field. Linux stores swap in KiB and Windows
    // stores a CPU cycle delta. Neither needs another word in every process sample.
    static constexpr std::uint64_t missingCounter = (std::uint64_t{1} << 48) - 1;
    std::uint16_t high_{UINT16_MAX};
    std::uint32_t low_{UINT32_MAX};

  public:
    double cpuCores, readRate, writeRate, residentBytes;
    constexpr WorkSample(SubjectSlot slot = noSubject, double cpu = noReading, double read = noReading,
                         double write = noReading, double resident = noReading)
        : subject(slot), cpuCores(cpu), readRate(read), writeRate(write), residentBytes(resident) {}

  private:
    void setCounter(std::uint64_t count) {
        const auto value = std::min(count, missingCounter);
        high_ = static_cast<std::uint16_t>(value >> 32);
        low_ = static_cast<std::uint32_t>(value);
    }
    [[nodiscard]] std::optional<std::uint64_t> counter() const {
        const auto value = (std::uint64_t{high_} << 32) | low_;
        if (value == missingCounter)
            return {};
        return value;
    }

  public:
    void setCpuCycles(std::uint64_t delta) {
        setCounter(delta);
    }
    [[nodiscard]] std::optional<std::uint64_t> cpuCycles(WorkloadCounterSource source) const {
        return source == WorkloadCounterSource::windows ? counter() : std::nullopt;
    }
    void setSwapBytes(std::uint64_t bytes) {
        setCounter(bytes % 1024 ? missingCounter : bytes / 1024);
    }
    [[nodiscard]] double swapBytes(WorkloadCounterSource source) const {
        const auto kib = counter();
        return source != WorkloadCounterSource::windows && source != WorkloadCounterSource::missing && kib
                   ? static_cast<double>(*kib * 1024)
                   : noReading;
    }
};
static_assert(sizeof(WorkSample) == 40);
struct Contribution {
    SubjectRef subject;
    double amount{};
};

struct ContributorList {
    void add(Contribution contribution);
    [[nodiscard]] bool tiedForFirst() const {
        return count > 1 && ranked[0].amount == ranked[1].amount;
    }
    [[nodiscard]] std::span<const Contribution> rows(unsigned limit) const {
        return std::span(ranked).first(std::min(count, limit));
    }
    std::array<Contribution, 3> ranked{};
    unsigned count{}, unresolved{}, omitted{};
    bool measured{}, partial{};
};
struct DeviceContributors {
    Resource resource{};
    std::size_t device{};
    ContributorList list;
};
struct DeviceClientValue {
    std::uint32_t pid{};
    SubjectSlot subject{noSubject};
    std::uint8_t memoryPercent{GpuPercentages::missing};
    double amount{noReading};
    DeviceClientValue() = default;
    DeviceClientValue(std::uint32_t pid, SubjectSlot subject, double amount,
                      std::uint8_t memory = GpuPercentages::missing)
        : pid(pid), subject(subject), memoryPercent(memory), amount(amount) {}
};
static_assert(sizeof(DeviceClientValue) <= 16);
struct DeviceWorkFrame {
    Microseconds begin{}, end{}; // A point observation has one microsecond of indexing width.
    std::uint64_t id{}, firstSample{};
    unsigned count{}, omitted{};
    bool available{}, complete{};
    bool interval{};       // Engine deltas cover [begin, end). Memory snapshots remain points.
    Milliseconds period{}; // Requested cadence, independent of the actual observation time.
    bool operator==(const DeviceWorkFrame&) const = default;
};
struct DeviceWorkObservation {
    const DeviceWorkFrame* reading{};
    const DeviceWorkFrame* next{};
};
// Process network counters cover all interfaces, including loopback. Keep them
// on their own observation clock and out of the selected-device transfer table.
struct NetworkCharge {
    SubjectSlot subject{noSubject};
    double received{}, sent{}; // Bytes per second, only for active lifetimes.
    [[nodiscard]] double rate() const {
        return received + sent;
    }
};
struct NetworkFrame {
    Milliseconds begin{}, end{};
    std::uint64_t id{}, firstSample{};
    unsigned count{}, measured{}, denied{}, missing{}, omitted{};
    unsigned exited{}; // Subset of measured. Later charges may go unobserved.
    bool operator==(const NetworkFrame&) const = default;
    [[nodiscard]] bool partial() const {
        return denied || missing || omitted || exited;
    }
};
struct TransferCoverage {
    using Mask = std::bitset<DeviceNames::maxIoDevices>;
    Mask disks{}, interfaces{}, partialDisks{}, partialInterfaces{};
    std::size_t primaryDisk{primaryIoDevice};
    [[nodiscard]] std::size_t slot(Resource resource, std::size_t device) const {
        return resource == Resource::disk && device == primaryIoDevice ? primaryDisk : device;
    }
    [[nodiscard]] bool covers(Resource resource, std::size_t device) const {
        device = slot(resource, device);
        return device < DeviceNames::maxIoDevices &&
               ((resource == Resource::disk && disks[device]) || (resource == Resource::network && interfaces[device]));
    }
};
// Only active pairs need a row. Coverage distinguishes measured idle from a gap.
struct ProcessTransfer {
    SubjectSlot subject{noSubject};
    std::uint8_t device{};
    bool network{};
    float input{}, output{};
    [[nodiscard]] double rate() const {
        return double(input) + output;
    }
};
struct WorkCoverage {
    unsigned missedProcesses{}, missedGroups{}, missingTaskIo{}, missingGroupIo{}, omitted{}, skew{};
    bool processScan{}, groupScan{};
    WorkloadCounterSource source{WorkloadCounterSource::procfs};
    unsigned missingTaskCpu{}, unresolvedMembership{}, migratingTasks{}, unlabeledTasks{};
    unsigned missingTaskMemory{}, missingTaskCycles{};
    TransferCoverage transfers{};
    unsigned exitedProcesses{}; // CPU-only suffix of the process samples.
    bool cycleReadings{};
    bool diskCharges{}; // Windows read/write rates are process charges across all disks.
    [[nodiscard]] bool partialProcesses(Resource resource, bool cycles = false) const {
        return missedProcesses || omitted ||
               (resource == Resource::memory ? missingTaskMemory
                : cycles                     ? missingTaskCycles
                                             : missingTaskCpu);
    }
    [[nodiscard]] bool partialDiskCharges() const {
        return missingTaskIo || missedProcesses || omitted;
    }
};
struct WorkFrame {
    std::uint64_t id{};
    Milliseconds begin{}, end{};
    Milliseconds observedPeriod{}; // Original width, even after retention clips begin.
    WorkCoverage coverage;
    std::vector<WorkSample> samples;
    std::vector<DeviceContributors> devices;
    std::vector<ProcessTransfer> transfers;
    [[nodiscard]] std::span<const WorkSample> liveSamples() const {
        return std::span(samples).first(samples.size() - coverage.exitedProcesses);
    }
};

class WorkloadHistory {
  public:
    static constexpr unsigned catalogLimit = 6144, frameLimit = 76, samplesPerFrame = 3072;
    static constexpr Milliseconds retention = std::chrono::minutes(5);
    static constexpr unsigned fastFrameLimit = 3001, transfersPerFrame = 256;
    static constexpr unsigned networkChargeLimit = 65536;
    explicit WorkloadHistory(unsigned capacity = frameLimit, unsigned serviceCapacity = frameLimit);
    [[nodiscard]] bool hasWindowsProcesses() const {
        return frameCount() && frame(frameCount() - 1).coverage.source == WorkloadCounterSource::windows;
    }
    // Publish owned frame storage. Returns the number of numeric sample records copied.
    unsigned publishTo(WorkloadHistory& destination) const;
    [[nodiscard]] std::uint64_t publicationId() const {
        return publicationId_;
    }
    // Prepare numeric storage once at a process-count high-water mark.
    void reserveProcessSamples(std::size_t count);
    // Keep the high-water capacity until restart so slowing down never drops fast history.
    void ensureProcessFrames(unsigned count);
    void advance(Milliseconds time);
    void beginFrame(Milliseconds begin, Milliseconds end, SubjectKind kind = SubjectKind::process);
    // A created subject must receive an observation in the current frame.
    [[nodiscard]] SubjectSlot create(SubjectKind kind, SubjectSlot parent, LaneBoundary boundary);
    void updateAncestry(SubjectSlot slot, SubjectSlot parent, LaneBoundary boundary);
    void record(WorkSample sample);
    void record(DeviceContributors contributors);
    void recordTransfer(ProcessTransfer transfer);
    [[nodiscard]] bool recordNetwork(NetworkFrame frame, std::span<const NetworkCharge> charges);
    [[nodiscard]] const IntervalRing<NetworkFrame>& network() const {
        return network_.frames;
    }
    [[nodiscard]] std::array<std::span<const NetworkCharge>, 2> charges(const NetworkFrame& frame) const;
    [[nodiscard]] bool recordClients(Resource resource, std::size_t device, Microseconds time,
                                     std::span<const DeviceClientValue> values, bool available, bool complete,
                                     unsigned omitted = 0, Milliseconds period = {},
                                     std::optional<Microseconds> intervalBegin = {});
    // End the previous Windows source generation without discarding its history.
    void endClientGeneration(Microseconds time);
    [[nodiscard]] bool contains(Resource resource, std::size_t device, const DeviceWorkFrame& frame) const;
    [[nodiscard]] const DeviceWorkFrame* deviceAt(Resource resource, std::size_t device, Microseconds begin,
                                                  Microseconds end) const;
    [[nodiscard]] DeviceWorkObservation deviceObservation(Resource resource, std::size_t device,
                                                          Microseconds time) const;
    [[nodiscard]] bool hasClientObservations(Resource resource, std::size_t device) const;
    [[nodiscard]] std::array<std::span<const DeviceClientValue>, 2> clients(Resource resource, std::size_t device,
                                                                            const DeviceWorkFrame& frame) const;
    void markReparented(SubjectSlot slot) {
        subjects_[slot].reparented = true;
    }
    [[nodiscard]] SubjectInfo& metadata(SubjectSlot slot) {
        return subjects_[slot];
    }
    [[nodiscard]] const SubjectInfo& metadata(SubjectSlot slot) const {
        return subjects_[slot];
    }
    [[nodiscard]] SubjectSlot owningUnit(SubjectSlot group) const;
    [[nodiscard]] bool contains(SubjectRef ref) const;
    [[nodiscard]] std::uint64_t retiredSubjects() const {
        return (nextSerial_ - 1) - (subjects_.size() - free_.size());
    }
    [[nodiscard]] std::size_t slots() const {
        return subjects_.size();
    }
    [[nodiscard]] std::size_t frameCapacity(SubjectKind kind = SubjectKind::process) const;
    [[nodiscard]] std::size_t frameCount(SubjectKind kind = SubjectKind::process) const;
    [[nodiscard]] const WorkFrame& frame(std::size_t chronological, SubjectKind kind = SubjectKind::process) const;
    [[nodiscard]] std::size_t firstEndingAfter(Milliseconds time, SubjectKind kind = SubjectKind::process) const;
    [[nodiscard]] const WorkFrame* at(Milliseconds time, SubjectKind kind = SubjectKind::process) const;
    WorkCoverage& coverage();
    [[nodiscard]] std::uint64_t frameRevision(SubjectKind kind) const;

  private:
    struct FrameSeries {
        std::vector<WorkFrame> frames;
        std::size_t sampleCapacity{}, transferCapacity{};
        void reserveTransfers(std::size_t count);
        void reserveSamples(std::size_t count);
        std::size_t first{}, count{}, current{};
        std::uint64_t revision{};
        [[nodiscard]] const WorkFrame& frame(std::size_t chronological) const {
            return frames[(first + chronological) % frames.size()];
        }
        unsigned publishTo(FrameSeries& destination) const;
    };
    template <class Frame, class Value> struct ObservationSeries {
        IntervalRing<Frame> frames{0};
        std::vector<Value> values;
        std::uint64_t nextValue{};
        void publishTo(ObservationSeries& destination) const;
    };
    using DeviceSeries = ObservationSeries<DeviceWorkFrame, DeviceClientValue>;
    // Copies can share the identity of a completed scan. Editing the copied scan forks it.
    struct ActiveWriter {
        bool owned{};
        ActiveWriter() = default;
        ActiveWriter(const ActiveWriter&) {}
        ActiveWriter& operator=(const ActiveWriter&) {
            owned = false;
            return *this;
        }
    } writer_;
    [[nodiscard]] const FrameSeries& series(SubjectKind kind) const;
    [[nodiscard]] WorkFrame& currentFrame();
    void identifyFrame(WorkFrame& frame);
    void expire(FrameSeries& series, Milliseconds cutoff);
    template <class Frame, class Value>
    void expire(ObservationSeries<Frame, Value>& series, decltype(Frame::begin) cutoff, std::uint64_t valueFloor = 0);
    void removeOldest(FrameSeries& series);
    void release(SubjectSlot slot);
    std::vector<SubjectInfo> subjects_;
    std::vector<std::uint32_t> references_;
    std::vector<SubjectSlot> free_;
    FrameSeries processes_, services_;
    std::array<DeviceSeries, 2 * GpuPercentages::capacity> deviceClients_;
    ObservationSeries<NetworkFrame, NetworkCharge> network_;
    SubjectKind writing_{SubjectKind::process};
    unsigned serviceCapacity_{};
    Milliseconds latest_{};
    std::uint64_t nextSerial_{1}, publicationId_{};
};
} // namespace procglass
