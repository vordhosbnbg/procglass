#pragma once
#include "windowsTraceWorker.hpp"

#include <algorithm>
#include <array>
#include <tuple>

namespace procglass::windows::probe {
// The controller creates and checks one thread at a time. Release each handle
// promptly so Windows is free to reuse its TID in a later, disjoint interval.
struct ThreadTrial {
    struct Reference {
        DWORD tid;
        LONGLONG before, after;
    };
    struct Boundary {
        DWORD tid;
        LONGLONG stamp;
        bool start;
    };
    struct Result {
        unsigned matched{}, reused{};
    };
    static constexpr unsigned target = 1250;
    std::array<Reference, target> references{};
    // Only the consumer writes boundaries. Allow for the consumer itself and
    // runtime threads in this process. No data for unrelated threads is kept.
    std::array<Boundary, 2 * target + 64> boundaries{};
    unsigned launched{}, recorded{};
    bool overflow{};
    const DWORD pid = GetCurrentProcessId();

    static DWORD WINAPI run(void*) {
        return 0;
    }
    bool launch() {
        if (launched >= target)
            return false;
        DWORD tid{};
        const auto before = ticks();
        auto handle = detail::ownHandle(CreateThread(nullptr, 0, run, nullptr, 0, &tid));
        if (!handle || WaitForSingleObject(handle.get(), 1000) != WAIT_OBJECT_0)
            return false;
        const auto after = ticks();
        DWORD result{};
        if (!tid || GetThreadId(handle.get()) != tid || GetProcessIdOfThread(handle.get()) != pid ||
            !GetExitCodeThread(handle.get(), &result) || result)
            return false;
        references[launched++] = {tid, before, after};
        return true;
    }
    void observe(Identity owner, LONGLONG stamp, bool start) {
        if (owner.pid != pid)
            return;
        if (recorded == boundaries.size()) {
            overflow = true;
            return;
        }
        boundaries[recorded++] = {owner.tid, stamp, start};
    }

    // Only after ProcessTrace has drained. Require exactly one start and one
    // end in the independent handle bracket, regardless of delivery order.
    Result check() {
        Result result;
        if (overflow)
            return result;
        const auto last = boundaries.begin() + recorded;
        std::sort(boundaries.begin(), last,
                  [](Boundary a, Boundary b) { return std::tie(a.tid, a.stamp) < std::tie(b.tid, b.stamp); });
        std::sort(references.begin(), references.begin() + launched,
                  [](Reference a, Reference b) { return std::tie(a.tid, a.before) < std::tie(b.tid, b.before); });
        auto it = boundaries.begin();
        for (unsigned i = 0; i < launched; ++i) {
            const auto& ref = references[i];
            if (i && references[i - 1].tid == ref.tid) {
                ++result.reused;
                if (references[i - 1].after >= ref.before)
                    return {};
            }
            while (it != last && std::tie(it->tid, it->stamp) < std::tie(ref.tid, ref.before))
                ++it;
            auto begin = it;
            while (it != last && it->tid == ref.tid && it->stamp <= ref.after)
                ++it;
            if (it - begin == 2 && begin[0].start && !begin[1].start && begin[0].stamp < begin[1].stamp)
                ++result.matched;
        }
        return result;
    }
};
} // namespace procglass::windows::probe
