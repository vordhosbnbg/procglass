#pragma once
#include "collect/linux/NvidiaRecords.hpp"
#include <memory>
#include <span>
#include <string_view>

namespace procglass {
// A session owns one fixed-size DMA ring. The recorder consumes the batch synchronously.
class NvidiaCounters {
  public:
    using Time = std::chrono::milliseconds;
    NvidiaCounters();
    ~NvidiaCounters();
    [[nodiscard]] bool start(std::string_view bus, Time bootOrigin);
    void stop();
    [[nodiscard]] bool running() const {
        return bool(session_);
    }
    [[nodiscard]] std::span<const ga102::Interval> read(Time now);

  private:
    struct Session;
    std::unique_ptr<Session> session_;
    std::array<ga102::Interval, 21> batch_{};
};
} // namespace procglass
