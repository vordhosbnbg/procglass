#pragma once
#include "app/Appearance.hpp"
#include "app/TimelineView.hpp"
#include "core/WorkloadTracks.hpp"

namespace procglass {
class WorkloadTrackView {
  public:
    [[nodiscard]] std::optional<double> takeWheelAnchor();
    void open(SubjectRef lane);
    [[nodiscard]] std::optional<Milliseconds> draw(const WorkloadHistory& work, TimeRange viewport, TimeRange selection,
                                                   Milliseconds cursor, std::optional<Milliseconds>& hover,
                                                   const PlotPalette& colors);
    [[nodiscard]] SubjectRef expandedMember() const {
        return expanded_;
    }
    [[nodiscard]] SubjectRef member() const {
        return member_;
    }

  private:
    void chooseMember(const WorkloadHistory& work);
    WorkloadTracks tracks_;
    SubjectRef lane_, member_, expanded_;
    ImVec2 plotMin_{}, plotMax_{};
    bool focusMember_{};
};
} // namespace procglass
