#pragma once
#include "app/TimelineView.hpp"
#include "core/WorkloadRanking.hpp"

namespace procglass {
class ContributorView {
  public:
    void draw(const WorkloadHistory& work, const HardwareHistory& hardware, Milliseconds latest, TimeRange selection,
              Resource resource, bool dragging);

  private:
    WorkloadRanking ranking_;
    std::optional<TimeRange> rankedRange_;
    SubjectRef selected_;
    bool expanded_{};
};
} // namespace procglass
