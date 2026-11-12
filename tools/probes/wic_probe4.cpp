#include <windows.h>
#include <objbase.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <stdio.h>
#include <stdlib.h>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")

/* natural DWrite shaping of the exact foo4 slice with FFFD-instead-of-ZWJ */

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
                                           const DWRITE_GLYPH_RUN_DESCRIPTION *desc,
                                           IUnknown *)
    {
        printf("run base=%u strlen=%u glyphs=%u\n",
               desc ? desc->textPosition : 0u,
               desc ? desc->stringLength : 0u,
               run->glyphCount);
        if (desc && desc->clusterMap) {
            printf("  cmap:");
            for (UINT32 c = 0; c < desc->stringLength; c++)
                printf(" %u", desc->clusterMap[c]);
            printf("\n");
        }
        for (UINT32 g = 0; g < run->glyphCount; g++) {
            printf("  g[%u] idx=%u adv=%.3f off=(%.3f, %.3f)\n",
                   g, run->glyphIndices[g],
                   run->glyphAdvances ? run->glyphAdvances[g] : 0.0f,
                   run->glyphOffsets
                       ? run->glyphOffsets[g].advanceOffset : 0.0f,
                   run->glyphOffsets
                       ? run->glyphOffsets[g].ascenderOffset : 0.0f);
        }
        static ID2D1SolidColorBrush *brush;
        if (!brush)
            g_rt->CreateSolidColorBrush(
                D2D1::ColorF(D2D1::ColorF::Black), &brush);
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
    HRESULT hr = wic->CreateBitmap(560, 150, GUID_WICPixelFormat32bppPBGRA,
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

    IDWriteTextFormat *fmt = NULL;
    dw->CreateTextFormat(L"Consolas", NULL, DWRITE_FONT_WEIGHT_NORMAL,
                         DWRITE_FONT_STYLE_NORMAL,
                         DWRITE_FONT_STRETCH_NORMAL, 48.0f, L"en-US", &fmt);
    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

    /* D: what our slice sends for the emoji part of foo4 row 1
     * (ZWJ of the {ZWJ modifier} cluster and of the lone ZWJ both
     * substituted by U+FFFD on the show-invisibles path) */
    const WCHAR d[] = { 0x0020, 0xD83E, 0xDDD1, 0xFFFD, 0xD83E, 0xDDFE,
                        0xFFFD, 0xD83D, 0xDCBB };
    /* E: canonical technologist on the same substitution rules
     * (modifier attaches to the base, only the mid ZWJ -> FFFD) */
    const WCHAR e[] = { 0x0020, 0xD83E, 0xDDD1, 0xD83E, 0xDDFE,
                        0xFFFD, 0xD83D, 0xDCBB };

    IDWriteTextLayout *layouts[2] = {0};
    dw->CreateTextLayout(d, 9, fmt, 560.0f, 70.0f, &layouts[0]);
    dw->CreateTextLayout(e, 8, fmt, 560.0f, 70.0f, &layouts[1]);

    Probe probe;
    const WCHAR *names[2] = { L"D slice (ZWJ->FFFD noncanonical)",
                              L"E slice (ZWJ->FFFD canonical)" };
    for (int i = 0; i < 2; i++) {
        printf("=== %ls\n", names[i]);
        hr = layouts[i]->Draw(NULL, &probe, 0.0f, (FLOAT)(40 + i * 64));
        printf("  Draw hr=0x%08lX glyphs=%d\n",
               (unsigned long)hr, probe.drawn);
    }

    hr = g_rt->EndDraw();
    printf("EndDraw hr=0x%08lX\n", (unsigned long)hr);

    IWICBitmapEncoder *enc = NULL;
    IWICStream *st = NULL;
    if (SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, NULL, &enc))) {
        if (SUCCEEDED(wic->CreateStream(&st))) {
            if (SUCCEEDED(st->InitializeFromFilename(
                    L"E:\\cpp\\work\\bred4\\temp\\dwrite_natural2.png",
                    GENERIC_WRITE)))
                if (SUCCEEDED(enc->Initialize(st, WICBitmapEncoderNoCache))) {
                    IWICBitmapFrameEncode *fr = NULL;
                    IPropertyBag2 *pb = NULL;
                    if (SUCCEEDED(enc->CreateNewFrame(&fr, &pb))) {
                        fr->Initialize(pb);
                        fr->WriteSource(bmp, NULL);
                        fr->Commit();
                    }
                    enc->Commit();
                }
            st->Release();
        }
        enc->Release();
    }
    printf("probe done\n");
    return 0;
}