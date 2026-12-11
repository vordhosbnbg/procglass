// Native build tool: rasterize the vector master without a Unix graphics stack.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <d2d1_3.h>
#include <d2d1svg.h>
#include <d3d11.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <windows.h>
#include <wrl/client.h>

#include <cstdio>
#include <cstdlib>
#include <cwchar>

namespace {
using Microsoft::WRL::ComPtr;

class Apartment {
  public:
    Apartment() : status_(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
    ~Apartment() {
        if (SUCCEEDED(status_))
            CoUninitialize();
    }
    [[nodiscard]] HRESULT status() const {
        return status_;
    }
    Apartment(const Apartment&) = delete;
    Apartment& operator=(const Apartment&) = delete;

  private:
    HRESULT status_;
};

struct MappedBitmap {
    ID2D1Bitmap1& bitmap;
    D2D1_MAPPED_RECT pixels{};
    ~MappedBitmap() {
        if (pixels.bits)
            bitmap.Unmap();
    }
};

HRESULT writePng(const wchar_t* output, unsigned size, const D2D1_MAPPED_RECT& pixels) {
    ComPtr<IWICImagingFactory> factory;
    auto status = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
    if (FAILED(status))
        return status;
    ComPtr<IWICBitmap> bitmap;
    if (FAILED(status = factory->CreateBitmapFromMemory(size, size, GUID_WICPixelFormat32bppPBGRA, pixels.pitch,
                                                        pixels.pitch * size, pixels.bits, &bitmap)))
        return status;
    ComPtr<IWICFormatConverter> convert;
    if (FAILED(status = factory->CreateFormatConverter(&convert)))
        return status;
    if (FAILED(status = convert->Initialize(bitmap.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone,
                                            nullptr, 0, WICBitmapPaletteTypeCustom)))
        return status;
    ComPtr<IWICStream> stream;
    if (FAILED(status = factory->CreateStream(&stream)))
        return status;
    if (FAILED(status = stream->InitializeFromFilename(output, GENERIC_WRITE)))
        return status;
    ComPtr<IWICBitmapEncoder> encoder;
    if (FAILED(status = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)))
        return status;
    if (FAILED(status = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)))
        return status;
    ComPtr<IWICBitmapFrameEncode> frame;
    if (FAILED(status = encoder->CreateNewFrame(&frame, nullptr)))
        return status;
    if (FAILED(status = frame->Initialize(nullptr)))
        return status;
    if (FAILED(status = frame->WriteSource(convert.Get(), nullptr)))
        return status;
    if (FAILED(status = frame->Commit()))
        return status;
    return encoder->Commit();
}

HRESULT renderIcon(const wchar_t* source, const wchar_t* output, unsigned size) {
    // Software rendering keeps asset generation usable on headless build runners.
    ComPtr<ID3D11Device> d3d;
    auto status = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr,
                                    0, D3D11_SDK_VERSION, &d3d, nullptr, nullptr);
    if (FAILED(status))
        return status;
    ComPtr<IDXGIDevice> dxgi;
    if (FAILED(status = d3d.As(&dxgi)))
        return status;
    ComPtr<ID2D1Factory1> factory;
    if (FAILED(status = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.GetAddressOf())))
        return status;
    ComPtr<ID2D1Device> device;
    if (FAILED(status = factory->CreateDevice(dxgi.Get(), &device)))
        return status;
    ComPtr<ID2D1DeviceContext> base;
    if (FAILED(status = device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &base)))
        return status;
    ComPtr<ID2D1DeviceContext5> context;
    if (FAILED(status = base.As(&context)))
        return status;
    auto properties =
        D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET,
                                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
    ComPtr<ID2D1Bitmap1> target;
    if (FAILED(status = context->CreateBitmap(D2D1::SizeU(size, size), nullptr, 0, &properties, &target)))
        return status;
    ComPtr<IStream> xml;
    if (FAILED(status = SHCreateStreamOnFileEx(source, STGM_READ | STGM_SHARE_DENY_WRITE, 0, FALSE, nullptr, &xml)))
        return status;
    ComPtr<ID2D1SvgDocument> svg;
    if (FAILED(status = context->CreateSvgDocument(
                   xml.Get(), D2D1::SizeF(static_cast<float>(size), static_cast<float>(size)), &svg)))
        return status;
    context->SetTarget(target.Get());
    context->BeginDraw();
    context->Clear(D2D1::ColorF(0.f, 0.f, 0.f, 0.f));
    context->DrawSvgDocument(svg.Get());
    if (FAILED(status = context->EndDraw()))
        return status;
    properties.bitmapOptions = D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;
    ComPtr<ID2D1Bitmap1> readable;
    if (FAILED(status = context->CreateBitmap(D2D1::SizeU(size, size), nullptr, 0, &properties, &readable)))
        return status;
    if (FAILED(status = readable->CopyFromBitmap(nullptr, target.Get(), nullptr)))
        return status;
    MappedBitmap mapping{*readable.Get()};
    if (FAILED(status = readable->Map(D2D1_MAP_OPTIONS_READ, &mapping.pixels)))
        return status;
    return writePng(output, size, mapping.pixels);
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc != 4) {
        std::fputs("Usage: procglass_icon_renderer SOURCE OUTPUT SIZE\n", stderr);
        return 2;
    }
    wchar_t* end{};
    const auto size = std::wcstoul(argv[3], &end, 10);
    if (end == argv[3] || *end || size == 0 || size > 2048)
        return 2;
    const Apartment apartment;
    const auto status =
        FAILED(apartment.status()) ? apartment.status() : renderIcon(argv[1], argv[2], static_cast<unsigned>(size));
    if (FAILED(status))
        std::fprintf(stderr, "Icon rendering failed (HRESULT %08lx)\n", static_cast<unsigned long>(status));
    return FAILED(status) ? 1 : 0;
}
