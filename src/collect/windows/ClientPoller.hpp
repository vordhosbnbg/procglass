#pragma once
#include "collect/AttributionCapture.hpp"
#include "collect/windows/CaptureClock.hpp"
#include "collect/windows/WddmClients.hpp"
#include <algorithm>
#include <atomic>
#include <semaphore>
#include <thread>

namespace procglass::windows::detail {
// One recording thread submits, then consumes at the next process scan. A
// blocked driver owns its request and scratch until it returns. Never enqueue
// another scan or join a late reply against a different pair of lifetimes.
template <class Reader = WddmClients, class Clock = CaptureClock> class ClientPoller {
  public:
    ClientPoller(Reader& reader, const Clock& clock)
        : reader_(reader), clock_(clock), worker_(&ClientPoller::run, this) {}
    ~ClientPoller() {
        stopping_.store(true);
        wake_.release();
        worker_.join();
    }
    [[nodiscard]] bool idle() const {
        return stage_.load() == Stage::idle;
    }

    // Recorder-thread diagnostics. Count one overrun per unfinished request,
    // even if the same call blocks many consecutive scans.
    [[nodiscard]] std::uint64_t requests() const {
        return requests_;
    }
    [[nodiscard]] std::uint64_t overruns() const {
        return overruns_;
    }

    void sample(AttributionCapture& capture, ClockReading at, bool usable, Milliseconds due, Milliseconds period,
                TrackingSources sources, std::uint64_t generation, std::span<const ProcessObservation> processes) {
        const auto stage = stage_.load();
        if (pending_) {
            pending_ = false;
            overruns_ += stage != Stage::idle;
            if (generation == generation_)
                publish(capture, at, usable, stage);
        }
        if (!usable || generation != generation_ || !remainedAwake(start_, at))
            prior_.reset();
        if (!usable || stage != Stage::idle)
            return;

        if (due < nextActivity_)
            sources.gpuBusy.reset();
        if (sources.gpuBusy.none() && sources.vram.none())
            return;
        if (sources.gpuBusy.any()) {
            if (due >= nextActivity_ + enginePeriod)
                prior_.reset();
            nextActivity_ = (due / enginePeriod + 1) * enginePeriod;
            count_ = std::min(processes.size(), keys_.size());
            std::ranges::transform(processes.first(count_), keys_.begin(), &ProcessObservation::key);
        }
        sources_ = sources;
        generation_ = generation;
        start_ = at;
        period_ = period;
        baseline_ = prior_;
        pending_ = true;
        ++requests_;
        stage_.store(Stage::running);
        wake_.release();
    }

  private:
    enum class Stage { running, memoryReady, idle };
    static constexpr Milliseconds enginePeriod{1000};
    struct Poll {
        ClockReading begin{}, end{};
        [[nodiscard]] std::optional<ClockReading> between(ClockReading first, ClockReading last) const {
            if (!remainedAwake(first, begin) || !remainedAwake(begin, end) || !remainedAwake(end, last))
                return {};
            return ClockReading{begin.boot + (end.boot - begin.boot) / 2, begin.awake + (end.awake - begin.awake) / 2};
        }
    };
    void run() {
        for (;;) {
            wake_.acquire();
            if (stopping_.load())
                return;
            if (sources_.vram.any()) {
                memory_.begin = clock_.now();
                reader_.readMemory(sources_);
                memory_.end = clock_.now();
            }
            if (sources_.gpuBusy.any()) {
                // Memory can still be joined if the subsequent engine query stalls.
                stage_.store(Stage::memoryReady);
                activity_.begin = clock_.now();
                if (!remainedAwake(start_, activity_.begin) || activity_.begin.boot - start_.boot >= period_) {
                    activity_.end = {};
                    continuous_ = false;
                    stage_.store(Stage::idle);
                    continue;
                }
                continuous_ = baseline_ && remainedAwake(*baseline_, activity_.begin) &&
                              activity_.begin.boot - baseline_->boot <= 2 * enginePeriod;
                reader_.readActivity(std::span(keys_).first(count_), sources_, continuous_);
                activity_.end = clock_.now();
            }
            stage_.store(Stage::idle);
        }
    }

    void publish(AttributionCapture& capture, ClockReading at, bool usable, Stage stage) {
        const auto time = [&](const Poll& poll) -> std::optional<ClockReading> {
            const auto result = poll.between(start_, at);
            if (!usable || !result || result->boot >= at.boot || !capture.history().at(result->boot))
                return {};
            return result;
        };
        const auto write = [&](Resource resource, const auto& enabled, Milliseconds when, Milliseconds period,
                               const auto* lists, std::optional<Microseconds> begin = {}) {
            for (std::size_t slot = 0; slot < enabled.size(); ++slot) {
                if (!enabled[slot])
                    continue;
                const auto* list = lists ? &(*lists)[slot] : nullptr;
                const bool available = list && list->available;
                capture.observeClients(resource, slot, when,
                                       available ? std::span<const GpuClientAmount>(list->values)
                                                 : std::span<const GpuClientAmount>{},
                                       available, available && !list->omitted, list ? list->omitted : 0, period, begin);
            }
        };
        if (sources_.vram.any()) {
            const auto memory = stage != Stage::running ? time(memory_) : std::nullopt;
            write(Resource::vram, sources_.vram, memory ? memory->boot : start_.boot, period_,
                  memory ? &reader_.readings().memory : nullptr);
        }
        if (sources_.gpuBusy.any()) {
            const auto activity = stage == Stage::idle ? time(activity_) : std::nullopt;
            if (prior_)
                write(Resource::gpu, sources_.gpuBusy, activity ? activity->boot : at.boot, enginePeriod,
                      activity && continuous_ ? &reader_.readings().activity : nullptr, prior_->boot);
            prior_ = activity;
        }
    }

    Reader& reader_;
    const Clock& clock_;
    // Recorder-only state. Releasing wake_ transfers the request below to
    // the worker. Publishing each stage returns its completed data.
    Milliseconds nextActivity_{};
    std::optional<ClockReading> prior_;
    bool pending_{};
    std::uint64_t requests_{}, overruns_{};
    TrackingSources sources_;
    std::uint64_t generation_{};
    ClockReading start_{};
    Milliseconds period_{};
    std::optional<ClockReading> baseline_;
    std::array<ProcessKey, ProcessObservation::limit> keys_;
    std::size_t count_{};
    Poll activity_, memory_;
    bool continuous_{};
    std::atomic<Stage> stage_{Stage::idle};
    std::atomic<bool> stopping_{};
    std::counting_semaphore<2> wake_{0};
    std::thread worker_;
};
} // namespace procglass::windows::detail
