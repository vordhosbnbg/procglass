#pragma once
#include "core/HardwareSummary.hpp"
#include "core/WorkloadHistory.hpp"

namespace procglass {
enum class ClientMetric { primary, memoryActivity };
enum class CpuMetric { time, cycles };
enum class IoScope { device, allDisks, allInterfaces };
struct ContributorScope {
    Resource resource{};
    SubjectRef lane{}, member{};
    std::size_t device{primaryIoDevice};
    bool gpuCounters{};
    IoScope io{IoScope::device};
    CpuMetric cpu{CpuMetric::time};
    bool gpuBuffers{};
    bool operator==(const ContributorScope&) const = default;
};
[[nodiscard]] inline bool jobTransfers(const WorkFrame& frame, ContributorScope scope) {
    return scope.io == IoScope::device && !scope.lane.serial &&
           frame.coverage.transfers.covers(scope.resource, scope.device);
}
[[nodiscard]] SubjectKind contributorKind(const WorkloadHistory& work, ContributorScope scope);
struct JobLeader {
    SubjectSlot subject{noSubject};
    std::uint16_t sample{}; // Valid only in the scan used for hover.
    bool tied{};
};

// The cache belongs to the displayed history. Pointer motion inside one scan reuses its result.
class HoverContributors {
  public:
    const ContributorList& prepare(const WorkloadHistory& work, const WorkFrame& frame, ContributorScope scope);
    const ContributorList& prepareNetwork(const WorkloadHistory& work, const NetworkFrame& frame, SubjectRef lane = {});
    const ContributorList& prepareDevice(const WorkloadHistory& work, const DeviceWorkFrame& frame,
                                         ContributorScope scope, ClientMetric metric = ClientMetric::primary);
    // A grouped row can have a distinct busiest member. Individual rows describe themselves.
    [[nodiscard]] SubjectSlot busiestMember(SubjectSlot root) const {
        return root < leaders_.size() && leaders_[root].subject != noSubject ? leaders_[root].subject : root;
    }
    [[nodiscard]] bool tiedForBusiest(SubjectSlot root) const {
        return root < leaders_.size() && leaders_[root].tied;
    }
    [[nodiscard]] const NetworkCharge* networkLeader(const WorkloadHistory& work, const NetworkFrame& frame,
                                                     SubjectSlot root) const;

  private:
    const WorkloadHistory* history_{};
    std::uint64_t revision_{};
    std::uint64_t frameId_{};
    ContributorScope scope_;
    ContributorList list_, memoryActivity_;
    std::vector<double> totals_;
    std::vector<JobLeader> leaders_;
};

// CPU ranks observed jobs in core-seconds or independently measured cycles.
// Device I/O ranks jobs by transferred bytes,
// falling back to unit accounting for the primary disk when no process intervals cover the selection.
// RSS is a time-weighted observed sum of task RSS and can count shared pages more than once.
class WorkloadRanking {
  public:
    struct MemberIo {
        double input{}, output{};
        [[nodiscard]] double total() const {
            return input + output;
        }
    };
    void prepare(const WorkloadHistory& work, const HardwareHistory& hardware, Milliseconds latest, Milliseconds from,
                 Milliseconds to, Resource resource, std::size_t device = primaryIoDevice, IoScope io = IoScope::device,
                 CpuMetric cpu = CpuMetric::time);
    [[nodiscard]] bool hasCpuCycles() const {
        return hasCycles_;
    }
    [[nodiscard]] bool estimatedCycles() const {
        return estimatedCycles_;
    }
    [[nodiscard]] bool processTransfers() const {
        return transfers_;
    }
    [[nodiscard]] bool partial() const {
        return partial_;
    }
    [[nodiscard]] std::span<const Contribution> rows() const {
        return ranked_;
    }
    [[nodiscard]] double attributed() const {
        return attributed_;
    }
    [[nodiscard]] double machine() const {
        return machine_;
    }
    [[nodiscard]] Milliseconds begin() const {
        return from_;
    }
    [[nodiscard]] Milliseconds end() const {
        return to_;
    }
    [[nodiscard]] Milliseconds observed() const {
        return observed_;
    }
    [[nodiscard]] SubjectSlot owner(SubjectSlot slot) const {
        return owners_[slot];
    }
    [[nodiscard]] SubjectSlot busiestMember(SubjectSlot lane) const {
        return lane < leaders_.size() ? leaders_[lane].subject : noSubject;
    }
    [[nodiscard]] bool tiedForBusiest(SubjectSlot lane) const {
        return lane < leaders_.size() && leaders_[lane].tied;
    }
    [[nodiscard]] MemberIo memberIo(SubjectSlot member) const {
        return member < members_.size() ? members_[member] : MemberIo{};
    }

  private:
    std::vector<double> totals_;
    std::vector<SubjectSlot> owners_;
    std::vector<JobLeader> leaders_;
    std::vector<MemberIo> members_;
    std::vector<double> workerTotals_;
    std::vector<Contribution> ranked_;
    double attributed_{}, machine_{noReading};
    Milliseconds observed_{}, from_{}, to_{}, requestedFrom_{}, requestedTo_{}, latest_{-1};
    std::uint64_t revision_{};
    Resource resource_{};
    std::size_t device_{primaryIoDevice};
    IoScope io_{IoScope::device};
    CpuMetric cpu_{CpuMetric::time};
    bool transfers_{}, partial_{}, hasCycles_{}, estimatedCycles_{};
};
} // namespace procglass
