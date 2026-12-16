#include "collect/windows/NativeHandle.hpp"
#include "collect/windows/Recorder.hpp"
#include <cstdio>
#include <d3d11.h>
#include <string_view>
#include <wrl/client.h>

int runGpuWorker();

namespace {
using namespace procglass;
using namespace std::chrono_literals;
using Microsoft::WRL::ComPtr;

int worker(bool allocate) {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device,
                                 nullptr, &context)))
        return 2;
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = desc.Height = allocate ? 8192 : 2048;
    desc.ArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> source, destination;
    ComPtr<ID3D11RenderTargetView> view;
    if (FAILED(device->CreateTexture2D(&desc, nullptr, &source)) ||
        FAILED(device->CreateRenderTargetView(source.Get(), nullptr, &view)) ||
        (!allocate && FAILED(device->CreateTexture2D(&desc, nullptr, &destination))))
        return 2;
    const auto stop = GetTickCount64() + 9000;
    float color[]{.25f, .5f, .75f, 1.f};
    do {
        color[0] = 1.f - color[0];
        context->ClearRenderTargetView(view.Get(), color);
        if (!allocate)
            for (unsigned i = 0; i < 16; ++i)
                context->CopyResource(destination.Get(), source.Get());
        context->Flush();
        Sleep(allocate ? 9000 : 2);
    } while (GetTickCount64() < stop);
    return 0;
}

// Two workers keep their textures alive across the read. Return a reading only
// after its lifetime join and publication, one process scan after collection.
int memoryTrial(bool fast) {
    auto starting = windows::Recorder::start(true, {}, SamplingInterval{5}, fast);
    if (!starting)
        return 1;
    auto& recorder = **starting;
    const auto period = windows::Recorder::processPeriod(fast);
    CpuSnapshot snapshot;
    WorkloadHistory history;
    struct Pair {
        Microseconds time{};
        std::size_t device{};
        std::array<SubjectRef, 2> refs{};
        std::array<std::uint64_t, 2> bytes{};
        bool operator==(const Pair&) const = default;
    };
    const auto pairAt = [](const WorkloadHistory& work, std::size_t slot, const DeviceWorkFrame& frame) {
        Pair result{frame.begin, slot};
        std::size_t count{};
        for (auto part : work.clients(Resource::vram, slot, frame))
            for (const auto& client : part) {
                if (client.subject == noSubject)
                    continue;
                const auto& meta = work.metadata(client.subject);
                if (meta.name() != "procglass_windows_gpu_probe.exe" || client.pid == GetCurrentProcessId())
                    continue;
                if (count == result.refs.size())
                    return Pair{};
                result.refs[count] = meta.ref;
                result.bytes[count++] = static_cast<std::uint64_t>(client.amount);
            }
        return count == result.refs.size() ? result : Pair{};
    };
    std::array<Pair, 128> retained{};
    std::size_t total{};
    char command[16];
    while (std::fgets(command, sizeof(command), stdin)) {
        if (command[0] == 'v') {
            Sleep(static_cast<DWORD>(period.count() * 3));
            WorkloadHistory final;
            if (!total || !recorder.readLatest(snapshot, true, &final) || !final.frameCount())
                return 2;
            for (const auto& saved : std::span(retained).first(total)) {
                const auto* frame = final.deviceAt(Resource::vram, saved.device, saved.time, saved.time + 1us);
                if (!frame || pairAt(final, saved.device, *frame) != saved)
                    return 3;
                for (auto ref : saved.refs)
                    for (const auto& active : final.frame(final.frameCount() - 1).liveSamples())
                        if (final.metadata(active.subject).process == final.metadata(ref.slot).process)
                            return 4;
            }
            std::printf("%zu\n", total);
            return 0;
        }
        if (total == retained.size())
            return 5;
        auto& next = retained[total];
        const auto deadline = GetTickCount64() + 5000;
        while (!next.refs[0].serial) {
            if (GetTickCount64() >= deadline || WaitForSingleObject(recorder.notification(), 1500) != WAIT_OBJECT_0 ||
                !recorder.readLatest(snapshot, true, &history))
                return 6;
            if (history.frameCount() < 4)
                continue;
            const auto time = history.frame(history.frameCount() - 1).end;
            for (std::size_t slot = 0; slot < recorder.devices().gpus.size(); ++slot) {
                const auto* frame = history.deviceObservation(Resource::vram, slot, time).reading;
                if (!frame || !frame->available || frame->period != period ||
                    (total && frame->begin <= retained[total - 1].time))
                    continue;
                next = pairAt(history, slot, *frame);
                if (next.refs[0].serial)
                    break;
            }
        }
        LARGE_INTEGER published{};
        QueryPerformanceCounter(&published);
        std::printf("%lld %lld %zu", published.QuadPart, static_cast<long long>(next.time.count()), next.device);
        for (std::size_t w = 0; w < next.refs.size(); ++w)
            std::printf(" %u %llu", history.metadata(next.refs[w].slot).process.pid,
                        static_cast<unsigned long long>(next.bytes[w]));
        std::puts("");
        std::fflush(stdout);
        ++total;
    }
    return 7;
}

int busyTrial(bool fast) {
    auto starting = windows::Recorder::start(false, {}, SamplingInterval{fast ? 1 : 5});
    if (!starting)
        return 1;
    auto& recorder = **starting;
    // Calibrate in this process. Waiting for the parent to read a message
    // includes pipe delivery and scheduling delay in every timestamp.
    const auto utc = [] {
        FILETIME time;
        GetSystemTimePreciseAsFileTime(&time);
        const auto ticks = (std::uint64_t{time.dwHighDateTime} << 32) | time.dwLowDateTime;
        return ticks / 10 - 11644473600000000ULL;
    };
    const auto before = utc();
    const auto elapsed = recorder.elapsed();
    const auto after = utc();
    std::printf("%llu %lld %llu\n", before, static_cast<long long>(elapsed.count()), after);
    std::fflush(stdout);
    CpuSnapshot snapshot;
    do {
        if (WaitForSingleObject(recorder.notification(), 3000) != WAIT_OBJECT_0 || !recorder.readLatest(snapshot, true))
            return 1;
        const auto ready = recorder.elapsed();
        for (std::size_t slot = 0; slot < snapshot.devices.gpus.size(); ++slot) {
            const auto* latest = snapshot.hardware.latestBusy(slot);
            if (latest && latest->end > ready) {
                std::fprintf(stderr, "Busy window for slot %zu ends at %lld ms, reader at %lld ms\n", slot,
                             latest->end.count(), ready.count());
                return 1;
            }
        }
    } while (recorder.elapsed() < 16s);
    bool found{};
    for (std::size_t slot = 0; slot < snapshot.devices.gpus.size(); ++slot) {
        const auto& history = snapshot.hardware;
        if (!history.timedBusy(slot))
            continue;
        history.forMetric(Metric::gpuBusy, slot, [&](const auto& ring) {
            for (const auto part : ring.intervals())
                for (const auto& window : part) {
                    std::printf("%zu %lld %lld %.0f\n", slot, static_cast<long long>(window.begin.count()),
                                static_cast<long long>(window.end.count()), 100 * window.value(Metric::gpuBusy, slot));
                    found = true;
                }
        });
    }
    return found ? 0 : 1;
}

int sample() {
    auto recorder = windows::Recorder::start(true);
    if (!recorder)
        return 1;
    std::puts("Ready");
    std::fflush(stdout);
    Sleep(10500);
    CpuSnapshot snapshot;
    WorkloadHistory history;
    if (!(*recorder)->readLatest(snapshot, true, &history))
        return 1;
    for (std::size_t i = 0; i < snapshot.devices.gpus.size(); ++i) {
        const auto reading = snapshot.hardware.latestTemperatureReading(Metric::gpuTemperature, i);
        if (std::isfinite(reading.value))
            std::printf("slot=%zu time_ms=%lld temperature_C=%.1f\n", i, static_cast<long long>(reading.time.count()),
                        reading.value);
    }
    bool foundActivity = false, foundMemory = false;
    for (std::size_t i = 0; i < (*recorder)->devices().gpus.size(); ++i)
        for (const auto resource : {Resource::gpu, Resource::vram}) {
            auto time = Microseconds{snapshot.end};
            while (time > 0us) {
                const auto* reading = history.deviceObservation(resource, i, time).reading;
                if (!reading)
                    break;
                time = reading->begin - 1us;
                for (auto part : history.clients(resource, i, *reading))
                    for (const auto& client : part) {
                        if (client.subject == noSubject ||
                            history.metadata(client.subject).name() != "procglass_windows_gpu_probe.exe" ||
                            client.pid == GetCurrentProcessId())
                            continue;
                        const bool gpu = resource == Resource::gpu;
                        if (gpu && (!reading->interval || reading->period != 1s || reading->end <= reading->begin))
                            return 1;
                        std::printf(
                            "slot=%zu time_ms=%lld window_us=%lld pid=%u %s=%.5f\n", i,
                            static_cast<long long>(reading->begin.count() / 1000),
                            static_cast<long long>(reading->interval ? (reading->end - reading->begin).count() : 0),
                            client.pid, gpu ? "activity" : "bytes", client.amount);
                        foundActivity |= gpu && client.amount > 0;
                        foundMemory |= !gpu && client.amount >= 256 * 1024 * 1024;
                    }
            }
        }
    std::printf("hardware_ms=%lld\n",
                static_cast<long long>(snapshot.history.summarize(0ms, snapshot.end).covered.count()));
    return foundActivity && foundMemory ? 0 : 1;
}
} // namespace
int main(int argc, char** argv) {
    if (argc == 1)
        return sample();
    if (argc == 2 && std::string_view(argv[1]) == "--worker")
        return runGpuWorker();
    if (argc == 3 && std::string_view(argv[1]) == "--busy") {
        const auto period = std::string_view(argv[2]);
        if (period == "100" || period == "500")
            return busyTrial(period == "100");
    }
    if (argc == 3 && std::string_view(argv[1]) == "--memory") {
        const auto period = std::string_view(argv[2]);
        if (period == "100" || period == "500")
            return memoryTrial(period == "100");
    }
    if (argc == 2 && std::string_view(argv[1]) == "--allocate")
        return worker(true);
    if (argc == 2 && std::string_view(argv[1]) == "--exercise")
        return worker(false);
    return 2;
}
