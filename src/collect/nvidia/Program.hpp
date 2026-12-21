#pragma once
#include "collect/nvidia/Topology.hpp"

namespace procglass::nvidia {
constexpr Word requiredCredits = 256;
struct Setting {
    Word offset, value, mask;
    bool operator==(const Setting&) const = default;
};
struct Batch {
    Word first, count;
    bool operator==(const Batch&) const = default;
};
template <class Plan> bool validSchedule(const Plan& plan, size_t capacity) {
    if (!plan.start || plan.count > plan.requests.size() || plan.start >= plan.count || plan.count - plan.start < 6 ||
        !plan.install || plan.install >= plan.start || plan.used > capacity)
        return false;
    Word next{}, markers{};
    std::uint64_t credits{};
    for (auto amount : plan.graphics)
        credits += amount;
    for (auto amount : plan.memory)
        credits += amount;
    if (credits != requiredCredits)
        return false;
    for (Word i = 0; i < plan.count; ++i) {
        const auto [first, count] = plan.requests[i];
        if (!count) {
            ++markers;
            if (first || i > plan.install || (i == plan.install && markers != 3))
                return false;
        } else {
            if (i == plan.install || first != next || count > 124 ||
                (i >= plan.start && i < plan.start + 4 && count != 1))
                return false;
            next += count;
        }
    }
    return markers == 3 && next == plan.used;
}

struct Schedule {
    // At most 84 SMs and 12 memory sources. Keep resets distinct from the
    // final credit installation, whose index depends on the setup length.
    std::array<Batch, 64> requests{};
    std::array<Word, 7> graphics{};
    std::array<Word, 6> memory{};
    Word count{}, used{}, start{}, install{};
    bool operator==(const Schedule&) const = default;
};

// Reset active groups before setup, then install memory and graphics
// credits in the opposite order. The unmeasured reference gets zero.
inline void visitCredits(bool install, const std::array<Word, 6>& memory, const std::array<Word, 7>& graphics,
                         auto add) {
    const auto group = [&](Word kind, const auto& amounts) {
        for (Word i = 0; i < amounts.size(); ++i)
            if (amounts[i])
                add(kind, i, install ? amounts[i] : 0);
    };
    if (install) {
        add(3, 0, 0);
        group(1, memory);
        group(2, graphics);
    } else {
        group(2, graphics);
        group(1, memory);
        add(3, 0, 0);
    }
}

struct Profile {
    // Two more TPCs than the reference, each with 2 x 34 metric settings
    // and six auxiliary operations. No growth after discovery.
    static constexpr Word capacity = 4232;
    std::array<Setting, capacity> operations{};
    Schedule plan{};

    bool wellFormed() const {
        return validSchedule(plan, operations.size());
    }
};

} // namespace procglass::nvidia
