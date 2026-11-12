#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <ole2.h>
#include <stdio.h>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")

/* isolate: does text paint onto a WIC-bitmap render target? */

static ID2D1RenderTarget *g_rt;

class Probe : public IDWriteTextRenderer {
public:
    ULONG STDMETHODCALLTYPE AddRef(void)  { return 1; }
    ULONG STDMETHODCALLTYPE Release(void) { return 1; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **pp)
    {
        if (riid == __uuidof(IUnknown)
            || riid == __uuidof(IDWritePixelSnapping)
            || riid == __uuidof(IDWriteTextRenderer)) {
            *pp = this;
            return S_OK;
        }
        *pp = NULL;
        return E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE IsPixelSnappingDisabled(void *, BOOL *out)
    { *out = FALSE; return S_OK; }
    HRESULT STDMETHODCALLTYPE GetCurrentTransform(void *, DWRITE_MATRIX *m)
    {
        D2D1_MATRIX_3X2_F t;
        g_rt->GetTransform(&t);
        m->m11 = t.m11; m->m12 = t.m12;
        m->m21 = t.m21; m->m22 = t.m22;
        m->dx  = t.dx;  m->dy  = t.dy;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPixelsPerDip(void *, FLOAT *out)
    {
        FLOAT dx, dy;
        g_rt->GetDpi(&dx, &dy);
        *out = dx / 96.0f;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DrawGlyphRun(void *, FLOAT x, FLOAT y,
                                           DWRITE_MEASURING_MODE mode,
                                           const DWRITE_GLYPH_RUN *run,
                                           const DWRITE_GLYPH_RUN_DESCRIPTION *,
                                           IUnknown *)
    {
        printf("probe run: glyphs=%u font=%p mode=%d\n",
               run->glyphCount, (void *)run->fontFace, (int)mode);
        static ID2D1SolidColorBrush *brush;
        if (!brush) {
            g_rt->CreateSolidColorBrush(
                D2D1::ColorF(D2D1::ColorF::Black), &brush);
            printf("probe brush hr=0x%08lX\n",
                   (unsigned long)S_OK);
        }
        g_rt->DrawGlyphRun(D2D1::Point2F(x, y), run, brush, mode);
        drawn += run->glyphCount;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DrawUnderline(void *, FLOAT, FLOAT,
                                            const DWRITE_UNDERLINE *,
                                            IUnknown *) { return S_OK; }
    HRESULT STDMETHODCALLTYPE DrawStrikethrough(void *, FLOAT, FLOAT,
                                                const DWRITE_STRIKETHROUGH *,
                                                IUnknown *) { return S_OK; }
    HRESULT STDMETHODCALLTYPE DrawInlineObject(void *, FLOAT, FLOAT,
                                               IDWriteInlineObject *, BOOL,
                                               BOOL, IUnknown *)
    { return E_NOTIMPL; }
    int drawn = 0;
};

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    CoInitializeEx(NULL,
                   COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    IWICImagingFactory *wic = NULL;
    CoCreateInstance(CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER,
                     IID_PPV_ARGS(&wic));

    ID2D1Factory *d2d = NULL;
    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2d);

    IDWriteFactory *dw = NULL;
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,
                        __uuidof(IDWriteFactory),
                        reinterpret_cast<IUnknown **>(&dw));

    IWICBitmap *bmp = NULL;
    HRESULT hr = wic->CreateBitmap(200, 40, GUID_WICPixelFormat32bppPBGRA,
                                   WICBitmapCacheOnDemand, &bmp);
    printf("bitmap hr=0x%08lX\n", (unsigned long)hr);

    hr = d2d->CreateWicBitmapRenderTarget(
        bmp,
        D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                              D2D1_ALPHA_MODE_PREMULTIPLIED)),
        &g_rt);
    printf("rt hr=0x%08lX\n", (unsigned long)hr);
    if (FAILED(hr) || !g_rt) return 1;

    g_rt->BeginDraw();
    g_rt->Clear(&D2D1::ColorF(D2D1::ColorF::White));
    g_rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    printf("aa set\n");

    IDWriteTextFormat *fmt = NULL;
    dw->CreateTextFormat(L"Consolas", NULL, DWRITE_FONT_WEIGHT_NORMAL,
                         DWRITE_FONT_STYLE_NORMAL,
                         DWRITE_FONT_STRETCH_NORMAL, 12.0f, L"en-US", &fmt);
    printf("fmt=%p\n", (void *)fmt);

    IDWriteTextLayout *layout = NULL;
    dw->CreateTextLayout(L"Test 123", 8, fmt, 200.0f, 40.0f, &layout);
    printf("layout=%p\n", (void *)layout);

    Probe probe;
    printf("draw enter\n");
    hr = layout->Draw(NULL, &probe, 0.0f, 5.0f);
    printf("layout->Draw(probe) hr=0x%08lX glyphs=%d\n",
           (unsigned long)hr, probe.drawn);

    hr = g_rt->EndDraw();
    printf("EndDraw hr=0x%08lX\n", (unsigned long)hr);

    /* count non-white pixels */
    IWICBitmapLock *lock = NULL;
    hr = bmp->Lock(NULL, WICBitmapLockRead, &lock);
    if (SUCCEEDED(hr)) {
        UINT w = 0, h = 0;
        UINT stride = 0;
        lock->GetSize(&w, &h);
        lock->GetStride(&stride);
        BYTE *data = NULL;
        UINT size = 0;
        lock->GetDataPointer(&size, &data);
        int dark = 0;
        for (UINT y = 0; y < h; y++) {
            BYTE *line = data + (size_t)y * stride;
            for (UINT x = 0; x < w; x++)
                if (line[x * 4] < 200 || line[x * 4 + 1] < 200
                    || line[x * 4 + 2] < 200)
                    dark++;
        }
        printf("dark pixels=%d of %u\n", dark, (unsigned)(w * h));
        lock->Release();
    }

    /* save to png for eyeballing */
    IWICBitmapEncoder *enc = NULL;
    IWICStream *st = NULL;
    if (SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, NULL, &enc))) {
        if (SUCCEEDED(wic->CreateStream(&st))) {
            if (SUCCEEDED(st->InitializeFromFilename(
                    L"E:\\cpp\\work\\bred4\\temp\\wic_probe.png",
                    GENERIC_WRITE)))
                if (SUCCEEDED(enc->Initialize(st, WICBitmapEncoderNoCache))) {
                    IWICBitmapFrameEncode *fr = NULL;
                    IPropertyBag2 *pb = NULL;
                    if (SUCCEEDED(enc->CreateNewFrame(&fr, &pb))) {
                        fr->Initialize(pb);
                        fr->WriteSource(bmp, NULL);
                        fr->Commit();
                    }
                }
            st->Release();
        }
        enc->Release();
    }
    printf("probe done\n");
    return 0;
}