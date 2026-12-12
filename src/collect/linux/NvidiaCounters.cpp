#include "collect/linux/NvidiaCounters.hpp"

#ifndef PROCGLASS_NVIDIA_COUNTERS
namespace procglass {
struct NvidiaCounters::Session {};
NvidiaCounters::NvidiaCounters() = default;
NvidiaCounters::~NvidiaCounters() = default;
bool NvidiaCounters::start(std::string_view, Time) {
    return false;
}
void NvidiaCounters::stop() {}
std::span<const ga102::Interval> NvidiaCounters::read(Time) {
    return {};
}
} // namespace procglass
#endif
