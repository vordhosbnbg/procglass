#pragma once

#include "collect/linux/CollectorProtocol.hpp"

#include <memory>

struct bpf_object;
struct bpf_link;

namespace procglass::collector {

class TaskIterator {
  public:
    TaskIterator();
    ~TaskIterator();
    [[nodiscard]] std::expected<void, int> attach();
    [[nodiscard]] std::expected<SnapshotHeader, int> sample(Request request, std::span<ProcessCounters> records);

  private:
    std::unique_ptr<bpf_object, void (*)(bpf_object*)> object_;
    std::unique_ptr<bpf_link, int (*)(bpf_link*)> link_;
    long ticks_;
    int configuration_{-1};
    std::uint32_t includeCgroup_{};
};

} // namespace procglass::collector
