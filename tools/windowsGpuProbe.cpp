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
                        std::printf("slot=%zu time_ms=%lld pid=%u %s=%.5f\n", i,
                                    static_cast<long long>(reading->begin.count() / 1000), client.pid,
                                    gpu ? "activity" : "bytes", client.amount);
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
    if (argc == 2 && std::string_view(argv[1]) == "--allocate")
        return worker(true);
    if (argc == 2 && std::string_view(argv[1]) == "--exercise")
        return worker(false);
    return 2;
}
