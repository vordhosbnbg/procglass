#pragma once
#include "collect/WorkloadValues.hpp"

namespace procglass {
// One scan covers one PCI device. A DRM client can have many file descriptors,
// including descriptors inherited by other processes.
class IntelMemory {
  public:
    void sample(std::string_view bus, GpuMemorySnapshot& output, std::span<const unsigned> candidates = {},
                const char* root = "/proc");

  private:
    struct Client {
        std::uint64_t id;
        unsigned pid;
        std::uint64_t resident;
    };
    std::array<Client, AdapterClients::limit> clients_;
};
} // namespace procglass
