#pragma once
#include "collect/WorkloadValues.hpp"
#include "core/WorkloadHistory.hpp"
#include <unordered_map>

namespace procglass {
enum class ProcessGrouping { posix, explicitBoundaries };
struct DiskStamp {
    std::uint64_t identity{}, generation{};
    bool operator==(const DiskStamp&) const = default;
};
struct TransferCounter {
    struct Key {
        ProcessKey process;
        std::uint8_t device{};
        bool network{};
        auto operator<=>(const Key&) const = default;
    } key;
    std::uint64_t input{}, output{};
};
struct TransferScan {
    static constexpr unsigned limit = 1024;
    std::span<const TransferCounter> counters{};
    TransferCoverage::Mask disks{}, interfaces{};
    std::size_t primaryDisk{primaryIoDevice};
    std::uint32_t diskLoss{}, networkLoss{};
};
struct AttributionInput {
    std::span<const ProcessObservation> processes;
    WorkCoverage coverage;
    const GpuClientScan* gpuClients{};
    const TrackingSources* continuous{};
    Milliseconds period{std::chrono::seconds(4)};
    std::span<const ProcessObservation* const> resolvedInvocations{};
    TransferScan transfers{};
    // Sorted, unique final CPU counters. Exited workers are never a live client baseline.
    std::span<const ProcessExit> exits{};
    // Sorted, unique lifetimes, including measured zeroes. Missing rows have no delta.
    std::span<const ProcessDiskCharge> diskCharges{};
    std::optional<NetworkObservation> network{};
};
struct ServiceAttributionInput {
    std::span<const CgroupObservation> groups;
    WorkCoverage coverage;
    std::optional<DiskStamp> disk;
    const TrackingSources* continuous{};
    std::span<const TrackedDisk> otherDisks{};
    unsigned primaryDisk{DeviceNames::maxIoDevices};
    Milliseconds period{std::chrono::seconds(4)};
};

class AttributionCapture {
  public:
    static constexpr Milliseconds cadence = std::chrono::seconds(4);
    static constexpr Milliseconds fastServiceCadence = std::chrono::milliseconds(500);
    explicit AttributionCapture(long cpuTicksPerSecond, unsigned capacity = WorkloadHistory::frameLimit,
                                ProcessGrouping grouping = ProcessGrouping::posix);
    void observe(Milliseconds boot, Milliseconds awake, const AttributionInput& input);
    void ensureProcessFrames(unsigned count) {
        history_.ensureProcessFrames(count);
    }
    void reserveProcessSamples(std::size_t count) {
        history_.reserveProcessSamples(count);
    }
    void reserveClientValues() {
        clientValues_.reserve(AdapterClients::limit);
    }
    void observeServices(Milliseconds boot, Milliseconds awake, const ServiceAttributionInput& input);
    void observeClients(Resource resource, std::size_t device, Microseconds time,
                        std::span<const GpuClientAmount> clients, bool available, bool complete, unsigned omitted,
                        Milliseconds period = {}, std::optional<Microseconds> intervalBegin = {});
    void endClientGeneration(Microseconds time) {
        history_.endClientGeneration(time);
    }
    void advance(Milliseconds boot) {
        history_.advance(boot);
    }
    [[nodiscard]] const WorkloadHistory& history() const {
        return history_;
    }

  private:
    struct ProcessState {
        ProcessKey key;
        SubjectRef ref;
        std::uint64_t groupId{};
        std::optional<std::uint64_t> cpu;
        std::optional<ProcessIo> io;
        std::optional<std::uint64_t> resident;
        std::optional<std::uint64_t> cycles, swap;
    };
    struct GroupState {
        std::uint64_t id;
        SubjectRef ref;
        std::optional<std::uint64_t> cpu;
        std::optional<ProcessIo> io;
    };
    struct ProcessNode {
        const ProcessObservation* observation;
        SubjectSlot slot{noSubject};
        bool visited{};
    };
    struct GroupNode {
        const CgroupObservation* observation;
        int parent{-1};
        WorkSample inclusive, exclusive;
        bool visited{};
    };
    SubjectSlot processIdentity(std::size_t index, unsigned depth);
    SubjectSlot groupIdentity(std::size_t index, unsigned depth);
    void processSamples(const AttributionInput& input, double seconds);
    void resolveRetainedInvocations(std::span<const ProcessObservation* const> observations);
    void subtractGroupCounter(double WorkSample::* counter);
    void diskSamples(const ServiceAttributionInput& input, double seconds);
    void transferSamples(const AttributionInput& input, double seconds);
    void networkSamples(const AttributionInput& input, bool contiguous);
    void gpuSamples(const AttributionInput& input);
    void groupSamples(const ServiceAttributionInput& input, double seconds);
    WorkloadHistory history_;
    std::vector<ProcessNode> processNodes_;
    // One-based hints into this scan, with sorted lookup on PID hash collisions.
    std::array<std::uint16_t, 2 * ProcessObservation::limit> parentIndex_;
    std::uint64_t retiredAtPrune_{};
    std::vector<TransferCounter> previousTransfers_;
    TransferScan previousScan_;
    std::vector<NetworkTotal> priorNetwork_;
    std::vector<NetworkCharge> charges_;
    Milliseconds networkBoot_{-1}, networkAwake_{-1};
    std::vector<GroupNode> groupNodes_;
    std::vector<ProcessState> previousProcesses_, currentProcesses_;
    std::vector<GroupState> previousGroups_, currentGroups_;
    std::vector<DeviceClientValue> clientValues_;
    std::unordered_map<ProcessKey, SubjectRef, ProcessKeyHash> knownProcesses_;
    std::unordered_map<std::uint64_t, SubjectRef> knownGroups_;
    std::optional<DiskStamp> disk_;
    struct PriorGroupIo {
        std::uint64_t serial{}, revision{};
        ProcessIo io;
    };
    struct DiskBaseline {
        TrackedDisk source;
        std::vector<PriorGroupIo> counters;
    };
    std::array<DiskBaseline, DeviceNames::maxIoDevices> diskBaselines_;
    std::vector<double> unitRates_;
    WorkloadCounterSource source_{WorkloadCounterSource::procfs};
    bool previousLoss_{};
    long ticks_;
    ProcessGrouping grouping_;
    Milliseconds boot_{-1}, awake_{-1};
    Milliseconds serviceBoot_{-1}, serviceAwake_{-1};
};
} // namespace procglass
