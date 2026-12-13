// Capture the guest desktop or one window for the print acceptance probe.
//
// A window handle uses PrintWindow(PW_RENDERFULLCONTENT): it sometimes
// returns UWP-composed content that GDI screen capture misses. Without a
// handle, DXGI Desktop Duplication returns the composed desktop.
// CopyFromScreen (GDI) misses DWM-composed layers such as the WinRT print
// flyout in both cases.

#define NOMINMAX
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <cstdio>

using Microsoft::WRL::ComPtr;

static HRESULT save_bits_png(IWICImagingFactory *wic, const BYTE *bits,
                             UINT width, UINT height, UINT pitch,
                             const wchar_t *path)
{
    ComPtr<IWICBitmap> bitmap;
    HRESULT hr = wic->CreateBitmapFromMemory(
        width, height, GUID_WICPixelFormat32bppBGRA, pitch, pitch * height,
        const_cast<BYTE *>(bits), &bitmap);
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    if (SUCCEEDED(hr))
        hr = wic->CreateStream(&stream);
    if (SUCCEEDED(hr))
        hr = stream->InitializeFromFilename(path, GENERIC_WRITE);
    if (SUCCEEDED(hr))
        hr = wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
    if (SUCCEEDED(hr))
        hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
    if (SUCCEEDED(hr))
        hr = encoder->CreateNewFrame(&frame, nullptr);
    if (SUCCEEDED(hr))
        hr = frame->Initialize(nullptr);
    if (SUCCEEDED(hr))
        hr = frame->SetSize(width, height);
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    if (SUCCEEDED(hr))
        hr = frame->SetPixelFormat(&format);
    if (SUCCEEDED(hr))
        hr = frame->WriteSource(bitmap.Get(), nullptr);
    if (SUCCEEDED(hr))
        hr = frame->Commit();
    if (SUCCEEDED(hr))
        hr = encoder->Commit();
    return hr;
}

static HRESULT capture_hwnd(IWICImagingFactory *wic, HWND hwnd,
                            const wchar_t *path)
{
    RECT r;
    if (!GetWindowRect(hwnd, &r))
        return E_FAIL;
    const int width = r.right - r.left;
    const int height = r.bottom - r.top;
    if (width <= 0 || height <= 0)
        return E_FAIL;
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void *bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(mem, &info, DIB_RGB_COLORS, &bits,
                                      nullptr, 0);
    if (!bitmap || !bits) {
        if (bitmap)
            DeleteObject(bitmap);
        DeleteDC(mem);
        ReleaseDC(nullptr, screen);
        fwprintf(stderr, L"CreateDIBSection failed\n");
        return E_FAIL;
    }
    HGDIOBJ old = SelectObject(mem, bitmap);
    const BOOL painted = PrintWindow(hwnd, mem, 2);
    bool any = false;
    const BYTE *pixels = (const BYTE *)bits;
    for (UINT y = 0; y < (UINT)height && !any; y++) {
        for (UINT x = 0; x < (UINT)width; x++) {
            const BYTE *p = pixels + (size_t)y * width * 4 + (size_t)x * 4;
            if (p[0] || p[1] || p[2] || p[3]) {
                any = true;
                break;
            }
        }
    }
    HRESULT hr = E_FAIL;
    if (painted && any)
        hr = save_bits_png(wic, pixels, width, height, width * 4, path);
    if (old)
        SelectObject(mem, old);
    if (bitmap)
        DeleteObject(bitmap);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    if (SUCCEEDED(hr))
        wprintf(L"captured hwnd %ux%u\n", width, height);
    return hr;
}

static HRESULT save_texture(IWICImagingFactory *wic, ID3D11Device *dev,
                            ID3D11DeviceContext *ctx, ID3D11Texture2D *tex,
                            const wchar_t *path)
{
    D3D11_TEXTURE2D_DESC desc;
    tex->GetDesc(&desc);
    D3D11_TEXTURE2D_DESC staging = desc;
    staging.Usage = D3D11_USAGE_STAGING;
    staging.BindFlags = 0;
    staging.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    staging.MiscFlags = 0;
    ComPtr<ID3D11Texture2D> cpu;
    HRESULT hr = dev->CreateTexture2D(&staging, nullptr, &cpu);
    if (FAILED(hr))
        return hr;
    ctx->CopyResource(cpu.Get(), tex);
    D3D11_MAPPED_SUBRESOURCE map = {};
    hr = ctx->Map(cpu.Get(), 0, D3D11_MAP_READ, 0, &map);
    if (FAILED(hr))
        return hr;
    hr = save_bits_png(wic, (const BYTE *)map.pData, desc.Width, desc.Height,
                       map.RowPitch, path);
    ctx->Unmap(cpu.Get(), 0);
    if (SUCCEEDED(hr))
        wprintf(L"captured desktop %ux%u\n", desc.Width, desc.Height);
    return hr;
}

int wmain(int argc, wchar_t **argv)
{
    if (argc < 2) {
        fwprintf(stderr, L"usage: capture_dxgi.exe <out.png> [hwnd]\n");
        return 2;
    }
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(com)) {
        fwprintf(stderr, L"CoInitializeEx 0x%08lX\n", (unsigned long)com);
        return 1;
    }
    ComPtr<IWICImagingFactory> wic;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr,
                                  CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
    if (FAILED(hr)) {
        fwprintf(stderr, L"WIC 0x%08lX\n", (unsigned long)hr);
        return 1;
    }
    if (argc >= 3 && argv[2][0]) {
        const ULONGLONG value = _wcstoui64(argv[2], nullptr, 0);
        if (value && SUCCEEDED(capture_hwnd(wic.Get(), (HWND)(ULONG_PTR)value,
                                            argv[1])))
            return 0;
    }
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    D3D_FEATURE_LEVEL level;
    hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
                           nullptr, 0, D3D11_SDK_VERSION, &dev, &level, &ctx);
    if (FAILED(hr)) {
        fwprintf(stderr, L"D3D11CreateDevice 0x%08lX\n", (unsigned long)hr);
        return 1;
    }
    ComPtr<IDXGIDevice> dxgi_dev;
    hr = dev.As(&dxgi_dev);
    if (FAILED(hr)) {
        fwprintf(stderr, L"IDXGIDevice 0x%08lX\n", (unsigned long)hr);
        return 1;
    }
    ComPtr<IDXGIAdapter> adapter;
    hr = dxgi_dev->GetAdapter(&adapter);
    if (FAILED(hr)) {
        fwprintf(stderr, L"GetAdapter 0x%08lX\n", (unsigned long)hr);
        return 1;
    }
    ComPtr<IDXGIOutput> output;
    for (UINT i = 0; adapter->EnumOutputs(i, &output) != DXGI_ERROR_NOT_FOUND;
         i++) {
        DXGI_OUTPUT_DESC od;
        if (SUCCEEDED(output->GetDesc(&od)) && od.AttachedToDesktop)
            break;
        output.Reset();
    }
    if (!output) {
        fwprintf(stderr, L"no attached output\n");
        return 1;
    }
    ComPtr<IDXGIOutput1> output1;
    hr = output.As(&output1);
    if (FAILED(hr)) {
        fwprintf(stderr, L"IDXGIOutput1 0x%08lX\n", (unsigned long)hr);
        return 1;
    }
    ComPtr<IDXGIOutputDuplication> dupl;
    hr = output1->DuplicateOutput(dev.Get(), &dupl);
    if (FAILED(hr)) {
        fwprintf(stderr, L"DuplicateOutput 0x%08lX\n", (unsigned long)hr);
        return 1;
    }
    ComPtr<IDXGIResource> resource;
    DXGI_OUTDUPL_FRAME_INFO info = {};
    hr = E_PENDING;
    for (int attempt = 0; attempt < 20; attempt++) {
        hr = dupl->AcquireNextFrame(500, &info, &resource);
        if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
            hr = E_PENDING;
            continue;
        }
        if (FAILED(hr))
            break;
        if (info.LastPresentTime.QuadPart || info.AccumulatedFrames)
            break;
        dupl->ReleaseFrame();
        resource.Reset();
        hr = E_PENDING;
    }
    if (FAILED(hr) || hr == E_PENDING) {
        fwprintf(stderr, L"AcquireNextFrame 0x%08lX\n", (unsigned long)hr);
        return 1;
    }
    ComPtr<ID3D11Texture2D> tex;
    hr = resource.As(&tex);
    if (SUCCEEDED(hr))
        hr = save_texture(wic.Get(), dev.Get(), ctx.Get(), tex.Get(), argv[1]);
    dupl->ReleaseFrame();
    if (FAILED(hr)) {
        fwprintf(stderr, L"save 0x%08lX\n", (unsigned long)hr);
        return 1;
    }
    return 0;
}
