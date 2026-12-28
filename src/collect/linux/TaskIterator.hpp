#pragma once

#include "collect/linux/CollectorProtocol.hpp"

#include <memory>

struct bpf_object;
struct bpf_link;
struct TaskBatch;

namespace procglass::collector {

class DrmIterator {
  public:
    DrmIterator();
    void mark(int client, std::span<ProcessCounters> tasks);

  private:
    std::unique_ptr<bpf_link, int (*)(bpf_link*)> link_;
};

class TaskIterator {
  public:
    TaskIterator();
    ~TaskIterator();
    [[nodiscard]] std::expected<void, int> attach();
    [[nodiscard]] std::expected<SnapshotHeader, int> sample(Request request, std::span<ProcessCounters> records);

  private:
    std::unique_ptr<bpf_object, void (*)(bpf_object*)> object_;
    std::unique_ptr<bpf_link, int (*)(bpf_link*)> link_;
    const long ticks_, pageSize_;
    int configuration_{-1};
    std::uint32_t sampleFields_{};
    bool residentSupported_{};
    TaskBatch* batch_{};
};

} // namespace procglass::collector
