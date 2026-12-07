#pragma once
#include "core/WorkloadHistory.hpp"

namespace procglass {
enum class WorkMetric : unsigned { cpu, resident, reads, writes, count };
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
    void prepare(const WorkloadHistory& work, SubjectRef lane, SubjectRef member = {});
    [[nodiscard]] std::span<const WorkSpan> spans() const {
        return {spans_.data(), count_};
    }
    [[nodiscard]] const WorkSpan* at(Milliseconds time) const;
    [[nodiscard]] std::span<const SiblingGroup> groups() const {
        return groups_;
    }
    [[nodiscard]] SubjectSlot memberAt(unsigned index) const {
        return members_[index];
    }

  private:
    void groupMembers(const WorkloadHistory& work, SubjectSlot lane);
    std::vector<std::uint8_t> inLane_;
    std::vector<SubjectSlot> members_;
    std::vector<SiblingGroup> groups_;
    std::array<WorkSpan, WorkloadHistory::frameLimit> spans_{};
    unsigned count_{};
    std::uint64_t revision_{};
    SubjectRef lane_, member_;
};
} // namespace procglass
