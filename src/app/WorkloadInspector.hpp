#pragma once
#include "app/TimelineView.hpp"
#include "core/WorkloadHistory.hpp"

namespace procglass {
class WorkloadInspector {
  public:
    void draw(const WorkloadHistory& history, TimeRange selection, bool showSwap);
    [[nodiscard]] SubjectRef selected() const {
        return selected_;
    }
    [[nodiscard]] bool groups() const {
        return groups_;
    }
    void restoreSelection() {
        revealSelection_ = true;
    }

  private:
    void drawIdentity(const WorkloadHistory& history, SubjectSlot slot) const;
    std::array<char, 96> filter_{};
    std::vector<SubjectSlot> rows_;
    SubjectRef selected_;
    std::uint64_t observed_{};
    std::size_t selectedSample_{};
    bool groups_{};
    bool revealSelection_{};
};
} // namespace procglass
