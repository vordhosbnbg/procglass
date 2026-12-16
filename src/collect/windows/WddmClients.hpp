#pragma once
#include "collect/WorkloadValues.hpp"
#include <memory>

namespace procglass::windows {
class GpuSampler;
using AdapterLuids = std::array<std::uint64_t, GpuPercentages::capacity>;
namespace detail {
struct Instance {
    std::uint64_t luid{};
    unsigned pid{}, engine{};
};
[[nodiscard]] std::optional<Instance> parseInstance(std::wstring_view name, bool engine);
struct EngineKey {
    std::uint64_t luid{};
    ProcessKey process;
    unsigned engine{};
    auto operator<=>(const EngineKey&) const = default;
};
struct EngineCounter {
    // A rejected row keeps its timestamp but cannot supply a running-time baseline.
    static constexpr std::int64_t invalid = -1;
    EngineKey key;
    std::int64_t running{}, time{};
};
struct ClientList {
    std::vector<GpuClientAmount> values;
    unsigned omitted{};
    bool available{};
    void reset();
    void addEngine(unsigned pid, double fraction);
    void appendMemory(unsigned pid, double bytes);
    void finishMemory();
};
struct SnapshotClock {
    std::uint64_t last{};
    bool accept(std::uint64_t stamp) {
        if (stamp <= last)
            return false;
        last = stamp;
        return true;
    }
};
class Engines {
  public:
    static constexpr unsigned limit = 8192;
    void begin(bool continuous);
    bool append(EngineCounter reading);
    void finish(const AdapterLuids& adapters, std::span<ClientList> output);

  private:
    std::vector<EngineCounter> previous_, current_;
};
} // namespace detail

struct ClientReadings {
    explicit ClientReadings(const AdapterLuids& adapters);
    std::array<detail::ClientList, GpuPercentages::capacity> activity, memory;
};
class WddmClients {
  public:
    explicit WddmClients(const GpuSampler& gpu);
    ~WddmClients();
    WddmClients(const WddmClients&) = delete;
    WddmClients& operator=(const WddmClients&) = delete;
    // Lists borrow the sampler until the next call.
    void readActivity(std::span<const ProcessKey> processes, const TrackingSources& sources, bool continuous);
    void readMemory(const TrackingSources& sources);
    [[nodiscard]] const ClientReadings& readings() const;
    [[nodiscard]] const AdapterLuids& adapters() const;

  private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace procglass::windows
