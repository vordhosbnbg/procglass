#pragma once

#include "collect/linux/CollectorProtocol.hpp"
#include <memory>

namespace procglass::collector {
// One set of cumulative counters per server. Destroying the owner detaches every tracing link.
class DeviceIo {
  public:
    DeviceIo();
    ~DeviceIo();
    const IoBatch& sample(const SnapshotHeader& header, std::span<const ProcessCounters> processes);

  private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace procglass::collector
