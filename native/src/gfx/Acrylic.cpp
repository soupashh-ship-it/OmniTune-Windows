#include "gfx/Acrylic.h"

#include "gfx/Device.h"

#include <d2d1_1helper.h>
#include <d2d1effects.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace ot::gfx {
namespace {

struct Recipe {
    float luma;
    float chroma;
    float tint;
};

Recipe recipeFor(bool light) {
    return light ? Recipe{0.20f, 0.85f, 0.55f} : Recipe{0.15f, 0.60f, 0.52f};
}

float noiseOpacityFor(bool light) { return light ? 0.50f : 0.80f; }

std::atomic<int> g_captureCount{0};
std::atomic<size_t> g_liveBytes{0};

struct NoiseResources {
    std::mutex mutex;
    uint64_t generation = 0;
    ComPtr<ID2D1Bitmap1> bmp;
    uint64_t hookId = 0;

    NoiseResources() {
        hookId = Device::get().addReleaseHook([this] { reset(); });
    }
    ~NoiseResources() {
        if (hookId != 0) Device::get().removeReleaseHook(hookId);
    }

    ID2D1Bitmap1* bitmap(ID2D1DeviceContext* dc) {
        if (!dc) return nullptr;
        const uint64_t gen = Device::get().generation();
        std::lock_guard lock(mutex);
        if (bmp && generation == gen) return bmp.Get();
        bmp.Reset();
        generation = gen;

        constexpr UINT kTile = 128;
        std::vector<uint8_t> pixels(kTile * kTile * 4);
        uint32_t seed = 0x6D2B79F5u;
        for (UINT i = 0; i < kTile * kTile; ++i) {
            seed ^= seed << 13;
            seed ^= seed >> 17;
            seed ^= seed << 5;
            const float n = static_cast<float>(seed & 0xFFu) / 255.0f;
            const uint8_t v = static_cast<uint8_t>(std::lround(n * 255.0f * Acrylic::kNoiseMax));
            const size_t o = static_cast<size_t>(i) * 4;
            pixels[o + 0] = v;
            pixels[o + 1] = v;
            pixels[o + 2] = v;
            pixels[o + 3] = v;
        }
        const D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f, 96.0f);
        if (FAILED(dc->CreateBitmap(D2D1::SizeU(kTile, kTile), pixels.data(), kTile * 4, &bp, &bmp))) {
            bmp.Reset();
            return nullptr;
        }
        return bmp.Get();
    }

    void reset() {
        std::lock_guard lock(mutex);
        bmp.Reset();
        generation = 0;
    }
};

NoiseResources& noiseResources() {
    static NoiseResources instance;
    return instance;
}

bool colorSame(const Color& a, const Color& b) {
    return std::fabs(a.r - b.r) < 0.005f && std::fabs(a.g - b.g) < 0.005f &&
           std::fabs(a.b - b.b) < 0.005f && std::fabs(a.a - b.a) < 0.005f;
}

void fillRoundedWithBrush(ID2D1DeviceContext* dc, const Rect& r, float radius, ID2D1Brush* brush) {
    const D2D1_RECT_F dr = D2D1::RectF(r.left, r.top, r.right, r.bottom);
    if (radius > 0.5f) {
        const float rad = (std::min)(radius, (std::min)(r.width(), r.height()) * 0.5f);
        dc->FillRoundedRectangle(D2D1::RoundedRect(dr, rad, rad), brush);
    } else {
        dc->FillRectangle(dr, brush);
    }
}

} // namespace

Acrylic::Acrylic() {
    _hookId = Device::get().addReleaseHook([this] { release(); });
}

Acrylic::~Acrylic() {
    Device::get().removeReleaseHook(_hookId);
    release();
}

int Acrylic::captureCount() { return g_captureCount.load(std::memory_order_relaxed); }
size_t Acrylic::liveBytes() { return g_liveBytes.load(std::memory_order_relaxed); }

void Acrylic::release() {
    if (_bytes > 0) {
        g_liveBytes.fetch_sub(_bytes, std::memory_order_relaxed);
        _bytes = 0;
    }
    _noiseBrush.Reset();
    _brush.Reset();
    _bitmap.Reset();
    _deviceGen = 0;
}

bool Acrylic::needsCapture(const Rect& area, const Color& surface, float scale, uint64_t themeGen,
                           uint64_t contentGen, double nowMs, float targetW, float targetH) const {
    if (!_bitmap || !_brush) return true;
    if (_deviceGen != Device::get().generation() || _themeGen != themeGen) return true;
    if (std::fabs(_scale - scale) > 0.01f || !colorSame(_surface, surface)) return true;
    const float margin = kMarginDip;
    const float needLeft = (std::max)(0.0f, area.left - margin);
    const float needTop = (std::max)(0.0f, area.top - margin);
    const float needRight = (std::min)(targetW, area.right + margin);
    const float needBottom = (std::min)(targetH, area.bottom + margin);
    if (needLeft < _area.left - 0.5f || needTop < _area.top - 0.5f ||
        needRight > _area.right + 0.5f || needBottom > _area.bottom + 0.5f) {
        return true;
    }
    if (contentGen != _contentGen) {
        if (nowMs - _capturedAtMs >= kMaxStaleMs) return true;
        if (contentGen != _seenGen) return false;
        if (nowMs - _capturedAtMs >= kSettleMs) return true;
    }
    return false;
}

void Acrylic::capture(Renderer& renderer, const Rect& area, const Color& surface, uint64_t themeGen,
                      uint64_t contentGen, double nowMs, bool allowed, bool lightTheme) {
    if (area.width() <= 0.0f || area.height() <= 0.0f) return;
    if (!allowed) {
        release();
        return;
    }
    ID2D1DeviceContext* dc = renderer.d2dContext();
    if (!dc) {
        release();
        return;
    }
    ComPtr<ID2D1Image> targetImage;
    dc->GetTarget(&targetImage);
    ComPtr<ID2D1Bitmap1> targetBitmap;
    if (!targetImage || FAILED(targetImage.As(&targetBitmap))) {
        release();
        return;
    }
    const D2D1_SIZE_U size = targetBitmap->GetPixelSize();
    const float s = renderer.dpiScale();
    if (!needsCapture(area, surface, s, themeGen, contentGen, nowMs,
                      static_cast<float>(size.width) / s, static_cast<float>(size.height) / s)) {
        _seenGen = contentGen;
        return;
    }
    const float l = (std::max)(0.0f, std::floor((area.left - kMarginDip) * s));
    const float t = (std::max)(0.0f, std::floor((area.top - kMarginDip) * s));
    const float r = (std::min)(static_cast<float>(size.width), std::ceil((area.right + kMarginDip) * s));
    const float b = (std::min)(static_cast<float>(size.height), std::ceil((area.bottom + kMarginDip) * s));
    if (r - l < 2.0f || b - t < 2.0f) {
        release();
        return;
    }
    const UINT sw = static_cast<UINT>(r - l);
    const UINT sh = static_cast<UINT>(b - t);
    float dpiX = 96.0f, dpiY = 96.0f;
    dc->GetDpi(&dpiX, &dpiY);

    ComPtr<ID2D1Bitmap1> snap;
    if (FAILED(dc->CreateBitmap(D2D1::SizeU(sw, sh), nullptr, 0,
                                D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE, targetBitmap->GetPixelFormat(), dpiX,
                                                        dpiY),
                                &snap))) {
        release();
        return;
    }
    const D2D1_POINT_2U dstPt{0, 0};
    const D2D1_RECT_U srcRc{static_cast<UINT>(l), static_cast<UINT>(t), static_cast<UINT>(r), static_cast<UINT>(b)};
    HRESULT hr = snap->CopyFromRenderTarget(&dstPt, dc, &srcRc);
    if (FAILED(hr)) hr = snap->CopyFromBitmap(&dstPt, targetBitmap.Get(), &srcRc);
    if (FAILED(hr)) {
        release();
        return;
    }

    const UINT ow = (std::max)(1u, (sw + 1) / 2);
    const UINT oh = (std::max)(1u, (sh + 1) / 2);
    const float kx = static_cast<float>(ow) / static_cast<float>(sw);
    const float ky = static_cast<float>(oh) / static_cast<float>(sh);

    ComPtr<ID2D1Bitmap1> out;
    if (FAILED(dc->CreateBitmap(
            D2D1::SizeU(ow, oh), nullptr, 0,
            D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET,
                                    D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
                                    dpiX * kx, dpiY * ky),
            &out))) {
        release();
        return;
    }

    ComPtr<ID2D1Effect> blur, colorMatrix;
    if (FAILED(dc->CreateEffect(CLSID_D2D1GaussianBlur, &blur)) ||
        FAILED(dc->CreateEffect(CLSID_D2D1ColorMatrix, &colorMatrix))) {
        release();
        return;
    }
    blur->SetInput(0, snap.Get());
    blur->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, kBlurDip / 3.0f);
    blur->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);
    blur->SetValue(D2D1_GAUSSIANBLUR_PROP_OPTIMIZATION, D2D1_GAUSSIANBLUR_OPTIMIZATION_BALANCED);

    const Recipe k = recipeFor(lightTheme);
    constexpr float lw[3] = {0.2126f, 0.7152f, 0.0722f};
    const float ls = lw[0] * surface.r + lw[1] * surface.g + lw[2] * surface.b;
    D2D1_MATRIX_5X4_F matrix{};
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            matrix.m[i][j] = (i == j ? k.chroma : 0.0f) + (k.luma - k.chroma) * lw[i];
        }
        matrix.m[4][i] = ls * (1.0f - k.luma);
    }
    matrix.m[3][3] = 1.0f;
    colorMatrix->SetInputEffect(0, blur.Get());
    colorMatrix->SetValue(D2D1_COLORMATRIX_PROP_COLOR_MATRIX, matrix);
    colorMatrix->SetValue(D2D1_COLORMATRIX_PROP_CLAMP_OUTPUT, TRUE);

    ID2D1DeviceContext* resDc = Device::get().resourceContext();
    if (!resDc) {
        release();
        return;
    }
    dc->Flush();
    resDc->SetTarget(out.Get());
    resDc->SetDpi(dpiX, dpiY);
    resDc->SetTransform(D2D1::Matrix3x2F::Scale(kx, ky));
    resDc->BeginDraw();
    resDc->Clear(D2D1::ColorF(0, 0, 0, 0));
    const D2D1_RECT_F srcDip{0.0f, 0.0f, sw / s, sh / s};
    resDc->DrawImage(colorMatrix.Get(), nullptr, &srcDip, D2D1_INTERPOLATION_MODE_LINEAR,
                     D2D1_COMPOSITE_MODE_SOURCE_OVER);
    const HRESULT drawHr = resDc->EndDraw();
    resDc->SetTarget(nullptr);
    blur->SetInput(0, nullptr);
    if (FAILED(drawHr)) {
        Device::get().lost(drawHr);
        release();
        return;
    }

    ComPtr<ID2D1BitmapBrush1> brush;
    if (FAILED(dc->CreateBitmapBrush(
            out.Get(),
            D2D1::BitmapBrushProperties1(D2D1_EXTEND_MODE_CLAMP, D2D1_EXTEND_MODE_CLAMP,
                                         D2D1_INTERPOLATION_MODE_LINEAR),
            &brush))) {
        release();
        return;
    }

    ComPtr<ID2D1BitmapBrush1> noiseBrush;
    if (ID2D1Bitmap1* noiseBmp = noiseResources().bitmap(resDc)) {
        const D2D1_BITMAP_BRUSH_PROPERTIES1 bbp = D2D1::BitmapBrushProperties1(
            D2D1_EXTEND_MODE_WRAP, D2D1_EXTEND_MODE_WRAP, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
        dc->CreateBitmapBrush(noiseBmp, &bbp, nullptr, &noiseBrush);
    }

    release();
    _bitmap = std::move(out);
    _brush = std::move(brush);
    _noiseBrush = std::move(noiseBrush);
    _area = {l / s, t / s, r / s, b / s};
    _surface = surface;
    _scale = s;
    _deviceGen = Device::get().generation();
    _themeGen = themeGen;
    _contentGen = _seenGen = contentGen;
    _capturedAtMs = nowMs;
    _bytes = static_cast<size_t>(ow) * oh * 4;
    g_liveBytes.fetch_add(_bytes, std::memory_order_relaxed);
    g_captureCount.fetch_add(1, std::memory_order_relaxed);
}

void Acrylic::paint(Renderer& renderer, const Rect& rect, float radius, const Color& bgBase,
                    const Color& surface, bool lightTheme) const {
    if (rect.width() <= 0.0f || rect.height() <= 0.0f) return;
    if (!_bitmap || !_brush || _deviceGen != Device::get().generation()) {
        renderer.fillRect(rect, surface, radius);
        return;
    }
    ID2D1DeviceContext* dc = renderer.d2dContext();
    if (!dc) {
        renderer.fillRect(rect, surface, radius);
        return;
    }
    renderer.fillRect(rect, bgBase, radius);
    _brush->SetTransform(D2D1::Matrix3x2F::Translation(_area.left, _area.top));
    fillRoundedWithBrush(dc, rect, radius, _brush.Get());
    renderer.fillRect(rect, surface.withAlpha(recipeFor(lightTheme).tint), radius);
    if (_noiseBrush) {
        const float s = (std::max)(0.5f, renderer.dpiScale());
        _noiseBrush->SetTransform(D2D1::Matrix3x2F::Scale(1.0f / s, 1.0f / s));
        _noiseBrush->SetOpacity(noiseOpacityFor(lightTheme));
        fillRoundedWithBrush(dc, rect, radius, _noiseBrush.Get());
    }
}

} // namespace ot::gfx
