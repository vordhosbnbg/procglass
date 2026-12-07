#pragma once
#include "core/HardwareSummary.hpp"
#include "core/WorkloadHistory.hpp"

namespace procglass {
struct Contribution {
    SubjectRef subject;
    double amount{};
};

struct ContributorList {
    void add(Contribution contribution);
    [[nodiscard]] std::span<const Contribution> rows(unsigned limit) const {
        return std::span(ranked).first(std::min(count, limit));
    }
    std::array<Contribution, 3> ranked{};
    unsigned count{};
    bool measured{};
};
struct ContributorScope {
    Resource resource{};
    SubjectRef lane{}, member{};
    bool operator==(const ContributorScope&) const = default;
};
// The cache belongs to the displayed history. Pointer motion inside one scan reuses its result.
class HoverContributors {
  public:
    const ContributorList& prepare(const WorkloadHistory& work, const WorkFrame& frame, ContributorScope scope);

  private:
    const WorkloadHistory* history_{};
    std::uint64_t revision_{};
    Milliseconds end_{};
    ContributorScope scope_;
    ContributorList list_;
    std::vector<double> totals_;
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
