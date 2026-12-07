#pragma once
#include "core/GraphLayout.hpp"

namespace procglass {
class GraphEditor {
  public:
    // Only editing gestures commit a custom layout. A cancelled drag leaves focus and ordering untouched.
    bool draw(GraphLayout& layout, const DeviceNames& devices, const ResolvedGraphs& resolved, int& focus);

  private:
    bool dragCancelled_{};
};
} // namespace procglass
