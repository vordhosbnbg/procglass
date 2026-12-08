#pragma once
#include "collect/linux/CollectorProtocol.hpp"
#include <memory>

struct bpf_object;
struct bpf_link;

namespace procglass::collector {
class SchedulerEvents {
  public:
    SchedulerEvents();
    ~SchedulerEvents();
    [[nodiscard]] std::expected<void, int> prepare();
    [[nodiscard]] std::expected<void, int> quiesce();
    [[nodiscard]] std::expected<SnapshotHeader, int> sample(Request request, std::span<ProcessCounters> records);

  private:
    [[nodiscard]] std::expected<void, int> attach();
    std::unique_ptr<bpf_object, void (*)(bpf_object*)> object_;
    std::unique_ptr<bpf_link, int (*)(bpf_link*)> runtime_, exit_;
    long ticks_;
    int rows_{-1}, loss_{-1};
    std::uint64_t lastLoss_{};
};
} // namespace procglass::collector
