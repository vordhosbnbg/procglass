#include "app/PendingFrame.hpp"

using namespace procglass;

int main() {
    PendingFrame frame;
    frame.causes = hardwareChange;
    // Neither a display wake nor a repeated notification can extend the wait.
    const auto deadline = frame.readyAt(1000, 0, true);
    if (deadline != 6000 || frame.readyAt(2000, 0, true) != deadline)
        return 1;
    frame.causes |= workloadChange;
    if (frame.readyAt(2500, 0, true) != 0 || frame.take() != (hardwareChange | workloadChange) || frame.causes)
        return 1;

    // Missing reply, then a late workload publication. Both still get a draw.
    frame.causes = hardwareChange;
    if (frame.readyAt(10000, 0, true) != 15000 || frame.readyAt(15000, 0, true) != 15000 ||
        frame.take() != hardwareChange)
        return 1;
    frame.causes = workloadChange;
    if (frame.readyAt(16000, 0, true) != 0 || frame.take() != workloadChange)
        return 1;

    // Input releases the batch immediately, subject to normal display pacing.
    for (const auto cause : {pointerInput, otherInput, windowChange, animationTick}) {
        frame.causes = hardwareChange;
        if (frame.readyAt(20000, 21000, true) != 25000)
            return 1;
        frame.causes |= cause;
        if (frame.readyAt(20100, 21000, true) != 21000 || frame.take() != (hardwareChange | cause))
            return 1;
    }

    // The display deadline can already be later. Hiding discards the whole batch.
    frame.causes = hardwareChange;
    if (frame.readyAt(30000, 38000, true) != 38000 || frame.readyAt(38000, 38000, true) != 38000)
        return 1;
    frame = {};
    if (frame.causes)
        return 1;
    frame.causes = hardwareChange;
    return frame.readyAt(40000, 0, false) == 0 && frame.readyAt(40000, 0, true) == 45000 ? 0 : 1;
}
