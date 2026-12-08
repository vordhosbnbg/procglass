#include "collect/linux/CollectorClient.hpp"
#include "collect/linux/ProcessScan.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <poll.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

namespace {
using namespace procglass;
using namespace procglass::collector;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
constexpr auto samplePeriod = 100ms;
// Socket activation loads the BPF object before servicing the first request.
constexpr auto activationTimeout = 3s;

struct Batch {
    std::span<const ProcessCounters> rows;
    unsigned skipped{};
    pid_t listener{};
};

class Probe {
  public:
    explicit Probe(const char* path) {
        if (path)
            client_ = std::make_unique<Client>(path);
    }

    std::expected<Batch, int> read(std::chrono::milliseconds timeout = samplePeriod) {
        if (!client_) {
            if (!proc_.sample(ProcessRead::cpuOnly))
                return std::unexpected(EIO);
            const auto tasks = proc_.processes();
            for (std::size_t i = 0; i < tasks.size(); ++i) {
                records_[i] = {.startTicks = tasks[i].key.started,
                               .cpuNs = tasks[i].cpuTicks * tickNs,
                               .pid = tasks[i].key.pid,
                               .available = cpu};
            }
            return Batch{std::span(records_).first(tasks.size()), proc_.coverage().missed + proc_.coverage().overflow};
        }
        if (const auto sent = client_->request(); !sent)
            return std::unexpected(sent.error());
        pollfd ready{client_->pendingFd(), POLLIN, 0};
        ucred peer{};
        socklen_t size = sizeof(peer);
        if (getsockopt(ready.fd, SOL_SOCKET, SO_PEERCRED, &peer, &size) < 0)
            return std::unexpected(errno);
        const auto polled = poll(&ready, 1, static_cast<int>(timeout.count()));
        if (polled <= 0) {
            client_->disconnect();
            return std::unexpected(!polled ? ETIMEDOUT : errno);
        }
        auto snapshot = client_->receive(records_);
        if (!snapshot)
            return std::unexpected(snapshot.error());
        if (snapshot->status != Status::ok)
            return std::unexpected(EIO);
        return Batch{std::span(records_).first(snapshot->count), snapshot->omitted + snapshot->unavailable, peer.pid};
    }

    const std::uint64_t tickNs = 1000000000u / static_cast<std::uint64_t>(sysconf(_SC_CLK_TCK));

  private:
    ProcessScan proc_;
    std::unique_ptr<Client> client_;
    std::array<ProcessCounters, recordLimit> records_{};
};

std::optional<ProcessCounters> find(const Batch& batch, pid_t pid) {
    const auto at = std::ranges::find(batch.rows, static_cast<std::uint32_t>(pid), &ProcessCounters::pid);
    if (at == batch.rows.end() || !(at->available & cpu))
        return {};
    return *at;
}

int parity(const char* path) {
    Probe kernel(path), disk(nullptr);
    std::array<std::jthread, 2> threads;
    for (auto& thread : threads)
        thread = std::jthread([](std::stop_token stop) {
            while (!stop.stop_requested())
                std::atomic_signal_fence(std::memory_order_seq_cst);
        });
    const auto pid = getpid();
    std::uint64_t first = 0, last = 0;
    for (unsigned sample = 0; sample < 12; ++sample) {
        if (sample == 8) {
            for (auto& thread : threads)
                thread.request_stop();
            for (auto& thread : threads)
                thread.join();
        }
        const auto beforeBatch = disk.read();
        if (!beforeBatch)
            return 1;
        const auto before = find(*beforeBatch, pid);
        const auto bpfBatch = kernel.read(sample == 0 ? activationTimeout : samplePeriod);
        if (!bpfBatch) {
            std::fprintf(stderr, "BPF sample %u: %s\n", sample, std::strerror(bpfBatch.error()));
            return 1;
        }
        const auto bpf = find(*bpfBatch, pid);
        const auto afterBatch = disk.read();
        const auto after = afterBatch ? find(*afterBatch, pid) : std::nullopt;
        if (!before || !bpf || !after)
            return 1;
        std::printf("%u pid=%d started=%llu before=%llu bpf=%llu after=%llu count=%zu missed=%u\n", sample, pid,
                    static_cast<unsigned long long>(bpf->startTicks), static_cast<unsigned long long>(before->cpuNs),
                    static_cast<unsigned long long>(bpf->cpuNs), static_cast<unsigned long long>(after->cpuNs),
                    bpfBatch->rows.size(), bpfBatch->skipped);
        const auto tolerance = 3 * disk.tickNs;
        if (bpf->startTicks != before->startTicks || bpf->startTicks != after->startTicks ||
            bpf->cpuNs + tolerance < before->cpuNs || bpf->cpuNs > after->cpuNs + tolerance || bpf->cpuNs < last)
            return 1;
        if (!sample)
            first = bpf->cpuNs;
        last = bpf->cpuNs;
        std::this_thread::sleep_for(samplePeriod);
    }
    return last - first < 100000000u;
}

double ms(timeval t) {
    return 1000. * t.tv_sec + t.tv_usec / 1000.;
}

int measure(const char* path, unsigned count) {
    Probe probe(path);
    for (unsigned i = 0; i < 10; ++i) {
        if (const auto loaded = probe.read(i == 0 ? activationTimeout : samplePeriod); !loaded) {
            std::fprintf(stderr, "warm workload source: %s\n", std::strerror(loaded.error()));
            return 1;
        }
        std::this_thread::sleep_for(samplePeriod);
    }

    std::vector<double> duration;
    duration.reserve(count);
    std::size_t records = 0;
    unsigned skipped = 0, misses = 0;
    pid_t listener = 0;
    rusage before{}, after{};
    getrusage(RUSAGE_SELF, &before);
    std::puts("begin");
    std::fflush(stdout);
    const auto start = Clock::now();
    for (unsigned i = 0; i < count; ++i) {
        std::this_thread::sleep_until(start + i * samplePeriod);
        const auto sample = Clock::now();
        if (sample >= start + (i + 1) * samplePeriod) {
            ++misses;
            continue;
        }
        const auto batch = probe.read();
        const auto cost = std::chrono::duration<double, std::milli>(Clock::now() - sample).count();
        duration.push_back(cost);
        misses += !batch || cost >= samplePeriod.count();
        if (batch) {
            records += batch->rows.size();
            skipped += batch->skipped;
            listener = batch->listener;
        }
    }
    getrusage(RUSAGE_SELF, &after);
    if (duration.empty())
        return 1;
    std::ranges::sort(duration);
    std::printf("source=%s samples=%u records=%zu omitted_or_unavailable=%u missed=%u listener_pid=%d "
                "p50_ms=%.3f p95_ms=%.3f user_ms=%.3f system_ms=%.3f\n",
                path ? "bpf" : "procfs", count, records, skipped, misses, listener, duration[duration.size() / 2],
                duration[(95 * duration.size() - 1) / 100], ms(after.ru_utime) - ms(before.ru_utime),
                ms(after.ru_stime) - ms(before.ru_stime));
    return misses != 0;
}
} // namespace

int main(int argc, char** argv) {
    if (argc == 3 && std::string_view(argv[1]) == "parity")
        return parity(argv[2]);
    if ((argc == 3 && std::string_view(argv[1]) == "procfs") || (argc == 4 && std::string_view(argv[1]) == "bpf")) {
        const auto* arg = argv[argc - 1];
        const auto* end = arg + std::strlen(arg);
        unsigned count{};
        const auto parsed = std::from_chars(arg, end, count);
        if (parsed.ec == std::errc{} && parsed.ptr == end && count && count <= 36000)
            return measure(argc == 4 ? argv[2] : nullptr, count);
    }
    std::fputs("Usage: procglass_workload_cpu_probe procfs SAMPLES | bpf SOCKET SAMPLES | parity SOCKET\n", stderr);
    return 2;
}
