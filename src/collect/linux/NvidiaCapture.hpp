#pragma once
#include "core/HardwareHistory.hpp"
#include <algorithm>
#include <bitset>
#include <chrono>
#include <span>

namespace procglass {
// The recorder owns one profiler. Only a previously acquired adapter gets
// automatic retries. Initial failures can mean unsupported hardware or a
// denied reservation, so they wait for a settings or tracking change.
class NvidiaCapture {
  public:
    static constexpr auto none = GpuPercentages::capacity;
    using Mask = std::bitset<none>;

    explicit NvidiaCapture(Milliseconds bootOrigin) : bootOrigin_(bootOrigin) {}

    [[nodiscard]] Milliseconds deadline() const {
        return deadline_;
    }
    [[nodiscard]] std::size_t activeSlot() const {
        return measured_ ? slot_ : none;
    }

    // The returned intervals borrow session storage until the next poll.
    [[nodiscard]] std::span<const GpuCounterInterval> poll(auto& session, const auto& sampler, Mask tracked,
                                                           bool changed, Milliseconds now, Milliseconds awake) {
        using namespace std::chrono_literals;
        const bool removed = slot_ != none && !tracked[slot_];
        if (changed || removed) {
            attempted_.reset();
            retryDelay_ = 1s;
            if (removed)
                session.stop();
            if (!session.running()) {
                slot_ = none;
                measured_ = false;
                deadline_ = Milliseconds::max();
            }
        }

        if (session.running()) {
            if (std::chrono::abs((now - awake) - suspended_) > 2ms || !sampler.canProfile(slot_)) {
                session.stop();
                retry(now);
                return {};
            }
            const auto batch = session.read(now);
            if (!session.running()) {
                retry(now);
                return {};
            }
            if (!batch.empty()) {
                measured_ = true;
                retryDelay_ = 1s;
            }
            // Drain even when hardware updates are ten seconds apart.
            deadline_ = now + 1s;
            return batch;
        }

        const auto& devices = sampler.devices().gpus;
        if (slot_ != none) {
            if (now < deadline_)
                return {};
            if (!sampler.canProfile(slot_) || !session.start(devices[slot_].id, bootOrigin_)) {
                retry(now);
                return {};
            }
        } else {
            for (std::size_t i = 0; i < devices.size() && i < none; ++i) {
                if (!tracked[i] || attempted_[i] || !sampler.canProfile(i))
                    continue;
                attempted_.set(i);
                if (session.start(devices[i].id, bootOrigin_)) {
                    slot_ = i;
                    break;
                }
            }
            if (slot_ == none)
                return {};
        }
        suspended_ = now - awake;
        deadline_ = now + 1s;
        return {};
    }

  private:
    void retry(Milliseconds now) {
        measured_ = false;
        deadline_ = now + retryDelay_;
        retryDelay_ = std::min(retryDelay_ * 2, Milliseconds{std::chrono::minutes{1}});
    }

    Milliseconds bootOrigin_, suspended_{}, deadline_{Milliseconds::max()}, retryDelay_{1000};
    Mask attempted_;
    std::size_t slot_{none};
    bool measured_{};
};
} // namespace procglass
