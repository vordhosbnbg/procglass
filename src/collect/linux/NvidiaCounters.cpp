#include "collect/linux/NvidiaCounters.hpp"

namespace procglass {
struct NvidiaCounters::Session {};
NvidiaCounters::NvidiaCounters() = default;
NvidiaCounters::~NvidiaCounters() = default;
bool NvidiaCounters::start(std::string_view, Time) {
    return false;
}
void NvidiaCounters::stop() {}
std::span<const GpuCounterInterval> NvidiaCounters::read(Time) {
    return {};
}
} // namespace procglass
