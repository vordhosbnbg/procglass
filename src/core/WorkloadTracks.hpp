#pragma once
#include "core/WorkloadHistory.hpp"

namespace procglass {
enum class WorkMetric : unsigned { cpu, resident, reads, writes, swap, count };
struct WorkValue {
    double sum{};
    unsigned reported{}, expected{};
    void add(double reading);
};
struct WorkSpan {
    Milliseconds begin{}, end{};
    std::array<WorkValue, static_cast<unsigned>(WorkMetric::count)> values;
    [[nodiscard]] const WorkValue& operator[](WorkMetric metric) const {
        return values[static_cast<unsigned>(metric)];
    }
};
struct SiblingGroup {
    unsigned first{}, count{};
};

// Numeric spans retain capture resolution. Catalog indices belong to the same history revision.
class WorkloadTracks {
  public:
    // Returns the number of process or cgroup sample records visited.
    unsigned prepare(const WorkloadHistory& work, SubjectRef lane, SubjectRef member = {});
    [[nodiscard]] const IntervalRing<WorkSpan>& history() const {
        return spans_;
    }
    [[nodiscard]] const WorkSpan* at(Milliseconds time) const {
        return spans_.at(time);
    }
    [[nodiscard]] std::span<const SiblingGroup> groups() const {
        return groups_;
    }
    [[nodiscard]] SubjectSlot memberAt(unsigned index) const {
        return members_[index];
    }

  private:
    bool groupMembers(const WorkloadHistory& work, SubjectSlot lane);
    std::vector<std::uint8_t> inLane_;
    std::vector<SubjectSlot> members_;
    std::vector<SiblingGroup> groups_;
    IntervalRing<WorkSpan> spans_{0};
    std::uint64_t revision_{}, latestId_{}, highestSubject_{};
    std::size_t latestSamples_{};
    bool valid_{};
    SubjectRef lane_, member_;
};
} // namespace procglass
