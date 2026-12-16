// Independent QPC/GPU clock pairs for the direct Windows PM diagnostic.
// Use a separate process so this command queue never enters the sampler.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <charconv>
#include <cstdio>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <string_view>
#include <windows.h>
#include <wrl/client.h>

int main(int argc, char** argv) {
    using Microsoft::WRL::ComPtr;
    unsigned seconds{};
    if (argc != 2)
        return 2;
    const std::string_view value(argv[1]);
    const auto* end = value.data() + value.size();
    const auto parsed = std::from_chars(value.data(), end, seconds);
    if (parsed.ec != std::errc{} || parsed.ptr != end || !seconds || seconds > 360)
        return 2;
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter1> adapter;
    DXGI_ADAPTER_DESC1 desc{};
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) || FAILED(factory->EnumAdapters1(0, &adapter)) ||
        FAILED(adapter->GetDesc1(&desc)) || desc.VendorId != 0x10de)
        return 1;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    D3D12_COMMAND_QUEUE_DESC config{};
    UINT64 frequency{};
    LARGE_INTEGER hz{};
    if (FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))) ||
        FAILED(device->CreateCommandQueue(&config, IID_PPV_ARGS(&queue))) ||
        FAILED(queue->GetTimestampFrequency(&frequency)) || !QueryPerformanceFrequency(&hz))
        return 1;
    std::printf("luid=%llu gpu_hz=%llu qpc_hz=%lld\n",
                (static_cast<UINT64>(desc.AdapterLuid.HighPart) << 32) | desc.AdapterLuid.LowPart, frequency,
                hz.QuadPart);
    const auto deadline = GetTickCount64() + seconds * 1000;
    while (GetTickCount64() < deadline) {
        LARGE_INTEGER before{}, after{};
        UINT64 gpu{}, cpu{};
        if (!QueryPerformanceCounter(&before) || FAILED(queue->GetClockCalibration(&gpu, &cpu)) ||
            !QueryPerformanceCounter(&after))
            return 1;
        std::printf("gpu=%llu cpu=%llu begin=%lld end=%lld\n", gpu, cpu, before.QuadPart, after.QuadPart);
        if (std::fflush(stdout) != 0)
            return 1;
        Sleep(25);
    }
}
