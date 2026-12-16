#pragma once
#include "collect/CpuCapture.hpp"
#include <memory>

namespace procglass::windows {
// Isolated replay clock and capture source. No driver device, persisted
// preferences or profile path is available through this interface.
class AdaReplay {
  public:
    static constexpr unsigned slot = 1;
    static constexpr auto session = L"org.procglass.ProcGlass.AdaReplay";
    static DeviceNames devices();
    // A slower hardware graph must not hold back a completed counter window.
    static Milliseconds latestCounterEnd(const HardwareHistory& history);
    static std::unique_ptr<AdaReplay> create();
    ~AdaReplay();

    [[nodiscard]] Milliseconds nextDeadline() const {
        return next_;
    }
    // Returns true when the active source or its history changed.
    bool advance(CpuCapture& capture, Milliseconds now, bool enabled);

  private:
    AdaReplay();
    struct State;
    std::unique_ptr<State> state_;
    Milliseconds next_{100};
};
} // namespace procglass::windows
