#include "app/PendingFrame.hpp"

using namespace procglass;

int main() {
    PendingFrame frame;
    frame.causes = hardwareChange;
    // Neither a display wake nor a repeated notification can extend the wait.
    const auto deadline = frame.readyAt(1'000, 0, true);
    if (deadline != 11'000 || frame.readyAt(7'000, 0, true) != deadline)
        return 1;
    // A reply after 7 ms still releases both updates in one draw.
    frame.causes |= workloadChange;
    if (frame.readyAt(8'000, 0, true) != 0 || frame.take() != (hardwareChange | workloadChange) || frame.causes)
        return 1;

    // Missing reply, then a late workload publication. Both still get a draw.
    frame.causes = hardwareChange;
    if (frame.readyAt(20'000, 0, true) != 30'000 || frame.readyAt(30'000, 0, true) != 30'000 ||
        frame.take() != hardwareChange)
        return 1;
    frame.causes = workloadChange;
    if (frame.readyAt(31'000, 0, true) != 0 || frame.take() != workloadChange)
        return 1;

    // Input releases the batch immediately, subject to normal display pacing.
    for (const auto cause : {pointerInput, otherInput, windowChange, animationTick}) {
        frame.causes = hardwareChange;
        if (frame.readyAt(40'000, 41'000, true) != 50'000)
            return 1;
        frame.causes |= cause;
        if (frame.readyAt(40'100, 41'000, true) != 41'000 || frame.take() != (hardwareChange | cause))
            return 1;
    }

    // The display deadline can already be later. Hiding discards the whole batch.
    frame.causes = hardwareChange;
    if (frame.readyAt(60'000, 76'000, true) != 76'000 || frame.readyAt(76'000, 76'000, true) != 76'000)
        return 1;
    frame = {};
    if (frame.causes)
        return 1;
    frame.causes = hardwareChange;
    return frame.readyAt(80'000, 0, false) == 0 && frame.readyAt(80'000, 0, true) == 90'000 ? 0 : 1;
}
