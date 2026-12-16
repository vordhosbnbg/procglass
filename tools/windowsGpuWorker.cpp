#include "collect/windows/NativeHandle.hpp"
#include <cstdio>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_3.h>
#include <string_view>
#include <wrl/client.h>

namespace {
using Microsoft::WRL::ComPtr;

constexpr char shaders[] = R"(
float4 vertex(uint id : SV_VertexID) : SV_Position {
    return float4(id == 2 ? 3 : -1, id == 1 ? 3 : -1, 0, 1);
}
float4 shade(float2 p) {
    float x = dot(p, float2(.031, .057));
    [unroll] for (int i = 0; i != 32; ++i) x = frac(x * x + x * 1.7 + .13);
    return float4(x, x * x, 1 - x, 1);
}
float4 pixel(float4 p : SV_Position) : SV_Target { return shade(p.xy); }
RWTexture2D<float4> outputTexture : register(u0);
[numthreads(16, 16, 1)]
void compute(uint3 p : SV_DispatchThreadID) { outputTexture[p.xy] = shade(p.xy); }
)";

bool compile(const char* name, const char* target, ComPtr<ID3DBlob>& code) {
    ComPtr<ID3DBlob> errors;
    const auto hr =
        D3DCompile(shaders, sizeof(shaders) - 1, nullptr, nullptr, nullptr, name, target, 0, 0, &code, &errors);
    if (FAILED(hr) && errors)
        std::fputs(static_cast<const char*>(errors->GetBufferPointer()), stderr);
    return SUCCEEDED(hr);
}

struct Worker {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Texture2D> source, destination, allocation;
    ComPtr<ID3D11RenderTargetView> view;
    ComPtr<ID3D11UnorderedAccessView> output;
    ComPtr<ID3D11VertexShader> vertex;
    ComPtr<ID3D11PixelShader> pixel;
    ComPtr<ID3D11ComputeShader> compute;
    ComPtr<ID3D11Query> disjoint, start, finish;
    D3D11_TEXTURE2D_DESC desc{};

    bool init() {
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                     &device, nullptr, &context)))
            return false;
        ComPtr<ID3DBlob> vs, ps, cs;
        if (!compile("vertex", "vs_5_0", vs) || !compile("pixel", "ps_5_0", ps) || !compile("compute", "cs_5_0", cs) ||
            FAILED(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &vertex)) ||
            FAILED(device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &pixel)) ||
            FAILED(device->CreateComputeShader(cs->GetBufferPointer(), cs->GetBufferSize(), nullptr, &compute)))
            return false;
        desc.Width = desc.Height = 2048;
        desc.ArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_UNORDERED_ACCESS;
        const D3D11_QUERY_DESC timer{D3D11_QUERY_TIMESTAMP, 0}, check{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &source)) ||
            FAILED(device->CreateTexture2D(&desc, nullptr, &destination)) ||
            FAILED(device->CreateRenderTargetView(source.Get(), nullptr, &view)) ||
            FAILED(device->CreateUnorderedAccessView(destination.Get(), nullptr, &output)) ||
            FAILED(device->CreateQuery(&check, &disjoint)) || FAILED(device->CreateQuery(&timer, &start)) ||
            FAILED(device->CreateQuery(&timer, &finish)))
            return false;
        const D3D11_VIEWPORT viewport{0, 0, 2048, 2048, 0, 1};
        context->RSSetViewports(1, &viewport);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(vertex.Get(), nullptr, 0);
        context->PSSetShader(pixel.Get(), nullptr, 0);
        context->CSSetShader(compute.Get(), nullptr, 0);
        desc.Width = desc.Height = 4096;
        return true;
    }

    template <class T> bool result(ID3D11Query* query, T& data) {
        const auto limit = GetTickCount64() + 3000;
        HRESULT status;
        while ((status = context->GetData(query, &data, sizeof(data), 0)) == S_FALSE) {
            if (GetTickCount64() >= limit)
                return false;
            Sleep(0);
        }
        return status == S_OK;
    }

    bool burst(std::string_view kind, unsigned count) {
        LARGE_INTEGER before{}, after{};
        QueryPerformanceCounter(&before);
        // Keep the 64 MiB texture alive through the observer's next read.
        if (allocation) {
            allocation.Reset();
            context->Flush();
            ComPtr<IDXGIDevice3> graphics;
            if (FAILED(device.As(&graphics)))
                return false;
            graphics->Trim();
        }
        if (kind == "idle") {
            QueryPerformanceCounter(&after);
            std::printf("%lld %lld 0 0 0\n", before.QuadPart, after.QuadPart);
            return true;
        }
        context->Begin(disjoint.Get());
        context->End(start.Get());
        if (kind == "render") {
            context->OMSetRenderTargets(1, view.GetAddressOf(), nullptr);
            for (unsigned i = 0; i < count; ++i)
                context->Draw(3, 0);
            context->OMSetRenderTargets(0, nullptr, nullptr);
        } else if (kind == "compute" || kind == "saturate") {
            context->CSSetUnorderedAccessViews(0, 1, output.GetAddressOf(), nullptr);
            for (unsigned i = 0; i < count; ++i)
                context->Dispatch(128, 128, 1);
            ID3D11UnorderedAccessView* clear{};
            context->CSSetUnorderedAccessViews(0, 1, &clear, nullptr);
        } else if (kind == "copy") {
            for (unsigned i = 0; i < count; ++i)
                context->CopyResource(destination.Get(), source.Get());
        } else if (kind == "allocate") {
            ComPtr<ID3D11RenderTargetView> target;
            if (FAILED(device->CreateTexture2D(&desc, nullptr, &allocation)) ||
                FAILED(device->CreateRenderTargetView(allocation.Get(), nullptr, &target)))
                return false;
            const float color[]{.25f, .5f, .75f, 1};
            context->ClearRenderTargetView(target.Get(), color);
        } else if (kind != "marker") {
            return false;
        }
        // "marker" submits just the timestamp queries as a negative control.
        context->End(finish.Get());
        context->End(disjoint.Get());
        context->Flush();
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT timing{};
        UINT64 a{}, b{};
        if (!result(disjoint.Get(), timing) || timing.Disjoint || !timing.Frequency || !result(start.Get(), a) ||
            !result(finish.Get(), b) || b < a)
            return false;
        QueryPerformanceCounter(&after);
        std::printf("%lld %lld %llu %llu %llu\n", before.QuadPart, after.QuadPart, a, b, timing.Frequency);
        return true;
    }
};
} // namespace

int runGpuWorker() {
    Worker worker;
    ComPtr<IDXGIDevice> graphics;
    ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC desc{};
    if (!worker.init() || FAILED(worker.device.As(&graphics)) || FAILED(graphics->GetAdapter(&adapter)) ||
        FAILED(adapter->GetDesc(&desc)))
        return 2;
    std::printf("%lu %lu %lu\n", GetCurrentProcessId(), static_cast<DWORD>(desc.AdapterLuid.HighPart),
                desc.AdapterLuid.LowPart);
    std::fflush(stdout);
    char line[64];
    while (std::fgets(line, sizeof(line), stdin)) {
        auto kind = std::string_view(line).substr(0, std::string_view(line).find_first_of(" \r\n"));
        // Keep both workers inside one PM interval even when their submissions overlap.
        const bool shorter = kind == "compute60" || kind == "copy120";
        if (shorter)
            kind = kind == "compute60" ? "compute" : "copy";
        const unsigned count = shorter              ? (kind == "compute" ? 60 : 120)
                               : kind == "copy"     ? 350
                               : kind == "saturate" ? 1200
                                                    : 180;
        if (!worker.burst(kind, count))
            return 3;
        std::fflush(stdout);
    }
    return 0;
}
