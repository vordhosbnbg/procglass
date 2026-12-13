#pragma once
#include "core/HardwareSummary.hpp"
#include "core/WorkloadHistory.hpp"

namespace procglass {
enum class ClientMetric { primary, memoryActivity };
struct ContributorScope {
    Resource resource{};
    SubjectRef lane{}, member{};
    std::size_t device{primaryIoDevice};
    bool gpuCounters{};
    bool operator==(const ContributorScope&) const = default;
};
[[nodiscard]] SubjectKind contributorKind(const WorkloadHistory& work, ContributorScope scope);
// The cache belongs to the displayed history. Pointer motion inside one scan reuses its result.
class HoverContributors {
  public:
    const ContributorList& prepare(const WorkloadHistory& work, const WorkFrame& frame, ContributorScope scope);
    const ContributorList& prepareDevice(const WorkloadHistory& work, const DeviceWorkFrame& frame,
                                         ContributorScope scope, ClientMetric metric = ClientMetric::primary);
    // Only grouped CPU rows have a distinct busiest member. Other rows describe themselves.
    [[nodiscard]] SubjectSlot busiestCpuMember(SubjectSlot root) const {
        return scope_.resource == Resource::cpu && !scope_.lane.serial && root < leaders_.size()
                   ? leaders_[root].subject
                   : root;
    }

  private:
    struct CpuLeader {
        SubjectSlot subject{noSubject};
        std::uint16_t sample{}; // Index used only while ranking this scan.
    };
    const WorkloadHistory* history_{};
    std::uint64_t revision_{};
    std::uint64_t frameId_{};
    ContributorScope scope_;
    ContributorList list_, memoryActivity_;
    std::vector<double> totals_;
    std::vector<CpuLeader> leaders_;
};

// CPU ranks observed job families in core-seconds. Disk ranks units in selected-device bytes.
// RSS is a time-weighted observed sum of task RSS and can count shared pages more than once.
class WorkloadRanking {
  public:
    void prepare(const WorkloadHistory& work, const HardwareHistory& hardware, Milliseconds latest, Milliseconds from,
                 Milliseconds to, Resource resource);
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

  private:
    std::vector<double> totals_;
    std::vector<SubjectSlot> owners_;
    std::vector<Contribution> ranked_;
    double attributed_{}, machine_{noReading};
    Milliseconds observed_{}, from_{}, to_{}, requestedFrom_{}, requestedTo_{}, latest_{-1};
    std::uint64_t revision_{};
    Resource resource_{};
};
} // namespace procglass
