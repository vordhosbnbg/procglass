#pragma once

#include "core/CpuHistory.hpp"

namespace procglass {
class CpuTimeline {
  public:
    void draw(const CpuHistory& history, Milliseconds end);

  private:
    std::optional<Milliseconds> anchor_;
    Milliseconds focus_{};
    Milliseconds dragEnd_{};
    bool dragging_{};
};
} // namespace procglass
