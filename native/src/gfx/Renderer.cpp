#include "gfx/Renderer.h"

#include "core/Resources.h"
#include "gfx/CoverImageCache.h"

#include <d2d1_1helper.h>
#include <d2d1effects.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

using Microsoft::WRL::ComPtr;

namespace ot::gfx {
namespace {

constexpr int kMaxCachedSvgMaskPx = 96;
constexpr uint64_t kStaleGpuCoverFrames = 120;
constexpr size_t kMaxGpuCoverBytes = 24u * 1024 * 1024;
constexpr double kSkeletonSweepMs = 1400.0;
constexpr double kSkeletonRestMs = 500.0;

D2D1_COLOR_F toD2D(const Color& color) { return D2D1::ColorF(color.r, color.g, color.b, color.a); }

uint64_t packColorKey(const Color& c) {
    const auto q = [](float v) -> uint64_t {
        return static_cast<uint64_t>(std::clamp(static_cast<int>(std::lround(v * 255.0f)), 0, 255));
    };
    return q(c.r) | (q(c.g) << 8) | (q(c.b) << 16) | (q(c.a) << 24);
}

void fillGradientImpl(ID2D1DeviceContext* d2d,
                      std::unordered_map<uint64_t, ComPtr<ID2D1LinearGradientBrush>>& cache,
                      const Rect& rect, const Color& c0, const Color& c1, float radius, bool horizontal) {
    if (!d2d || rect.width() <= 0.0f || rect.height() <= 0.0f) return;
    const uint64_t key = packColorKey(c0) | (packColorKey(c1) << 32);
    ID2D1LinearGradientBrush* brush = nullptr;
    if (const auto found = cache.find(key); found != cache.end()) {
        brush = found->second.Get();
    } else {
        if (cache.size() >= 96) cache.clear();
        const D2D1_GRADIENT_STOP stops[2] = {
            {0.0f, D2D1::ColorF(c0.r, c0.g, c0.b, c0.a)},
            {1.0f, D2D1::ColorF(c1.r, c1.g, c1.b, c1.a)},
        };
        ComPtr<ID2D1GradientStopCollection> stopCollection;
        if (SUCCEEDED(d2d->CreateGradientStopCollection(stops, 2, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP,
                                                        &stopCollection))) {
            ComPtr<ID2D1LinearGradientBrush> created;
            const D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES props = D2D1::LinearGradientBrushProperties(
                D2D1::Point2F(0.0f, 0.0f), D2D1::Point2F(1.0f, 1.0f));
            if (SUCCEEDED(d2d->CreateLinearGradientBrush(props, stopCollection.Get(), &created))) {
                brush = cache.emplace(key, std::move(created)).first->second.Get();
            }
        }
    }
    if (!brush) return;
    if (horizontal) {
        brush->SetStartPoint(D2D1::Point2F(rect.left, rect.top));
        brush->SetEndPoint(D2D1::Point2F(rect.right, rect.top));
    } else {
        brush->SetStartPoint(D2D1::Point2F(rect.left, rect.top));
        brush->SetEndPoint(D2D1::Point2F(rect.left, rect.bottom));
    }
    const D2D1_RECT_F target = D2D1::RectF(rect.left, rect.top, rect.right, rect.bottom);
    if (radius > 0.5f) {
        const float r = (std::min)(radius, (std::min)(rect.width(), rect.height()) * 0.5f);
        d2d->FillRoundedRectangle(D2D1::RoundedRect(target, r, r), brush);
    } else {
        d2d->FillRectangle(target, brush);
    }
}

constexpr int kMaxSvgDepth = 64;

void recolorSvgElement(ID2D1SvgElement* root, const D2D1_COLOR_F& targetColor) {
    if (!root) return;
    std::vector<std::pair<ComPtr<ID2D1SvgElement>, int>> stack;
    stack.emplace_back(root, 0);
    while (!stack.empty()) {
        auto [elem, depth] = std::move(stack.back());
        stack.pop_back();
        if (!elem) continue;
        for (const wchar_t* attr : {L"fill", L"stroke"}) {
            if (!elem->IsAttributeSpecified(attr)) continue;
            ComPtr<ID2D1SvgPaint> paint;
            if (SUCCEEDED(elem->GetAttributeValue(attr, IID_PPV_ARGS(&paint))) && paint &&
                paint->GetPaintType() == D2D1_SVG_PAINT_TYPE_COLOR) {
                paint->SetColor(&targetColor);
            }
        }
        if (depth >= kMaxSvgDepth) continue;
        ComPtr<ID2D1SvgElement> child;
        elem->GetFirstChild(&child);
        while (child) {
            ComPtr<ID2D1SvgElement> next;
            elem->GetNextChild(child.Get(), &next);
            stack.emplace_back(std::move(child), depth + 1);
            child = std::move(next);
        }
    }
}

void keepSvgStrokeFloor(ID2D1SvgElement* root, float minWidth) {
    if (!root || minWidth <= 0.0f) return;
    std::vector<std::pair<ComPtr<ID2D1SvgElement>, int>> stack;
    stack.emplace_back(root, 0);
    while (!stack.empty()) {
        auto [elem, depth] = std::move(stack.back());
        stack.pop_back();
        if (!elem) continue;
        if (elem->IsAttributeSpecified(L"stroke-width")) {
            FLOAT w = 0.0f;
            if (SUCCEEDED(elem->GetAttributeValue(L"stroke-width", &w)) && w > 0.0f && w < minWidth) {
                elem->SetAttributeValue(L"stroke-width", minWidth);
            }
        }
        if (depth >= kMaxSvgDepth) continue;
        ComPtr<ID2D1SvgElement> child;
        elem->GetFirstChild(&child);
        while (child) {
            ComPtr<ID2D1SvgElement> next;
            elem->GetNextChild(child.Get(), &next);
            stack.emplace_back(std::move(child), depth + 1);
            child = std::move(next);
        }
    }
}

} // namespace

Renderer::Renderer() {
    _deviceHook.attach([this] { clearDeviceCaches(); });
}

Renderer::~Renderer() {
    _deviceHook.detach();
    shutdown();
}

void Renderer::clearDeviceCaches() {
    _embeddedBitmaps.clear();
    _svgBitmaps.clear();
    _svgDocs.clear();
    _svgMaskBytes = 0;
    _fileBitmaps.clear();
    _fileBitmapBytes = 0;
    _tiledBrushes.clear();
    _gradientBrushes.clear();
    _skeletonBrush.Reset();
    _skeletonStops.Reset();
    _skeletonColorKey = 0;
    _skeletonHasBrush = false;
    _shadowWhiteBrush.Reset();
    _tileBrush.Reset();
    _roundCaps.Reset();
    _bitmapBrush.Reset();
    _highlightBrush.Reset();
    _brush.Reset();
    _shadowEffect.Reset();
    _blurEffect.Reset();
    _satEffect.Reset();
    _scaleEffect.Reset();
    _floodEffect.Reset();
    _d2d.Reset();
}

bool Renderer::initialize(HWND hwnd, int width, int height, float dpiScale) {
    _hwnd = hwnd;
    _width = (std::max)(1, width);
    _height = (std::max)(1, height);
    _dpiScale = dpiScale > 0.1f ? dpiScale : 1.0f;

    auto& dev = Device::get();
    if (!dev.ensure()) {
        _error = dev.lastError();
        return false;
    }
    _target.setHwnd(hwnd);
    _target.resize(static_cast<uint32_t>(_width), static_cast<uint32_t>(_height), 96.0f * _dpiScale);
    return true;
}

bool Renderer::initializeShared(HWND hwnd, int width, int height, float dpiScale, Renderer&) {
    return initialize(hwnd, width, height, dpiScale);
}

bool Renderer::resize(int width, int height) {
    _width = (std::max)(1, width);
    _height = (std::max)(1, height);
    return _target.resize(static_cast<uint32_t>(_width), static_cast<uint32_t>(_height), 96.0f * _dpiScale);
}

void Renderer::setDpiScale(float scale) {
    const float next = scale > 0.1f ? scale : 1.0f;
    if (std::fabs(next - _dpiScale) < 1e-4f) return;
    _dpiScale = next;
    clearSvgCache();
    _target.resize(static_cast<uint32_t>(_width), static_cast<uint32_t>(_height), 96.0f * _dpiScale);
}

void Renderer::setInterfaceFont(std::wstring_view family) {
    std::wstring accepted;
    bool useSystem = false;
    const auto& fonts = Device::get().fonts();
    if (!family.empty()) {
        if (fonts.available() && (family == fonts.interfaceFamily() || family == fonts.monospaceFamily())) {
            accepted.assign(family);
            useSystem = false;
        } else if (IDWriteFactory* dw = Device::get().dwriteFactory()) {
            ComPtr<IDWriteFontCollection> sysCollection;
            if (SUCCEEDED(dw->GetSystemFontCollection(&sysCollection, FALSE)) && sysCollection) {
                UINT32 index = 0;
                BOOL exists = FALSE;
                const std::wstring candidate(family);
                if (SUCCEEDED(sysCollection->FindFamilyName(candidate.c_str(), &index, &exists)) && exists) {
                    accepted = candidate;
                    useSystem = true;
                }
            }
        }
    }
    if (accepted == _interfaceFontOverride && useSystem == _interfaceFontFromSystem) return;
    _interfaceFontOverride = std::move(accepted);
    _interfaceFontFromSystem = useSystem;
    _formats.clear();
    _widthCache.clear();
}

void Renderer::clearSvgCache() {
    _svgBitmaps.clear();
    _svgDocs.clear();
    _svgMaskBytes = 0;
}

void Renderer::shutdown() {
    _inFrame = false;
    clearDeviceCaches();
    _target.release();
    _formats.clear();
    _widthCache.clear();
}

void Renderer::ensureBrush() {
    if (_d2d && !_brush) {
        _d2d->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White), &_brush);
    }
}

bool Renderer::beginFrame() {
    ID2D1DeviceContext* dc = _target.begin();
    if (!dc) {
        _d2d.Reset();
        return false;
    }
    if (_d2d.Get() != dc) {
        clearDeviceCaches();
        _d2d = dc;
    }
    ensureBrush();
    if (!_brush) return false;

    _transformStack.clear();
    _opacityLayerDepth = 0;
    _d2d->SetTransform(D2D1::Matrix3x2F::Identity());
    _inFrame = true;
    ++_frameSeq;

    if (_fileBitmapBytes > kMaxGpuCoverBytes || _fileBitmaps.size() > 192) {
        for (auto it = _fileBitmaps.begin(); it != _fileBitmaps.end();) {
            if (_frameSeq - it->second.lastFrame > kStaleGpuCoverFrames) {
                _fileBitmapBytes -= it->second.bytes;
                it = _fileBitmaps.erase(it);
            } else {
                ++it;
            }
        }
    }
    return true;
}

bool Renderer::endFrame(bool vsync, uint32_t syncInterval, const RECT* dirtyRect) {
    if (!_inFrame) return false;
    while (_opacityLayerDepth > 0 && _d2d) {
        _d2d->PopLayer();
        --_opacityLayerDepth;
    }
    _opacityLayerDepth = 0;
    _transformStack.clear();
    _inFrame = false;

    std::function<void(IDXGISwapChain1*)> beforePresent;
    if (_pendingCapture) {
        const fs::path captureFile = std::move(*_pendingCapture);
        _pendingCapture.reset();
        beforePresent = [this, captureFile](IDXGISwapChain1* sc) { _captureOk = writeCapture(sc, captureFile); };
    }

    const uint32_t interval = vsync ? (std::max)(1u, syncInterval) : 1u;
    const bool ok = _target.end(interval, dirtyRect, beforePresent);
    if (!ok) {
        clearDeviceCaches();
    }
    return ok;
}

void Renderer::clear(const Color& color) {
    if (!_d2d) return;
    _d2d->Clear(toD2D(color));
}

void Renderer::fillSurface(const Rect& rect, const Color& color, bool translucent, float radius) {
    if (!_d2d || rect.width() <= 0.0f || rect.height() <= 0.0f) return;
    if (!translucent) {
        fillRect(rect, color, radius);
        return;
    }
    // Translucent Mica surface: cut out destination alpha then add premultiplied surface pigment
    // so windows with composition swapchains reveal DWMSBT_MAINWINDOW smoothly.
    if (!_floodEffect) _d2d->CreateEffect(CLSID_D2D1Flood, &_floodEffect);
    if (_floodEffect && radius <= 0.5f) {
        const float a = std::clamp(color.a, 0.0f, 1.0f);
        _floodEffect->SetValue(D2D1_FLOOD_PROP_COLOR, D2D1::Vector4F(color.r * a, color.g * a, color.b * a, a));
        const D2D1_RECT_F dr = D2D1::RectF(rect.left, rect.top, rect.right, rect.bottom);
        pushClip(rect);
        _d2d->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_COPY);
        _d2d->DrawImage(_floodEffect.Get(), D2D1::Point2F(dr.left, dr.top), dr);
        _d2d->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
        popClip();
        return;
    }
    const D2D1_PRIMITIVE_BLEND prev = _d2d->GetPrimitiveBlend();
    _d2d->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_COPY);
    fillRect(rect, color, radius);
    _d2d->SetPrimitiveBlend(prev);
}

void Renderer::fillRect(const Rect& rect, const Color& color, float radius) {
    if (!_d2d || !_brush || rect.width() <= 0.0f || rect.height() <= 0.0f) return;
    _brush->SetColor(toD2D(color));
    const D2D1_RECT_F target = D2D1::RectF(rect.left, rect.top, rect.right, rect.bottom);
    if (radius > 0.5f) {
        const float r = (std::min)(radius, (std::min)(rect.width(), rect.height()) * 0.5f);
        _d2d->FillRoundedRectangle(D2D1::RoundedRect(target, r, r), _brush.Get());
    } else {
        _d2d->FillRectangle(target, _brush.Get());
    }
}

void Renderer::fillVerticalGradient(const Rect& rect, const Color& topColor, const Color& bottomColor,
                                    float radius) {
    fillGradientImpl(_d2d.Get(), _gradientBrushes, rect, topColor, bottomColor, radius, false);
}

void Renderer::fillHorizontalGradient(const Rect& rect, const Color& leftColor, const Color& rightColor,
                                      float radius) {
    fillGradientImpl(_d2d.Get(), _gradientBrushes, rect, leftColor, rightColor, radius, true);
}

void Renderer::fillLinearGradient(const Rect& rect, Point from, Point to, const std::pair<float, Color>* stops,
                                  size_t count) {
    if (!_d2d || !stops || count == 0 || rect.width() <= 0.0f || rect.height() <= 0.0f) return;
    constexpr size_t kMaxStops = 32;
    D2D1_GRADIENT_STOP s[kMaxStops];
    const UINT n = static_cast<UINT>((std::min)(count, kMaxStops));
    for (UINT i = 0; i < n; ++i) s[i] = {stops[i].first, toD2D(stops[i].second)};
    ComPtr<ID2D1GradientStopCollection> coll;
    if (FAILED(_d2d->CreateGradientStopCollection(s, n, &coll)) || !coll) return;
    ComPtr<ID2D1LinearGradientBrush> br;
    if (FAILED(_d2d->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(D2D1::Point2F(from.x, from.y),
                                                                                     D2D1::Point2F(to.x, to.y)),
                                               coll.Get(), &br)) ||
        !br)
        return;
    _d2d->FillRectangle(D2D1::RectF(rect.left, rect.top, rect.right, rect.bottom), br.Get());
}

void Renderer::fillElevationShadow(const Rect& rect, float radius, const Color& shadowColor, float spread,
                                   float offsetY) {
    if (!_d2d || !_brush || shadowColor.a <= 0.001f || spread <= 0.1f || rect.width() <= 0.0f || rect.height() <= 0.0f)
        return;

    if (spread > 8.0f) {
        ID2D1DeviceContext* resDc = Device::get().resourceContext();
        if (!_shadowEffect) _d2d->CreateEffect(CLSID_D2D1Shadow, &_shadowEffect);
        if (_shadowEffect && resDc && Device::get().d2dDevice()) {
            ComPtr<ID2D1CommandList> cmd;
            if (!_shadowWhiteBrush) {
                resDc->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), &_shadowWhiteBrush);
            }
            if (SUCCEEDED(_d2d->CreateCommandList(&cmd)) && cmd && _shadowWhiteBrush) {
                resDc->SetTarget(cmd.Get());
                resDc->SetDpi(96.0f, 96.0f);
                resDc->SetTransform(D2D1::Matrix3x2F::Identity());
                resDc->BeginDraw();
                const D2D1_RECT_F shape = D2D1::RectF(rect.left, rect.top + offsetY, rect.right, rect.bottom + offsetY);
                if (radius > 0.5f) {
                    const float r = (std::min)(radius, (std::min)(rect.width(), rect.height()) * 0.5f);
                    resDc->FillRoundedRectangle(D2D1::RoundedRect(shape, r, r), _shadowWhiteBrush.Get());
                } else {
                    resDc->FillRectangle(shape, _shadowWhiteBrush.Get());
                }
                const HRESULT drawHr = resDc->EndDraw();
                resDc->SetTarget(nullptr);
                if (SUCCEEDED(drawHr) && SUCCEEDED(cmd->Close())) {
                    _shadowEffect->SetInput(0, cmd.Get());
                    _shadowEffect->SetValue(D2D1_SHADOW_PROP_BLUR_STANDARD_DEVIATION, spread / 3.0f);
                    _shadowEffect->SetValue(D2D1_SHADOW_PROP_COLOR,
                                            D2D1::Vector4F(shadowColor.r, shadowColor.g, shadowColor.b, shadowColor.a));
                    _shadowEffect->SetValue(D2D1_SHADOW_PROP_OPTIMIZATION, D2D1_SHADOW_OPTIMIZATION_SPEED);
                    _d2d->DrawImage(_shadowEffect.Get(), D2D1_INTERPOLATION_MODE_LINEAR,
                                    D2D1_COMPOSITE_MODE_SOURCE_OVER);
                    _shadowEffect->SetInput(0, nullptr);
                    return;
                }
                if (FAILED(drawHr)) Device::get().lost(drawHr);
            }
        }
    }

    struct Layer {
        float pad;
        float y;
        float alphaScale;
    };
    const Layer layers[3] = {
        {spread, offsetY, 0.34f},
        {spread * 0.55f, offsetY * 0.6f, 0.44f},
        {spread * 0.22f, offsetY * 0.3f, 0.52f},
    };
    for (const Layer& layer : layers) {
        const Rect r{rect.left - layer.pad, rect.top + layer.y - layer.pad * 0.35f, rect.right + layer.pad,
                     rect.bottom + layer.y + layer.pad * 0.65f};
        fillRect(r, shadowColor.withAlpha(shadowColor.a * layer.alphaScale), radius + layer.pad * 0.5f);
    }
}

void Renderer::strokeRect(const Rect& rect, const Color& color, float thickness, float radius) {
    if (!_d2d || !_brush || thickness <= 0.0f) return;
    float dpiX = 96.0f, dpiY = 96.0f;
    _d2d->GetDpi(&dpiX, &dpiY);
    const float scaleX = (std::max)(0.5f, dpiX / 96.0f);
    const float scaleY = (std::max)(0.5f, dpiY / 96.0f);
    const auto snap = [](float value, float scale) { return std::round(value * scale) / scale; };
    const Rect pixelAligned{snap(rect.left, scaleX), snap(rect.top, scaleY),
                            snap(rect.right, scaleX), snap(rect.bottom, scaleY)};
    if (thickness * (std::min)(scaleX, scaleY) < 1.25f) thickness = 1.0f / (std::min)(scaleX, scaleY);
    _brush->SetColor(toD2D(color));
    // The aligned outer bounds and half-stroke inset put a 1px border on the device-pixel grid.
    const D2D1_RECT_F target = D2D1::RectF(pixelAligned.left + thickness * 0.5f,
                                           pixelAligned.top + thickness * 0.5f,
                                           pixelAligned.right - thickness * 0.5f,
                                           pixelAligned.bottom - thickness * 0.5f);
    if (radius > 0.5f) {
        const float r = (std::min)(radius, (std::min)(pixelAligned.width(), pixelAligned.height()) * 0.5f);
        _d2d->DrawRoundedRectangle(D2D1::RoundedRect(target, r, r), _brush.Get(), thickness);
    } else {
        _d2d->DrawRectangle(target, _brush.Get(), thickness);
    }
}

void Renderer::drawLine(float x1, float y1, float x2, float y2, const Color& color, float thickness) {
    if (!_d2d || !_brush || thickness <= 0.0f) return;
    _brush->SetColor(toD2D(color));
    _d2d->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), _brush.Get(), thickness);
}

void Renderer::drawArc(Point center, float radius, float startDeg, float sweepDeg, const Color& color, float thickness) {
    if (!_d2d || !_brush || thickness <= 0.0f || radius <= 0.0f || std::abs(sweepDeg) < 0.1f) return;
    if (!_roundCaps && Device::get().d2dFactory()) {
        D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_MITER, 10.0f);
        Device::get().d2dFactory()->CreateStrokeStyle(&props, nullptr, 0, &_roundCaps);
    }
    ID2D1Factory* factory = Device::get().d2dFactory();
    if (!factory) return;
    ComPtr<ID2D1PathGeometry> geo;
    if (FAILED(factory->CreatePathGeometry(&geo)) || !geo) return;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geo->Open(&sink)) || !sink) return;
    auto pt = [&](float deg) {
        const float rad = (deg - 90.0f) * 3.14159265358979323846f / 180.0f;
        return D2D1::Point2F(center.x + radius * std::cos(rad), center.y + radius * std::sin(rad));
    };
    sink->BeginFigure(pt(startDeg), D2D1_FIGURE_BEGIN_HOLLOW);
    sink->AddArc(D2D1::ArcSegment(pt(startDeg + sweepDeg), D2D1::SizeF(radius, radius), 0.0f,
                                  sweepDeg > 0.0f ? D2D1_SWEEP_DIRECTION_CLOCKWISE : D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE,
                                  std::abs(sweepDeg) > 180.0f ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    sink->Close();
    _brush->SetColor(toD2D(color));
    _d2d->DrawGeometry(geo.Get(), _brush.Get(), thickness, _roundCaps.Get());
}

void Renderer::drawPolyline(const std::pair<float, float>* points, std::size_t count, const Color& color,
                          float thickness) {
    if (!_d2d || !_brush || !points || count < 2 || thickness <= 0.0f) return;
    _brush->SetColor(toD2D(color));
    for (std::size_t i = 1; i < count; ++i) {
        _d2d->DrawLine(D2D1::Point2F(points[i - 1].first, points[i - 1].second),
                       D2D1::Point2F(points[i].first, points[i].second), _brush.Get(), thickness);
    }
}

void Renderer::drawSkeleton(const Rect& rect, float radius, double animMs, const Color& base, const Color& shine) {
    if (!_d2d || rect.width() <= 0.0f || rect.height() <= 0.0f) return;
    fillRect(rect, base, radius);
    if (animMs < 0.0) return;
    const double cycle = kSkeletonSweepMs + kSkeletonRestMs;
    const double t = std::fmod(std::max(0.0, animMs), cycle);
    if (t >= kSkeletonSweepMs) return;

    const float u = static_cast<float>(t / kSkeletonSweepMs);
    const float w = static_cast<float>(_width) / (std::max)(0.5f, _dpiScale);
    const float bandW = std::clamp(w * 0.30f, 240.0f, 520.0f);
    const float cx = -bandW * 0.5f + u * (w + bandW);
    const uint64_t colorKey = packColorKey(shine);
    if (!_skeletonBrush || !_skeletonHasBrush || _skeletonColorKey != colorKey) {
        _skeletonBrush.Reset();
        _skeletonStops.Reset();
        _skeletonHasBrush = false;
        const D2D1_GRADIENT_STOP stops[3] = {
            {0.0f, D2D1::ColorF(shine.r, shine.g, shine.b, 0.0f)},
            {0.5f, D2D1::ColorF(shine.r, shine.g, shine.b, std::clamp(shine.a, 0.0f, 1.0f))},
            {1.0f, D2D1::ColorF(shine.r, shine.g, shine.b, 0.0f)},
        };
        if (SUCCEEDED(_d2d->CreateGradientStopCollection(stops, 3, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP,
                                                         &_skeletonStops)) &&
            SUCCEEDED(_d2d->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(0.0f, 0.0f), D2D1::Point2F(1.0f, 0.0f)),
                _skeletonStops.Get(), &_skeletonBrush))) {
            _skeletonColorKey = colorKey;
            _skeletonHasBrush = true;
        }
    }
    if (_skeletonBrush) {
        _skeletonBrush->SetStartPoint(D2D1::Point2F(cx - bandW * 0.5f, rect.top));
        _skeletonBrush->SetEndPoint(D2D1::Point2F(cx + bandW * 0.5f, rect.top));
        const D2D1_RECT_F dr = D2D1::RectF(rect.left, rect.top, rect.right, rect.bottom);
        if (radius > 0.5f) {
            const float r = (std::min)(radius, (std::min)(rect.width(), rect.height()) * 0.5f);
            _d2d->FillRoundedRectangle(D2D1::RoundedRect(dr, r, r), _skeletonBrush.Get());
        } else {
            _d2d->FillRectangle(dr, _skeletonBrush.Get());
        }
    }
}

float Renderer::measureTextWidth(std::wstring_view text, float fontSize, bool bold, TextFont font, bool light) {
    IDWriteFactory* dw = Device::get().dwriteFactory();
    if (!dw || text.empty()) return 0.0f;
    const int sizeTenths = static_cast<int>(std::lround(fontSize * 10.0f));
    const int weight = light ? 300 : (bold ? 600 : 400);
    const int fontIdx = static_cast<int>(font);
    const WidthCacheLookup lookup{text, sizeTenths, weight, fontIdx};
    if (const auto found = _widthCache.find(lookup); found != _widthCache.end()) return found->second;

    IDWriteTextFormat* format = textFormat(fontSize, TextAlign::Left, weight, 0.0f, false, font, 0.0f);
    if (!format) return 0.0f;
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dw->CreateTextLayout(text.data(), static_cast<UINT32>(text.size()), format, 8192.0f, 512.0f, &layout)) ||
        !layout) {
        return 0.0f;
    }
    DWRITE_TEXT_METRICS metrics{};
    if (FAILED(layout->GetMetrics(&metrics))) return 0.0f;
    if (_widthCache.size() >= 512) _widthCache.clear();
    const float measured = metrics.widthIncludingTrailingWhitespace;
    _widthCache.emplace(WidthCacheKey{std::wstring(text), sizeTenths, weight, fontIdx}, measured);
    return measured;
}

void Renderer::pushClip(const Rect& rect) {
    if (!_d2d) return;
    _d2d->PushAxisAlignedClip(D2D1::RectF(rect.left, rect.top, rect.right, rect.bottom),
                              D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
}

void Renderer::popClip() {
    if (_d2d) _d2d->PopAxisAlignedClip();
}

void Renderer::pushRoundedClip(const Rect& rect, float radius) {
    if (!_d2d) return;
    ID2D1Factory1* factory = Device::get().d2dFactory();
    ComPtr<ID2D1RoundedRectangleGeometry> geom;
    const float r = (std::min)(radius, (std::min)(rect.width(), rect.height()) * 0.5f);
    if (factory && r > 0.5f &&
        SUCCEEDED(factory->CreateRoundedRectangleGeometry(
            D2D1::RoundedRect(D2D1::RectF(rect.left, rect.top, rect.right, rect.bottom), r, r), &geom))) {
        D2D1_LAYER_PARAMETERS1 params{};
        params.contentBounds = D2D1::RectF(rect.left, rect.top, rect.right, rect.bottom);
        params.geometricMask = geom.Get();
        params.maskAntialiasMode = D2D1_ANTIALIAS_MODE_PER_PRIMITIVE;
        params.maskTransform = D2D1::Matrix3x2F::Identity();
        params.opacity = 1.0f;
        params.layerOptions = D2D1_LAYER_OPTIONS1_NONE;
        _d2d->PushLayer(params, nullptr);
        ++_opacityLayerDepth;
        return;
    }
    pushOpacityLayer(rect, 1.0f);
}

void Renderer::popRoundedClip() { popOpacityLayer(); }

void Renderer::pushOpacityLayer(const Rect& bounds, float opacity) {
    if (!_d2d) return;
    D2D1_LAYER_PARAMETERS1 parameters{};
    parameters.contentBounds = D2D1::RectF(bounds.left, bounds.top, bounds.right, bounds.bottom);
    parameters.geometricMask = nullptr;
    parameters.maskAntialiasMode = D2D1_ANTIALIAS_MODE_PER_PRIMITIVE;
    parameters.maskTransform = D2D1::Matrix3x2F::Identity();
    parameters.opacity = std::clamp(opacity, 0.0f, 1.0f);
    parameters.opacityBrush = nullptr;
    parameters.layerOptions = D2D1_LAYER_OPTIONS1_NONE;
    _d2d->PushLayer(parameters, nullptr);
    ++_opacityLayerDepth;
}

void Renderer::popOpacityLayer() {
    if (!_d2d || _opacityLayerDepth == 0) return;
    _d2d->PopLayer();
    --_opacityLayerDepth;
}

void Renderer::pushFade(const Rect& bounds, float topAlpha, float bottomAlpha) {
    pushFadeAlong(bounds, {bounds.left, bounds.top}, {bounds.left, bounds.bottom}, topAlpha, bottomAlpha);
}

void Renderer::pushFadeAlong(const Rect& bounds, Point from, Point to, float topAlpha, float bottomAlpha) {
    if (!_d2d) return;
    const D2D1_GRADIENT_STOP stops[2] = {
        {0.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, std::clamp(topAlpha, 0.0f, 1.0f))},
        {1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, std::clamp(bottomAlpha, 0.0f, 1.0f))},
    };
    ComPtr<ID2D1GradientStopCollection> sc;
    ComPtr<ID2D1LinearGradientBrush> gb;
    if (SUCCEEDED(_d2d->CreateGradientStopCollection(stops, 2, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, &sc)) &&
        SUCCEEDED(_d2d->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(from.x, from.y), D2D1::Point2F(to.x, to.y)),
            sc.Get(), &gb))) {
        D2D1_LAYER_PARAMETERS1 parameters{};
        parameters.contentBounds = D2D1::RectF(bounds.left, bounds.top, bounds.right, bounds.bottom);
        parameters.maskAntialiasMode = D2D1_ANTIALIAS_MODE_PER_PRIMITIVE;
        parameters.maskTransform = D2D1::Matrix3x2F::Identity();
        parameters.opacity = 1.0f;
        parameters.opacityBrush = gb.Get();
        parameters.layerOptions = D2D1_LAYER_OPTIONS1_NONE;
        _d2d->PushLayer(parameters, nullptr);
        ++_opacityLayerDepth;
        return;
    }
    pushOpacityLayer(bounds, (topAlpha + bottomAlpha) * 0.5f);
}

void Renderer::popFade() { popOpacityLayer(); }

void Renderer::pushTranslation(float x, float y) {
    if (!_d2d) return;
    D2D1_MATRIX_3X2_F current{};
    _d2d->GetTransform(&current);
    _transformStack.push_back(current);
    _d2d->SetTransform(D2D1::Matrix3x2F::Translation(x, y) * current);
}

void Renderer::pushScale(float scale, Point center) {
    if (!_d2d) return;
    D2D1_MATRIX_3X2_F current{};
    _d2d->GetTransform(&current);
    _transformStack.push_back(current);
    _d2d->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale, D2D1::Point2F(center.x, center.y)) * current);
}

void Renderer::popTransform() {
    if (!_d2d || _transformStack.empty()) return;
    _d2d->SetTransform(_transformStack.back());
    _transformStack.pop_back();
}

ID2D1Bitmap1* Renderer::embeddedBitmap(std::wstring_view resourceName) {
    IWICImagingFactory* wic = Device::get().wicFactory();
    if (!_d2d || !wic || resourceName.empty()) return nullptr;
    const std::wstring key(resourceName);
    if (const auto found = _embeddedBitmaps.find(key); found != _embeddedBitmaps.end()) return found->second.Get();

    const std::string_view bytes = ot::core::resources::load(resourceName);
    if (bytes.empty() || bytes.size() > std::numeric_limits<DWORD>::max()) return nullptr;

    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> converter;
    if (FAILED(wic->CreateStream(&stream)) ||
        FAILED(stream->InitializeFromMemory(reinterpret_cast<BYTE*>(const_cast<char*>(bytes.data())),
                                            static_cast<DWORD>(bytes.size()))) ||
        FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(wic->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr,
                                     0.0, WICBitmapPaletteTypeCustom))) {
        return nullptr;
    }

    ComPtr<ID2D1Bitmap1> bitmap;
    if (FAILED(_d2d->CreateBitmapFromWicBitmap(converter.Get(), nullptr, &bitmap))) return nullptr;
    return _embeddedBitmaps.emplace(key, std::move(bitmap)).first->second.Get();
}

ID2D1Bitmap1* Renderer::fileBitmap(std::wstring_view filePath) {
    IWICImagingFactory* wic = Device::get().wicFactory();
    if (!_d2d || !wic || filePath.empty()) return nullptr;
    const std::wstring key(filePath);
    if (const auto found = _fileBitmaps.find(key); found != _fileBitmaps.end()) {
        found->second.lastFrame = _frameSeq;
        return found->second.bitmap.Get();
    }

    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> converter;
    if (FAILED(wic->CreateDecoderFromFilename(key.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad,
                                               &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(wic->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr,
                                     0.0, WICBitmapPaletteTypeCustom)))
        return nullptr;

    ComPtr<ID2D1Bitmap1> bitmap;
    if (FAILED(_d2d->CreateBitmapFromWicBitmap(converter.Get(), nullptr, &bitmap))) return nullptr;
    while ((_fileBitmaps.size() >= 192 || _fileBitmapBytes > kMaxGpuCoverBytes) && !_fileBitmaps.empty()) {
        auto oldest = _fileBitmaps.begin();
        for (auto it = _fileBitmaps.begin(); it != _fileBitmaps.end(); ++it) {
            if (it->second.lastFrame < oldest->second.lastFrame) oldest = it;
        }
        if (_frameSeq - oldest->second.lastFrame <= 2) break;
        _fileBitmapBytes -= oldest->second.bytes;
        _fileBitmaps.erase(oldest);
    }
    const D2D1_SIZE_U sz = bitmap->GetPixelSize();
    const size_t bytes = static_cast<size_t>(sz.width) * sz.height * 4;
    _fileBitmapBytes += bytes;
    return _fileBitmaps.emplace(key, CachedBitmapEntry{std::move(bitmap), _frameSeq, bytes}).first->second.bitmap.Get();
}

ID2D1SvgDocument* Renderer::embeddedSvgDocument(std::wstring_view resourceName) {
    ID2D1DeviceContext5* dc5 = _target.dc5() ? _target.dc5() : Device::get().resourceContext5();
    IWICImagingFactory* wic = Device::get().wicFactory();
    if (!dc5 || !wic || resourceName.empty()) return nullptr;
    const std::wstring key(resourceName);
    if (const auto found = _svgDocs.find(key); found != _svgDocs.end()) return found->second.Get();

    const std::string_view bytes = ot::core::resources::load(resourceName);
    if (bytes.empty() || bytes.size() > std::numeric_limits<DWORD>::max()) return nullptr;
    ComPtr<IWICStream> stream;
    if (FAILED(wic->CreateStream(&stream)) ||
        FAILED(stream->InitializeFromMemory(reinterpret_cast<BYTE*>(const_cast<char*>(bytes.data())),
                                            static_cast<DWORD>(bytes.size())))) {
        return nullptr;
    }
    ComPtr<ID2D1SvgDocument> doc;
    if (FAILED(dc5->CreateSvgDocument(stream.Get(), D2D1::SizeF(24.0f, 24.0f), &doc)) || !doc) return nullptr;
    if (_svgDocs.size() > 256) _svgDocs.clear();
    return _svgDocs.emplace(key, std::move(doc)).first->second.Get();
}

bool Renderer::drawEmbeddedImage(std::wstring_view resourceName, const Rect& rect, float opacity) {
    if (!_d2d || rect.width() <= 0.0f || rect.height() <= 0.0f) return false;
    ID2D1Bitmap1* bitmap = embeddedBitmap(resourceName);
    if (!bitmap) return false;
    _d2d->DrawBitmap(bitmap, D2D1::RectF(rect.left, rect.top, rect.right, rect.bottom),
                     std::clamp(opacity, 0.0f, 1.0f), D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, nullptr);
    return true;
}

bool Renderer::drawEmbeddedSvg(std::wstring_view resourceName, const Rect& rect, const Color& color, float opacity) {
    if (!_d2d || !_brush || resourceName.empty() || rect.width() <= 0.0f || rect.height() <= 0.0f) return false;
    const int px = (std::max)(8, static_cast<int>(std::lround((std::max)(rect.width(), rect.height()) * _dpiScale)));
    const Color tinted = color.withAlpha(color.a * std::clamp(opacity, 0.0f, 1.0f));
    const float side = (std::min)(rect.width(), rect.height());
    const float cx = (rect.left + rect.right) * 0.5f;
    const float cy = (rect.top + rect.bottom) * 0.5f;
    const D2D1_RECT_F dest = D2D1::RectF(cx - side * 0.5f, cy - side * 0.5f, cx + side * 0.5f, cy + side * 0.5f);

    if (px > kMaxCachedSvgMaskPx) {
        // Above 96 px, render directly from ID2D1SvgDocument without caching large mask bitmaps.
        ID2D1DeviceContext5* dc5 = _target.dc5();
        ID2D1SvgDocument* doc = embeddedSvgDocument(resourceName);
        if (dc5 && doc) {
            ComPtr<ID2D1SvgElement> root;
            doc->GetRoot(&root);
            D2D1_SVG_VIEWBOX vb{0.0f, 0.0f, 24.0f, 24.0f};
            if (root && root->IsAttributeSpecified(L"viewBox")) {
                root->GetAttributeValue(L"viewBox", D2D1_SVG_ATTRIBUTE_POD_TYPE_VIEWBOX, &vb, sizeof vb);
            }
            doc->SetViewportSize(D2D1::SizeF(side, side));
            if (root) {
                root->SetAttributeValue(L"width", side);
                root->SetAttributeValue(L"height", side);
                recolorSvgElement(root.Get(), toD2D(tinted));
            }
            D2D1_MATRIX_3X2_F prev{};
            dc5->GetTransform(&prev);
            dc5->SetTransform(D2D1::Matrix3x2F::Translation(dest.left, dest.top) * prev);
            dc5->DrawSvgDocument(doc);
            dc5->SetTransform(prev);
            return true;
        }
    }

    const int maskPx = std::clamp(px, 8, kMaxCachedSvgMaskPx);
    std::wstring key(resourceName);
    key.push_back(L'@');
    key += std::to_wstring(maskPx);

    ID2D1Bitmap1* mask = nullptr;
    if (const auto found = _svgBitmaps.find(key); found != _svgBitmaps.end()) {
        mask = found->second.Get();
    } else {
        ID2D1DeviceContext5* resDc5 = Device::get().resourceContext5();
        const float fpx = static_cast<float>(maskPx);
        const std::string_view rawSvg = ot::core::resources::load(resourceName);
        IWICImagingFactory* wic = Device::get().wicFactory();
        ComPtr<ID2D1SvgDocument> maskDoc;
        if (resDc5 && wic && !rawSvg.empty() && rawSvg.size() <= std::numeric_limits<DWORD>::max()) {
            ComPtr<IWICStream> svgStream;
            if (SUCCEEDED(wic->CreateStream(&svgStream)) &&
                SUCCEEDED(svgStream->InitializeFromMemory(reinterpret_cast<BYTE*>(const_cast<char*>(rawSvg.data())),
                                                          static_cast<DWORD>(rawSvg.size())))) {
                resDc5->CreateSvgDocument(svgStream.Get(), D2D1::SizeF(fpx, fpx), &maskDoc);
            }
        }
        if (resDc5 && maskDoc) {
            ComPtr<ID2D1Bitmap1> created;
            const D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
                D2D1_BITMAP_OPTIONS_TARGET,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
            if (SUCCEEDED(resDc5->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(maskPx), static_cast<UINT32>(maskPx)),
                                               nullptr, 0, &bp, &created))) {
                ComPtr<ID2D1SvgElement> root;
                maskDoc->GetRoot(&root);
                D2D1_SVG_VIEWBOX vb{0.0f, 0.0f, 24.0f, 24.0f};
                if (root && root->IsAttributeSpecified(L"viewBox")) {
                    root->GetAttributeValue(L"viewBox", D2D1_SVG_ATTRIBUTE_POD_TYPE_VIEWBOX, &vb, sizeof vb);
                }
                maskDoc->SetViewportSize(D2D1::SizeF(fpx, fpx));
                if (root) {
                    root->SetAttributeValue(L"width", fpx);
                    root->SetAttributeValue(L"height", fpx);
                    recolorSvgElement(root.Get(), D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f));
                    if (vb.height > fpx && fpx > 0.0f) keepSvgStrokeFloor(root.Get(), vb.height / fpx);
                }
                ComPtr<ID2D1Image> oldTarget;
                resDc5->GetTarget(&oldTarget);
                resDc5->SetTarget(created.Get());
                resDc5->SetDpi(96.0f, 96.0f);
                resDc5->SetTransform(D2D1::Matrix3x2F::Identity());
                resDc5->BeginDraw();
                resDc5->Clear(D2D1::ColorF(0, 0, 0, 0));
                resDc5->DrawSvgDocument(maskDoc.Get());
                const HRESULT drawHr = resDc5->EndDraw();
                resDc5->SetTarget(oldTarget.Get());
                if (SUCCEEDED(drawHr)) {
                    if (_svgBitmaps.size() >= 256) clearSvgCache();
                    _svgMaskBytes += static_cast<size_t>(maskPx) * maskPx * 4;
                    mask = _svgBitmaps.emplace(std::move(key), std::move(created)).first->second.Get();
                } else {
                    Device::get().lost(drawHr);
                }
            }
        }
    }
    if (!mask) return false;

    const D2D1_SIZE_F msz = mask->GetSize();
    const D2D1_RECT_F src{0.0f, 0.0f, msz.width, msz.height};
    _brush->SetColor(toD2D(tinted));
    const D2D1_ANTIALIAS_MODE prevAa = _d2d->GetAntialiasMode();
    _d2d->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
    _d2d->FillOpacityMask(mask, _brush.Get(), D2D1_OPACITY_MASK_CONTENT_GRAPHICS, &dest, &src);
    _d2d->SetAntialiasMode(prevAa);
    return true;
}

bool Renderer::drawBitmapStretch(ID2D1Bitmap1* bitmap, const Rect& dest, const Rect& src, float opacity) {
    if (!_d2d || !bitmap || dest.width() <= 0.0f || dest.height() <= 0.0f) return false;
    const D2D1_RECT_F target = D2D1::RectF(dest.left, dest.top, dest.right, dest.bottom);
    const D2D1_RECT_F source = D2D1::RectF(src.left, src.top, src.right, src.bottom);
    _d2d->DrawBitmap(bitmap, &target, opacity, D2D1_INTERPOLATION_MODE_LINEAR,
                     (src.width() > 0.0f && src.height() > 0.0f) ? &source : nullptr);
    return true;
}

bool Renderer::fillTiledBitmap(ID2D1Bitmap1* bitmap, const Rect& rect, float opacity) {
    if (!_d2d || !bitmap || rect.width() <= 0.0f || rect.height() <= 0.0f) return false;
    if (!_tileBrush) {
        const D2D1_BITMAP_BRUSH_PROPERTIES1 props = D2D1::BitmapBrushProperties1(
            D2D1_EXTEND_MODE_WRAP, D2D1_EXTEND_MODE_WRAP, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
        const D2D1_BRUSH_PROPERTIES bp = D2D1::BrushProperties(1.0f, D2D1::Matrix3x2F::Identity());
        if (FAILED(_d2d->CreateBitmapBrush(nullptr, &props, &bp, &_tileBrush)) || !_tileBrush) return false;
    }
    const float s = (std::max)(0.5f, _dpiScale);
    _tileBrush->SetBitmap(bitmap);
    _tileBrush->SetOpacity(opacity);
    _tileBrush->SetTransform(D2D1::Matrix3x2F::Scale(1.0f / s, 1.0f / s));
    _d2d->FillRectangle(D2D1::RectF(rect.left, rect.top, rect.right, rect.bottom), _tileBrush.Get());
    _tileBrush->SetBitmap(nullptr);
    return true;
}

bool Renderer::drawBitmapRect(ID2D1Bitmap1* bitmap, const Rect& dest, const Rect& src, bool contain, float opacity,
                              float radius) {
    if (!_d2d || !bitmap || dest.width() <= 0.0f || dest.height() <= 0.0f) return false;
    const D2D1_SIZE_F bmpSize = bitmap->GetSize();
    const float sw = src.width() > 0.0f ? (std::min)(src.width(), bmpSize.width - src.left) : bmpSize.width;
    const float sh = src.height() > 0.0f ? (std::min)(src.height(), bmpSize.height - src.top) : bmpSize.height;
    if (sw <= 0.0f || sh <= 0.0f) return false;

    D2D1_RECT_F source{src.left, src.top, src.left + sw, src.top + sh};
    D2D1_RECT_F target{dest.left, dest.top, dest.right, dest.bottom};
    const float targetAspect = dest.width() / dest.height();
    const float sourceAspect = sw / sh;
    if (contain) {
        if (sourceAspect > targetAspect) {
            const float fittedH = dest.width() / sourceAspect;
            const float padY = (dest.height() - fittedH) * 0.5f;
            target.top += padY;
            target.bottom = target.top + fittedH;
        } else if (sourceAspect < targetAspect) {
            const float fittedW = dest.height() * sourceAspect;
            const float padX = (dest.width() - fittedW) * 0.5f;
            target.left += padX;
            target.right = target.left + fittedW;
        }
    } else {
        if (sourceAspect > targetAspect) {
            const float cropW = sh * targetAspect;
            source.left += (sw - cropW) * 0.5f;
            source.right = source.left + cropW;
        } else if (sourceAspect < targetAspect) {
            const float cropH = sw / targetAspect;
            source.top += (sh - cropH) * 0.5f;
            source.bottom = source.top + cropH;
        }
    }

    const float alpha = std::clamp(opacity, 0.0f, 1.0f);
    if (radius > 0.5f) {
        const float r = (std::min)(radius, (std::min)(target.right - target.left, target.bottom - target.top) * 0.5f);
        if (!_bitmapBrush) {
            const D2D1_BITMAP_BRUSH_PROPERTIES1 props = D2D1::BitmapBrushProperties1(
                D2D1_EXTEND_MODE_CLAMP, D2D1_EXTEND_MODE_CLAMP, D2D1_INTERPOLATION_MODE_LINEAR);
            const D2D1_BRUSH_PROPERTIES bp = D2D1::BrushProperties(1.0f, D2D1::Matrix3x2F::Identity());
            _d2d->CreateBitmapBrush(bitmap, &props, &bp, &_bitmapBrush);
        }
        if (_bitmapBrush) {
            const float sx = (target.right - target.left) / (std::max)(1.0f, source.right - source.left);
            const float sy = (target.bottom - target.top) / (std::max)(1.0f, source.bottom - source.top);
            _bitmapBrush->SetBitmap(bitmap);
            _bitmapBrush->SetOpacity(alpha);
            _bitmapBrush->SetTransform(D2D1::Matrix3x2F::Translation(-source.left, -source.top) *
                                       D2D1::Matrix3x2F::Scale(sx, sy) *
                                       D2D1::Matrix3x2F::Translation(target.left, target.top));
            _d2d->FillRoundedRectangle(D2D1::RoundedRect(target, r, r), _bitmapBrush.Get());
            _bitmapBrush->SetBitmap(nullptr);
            return true;
        }
    }
    _d2d->DrawBitmap(bitmap, target, alpha, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, &source);
    return true;
}

bool Renderer::drawBlurredBitmap(ID2D1Bitmap1* bitmap, const Rect& dest, float blurDip, float saturation,
                                 float opacity, float radius) {
    if (!_d2d || !bitmap || dest.width() <= 0.0f || dest.height() <= 0.0f) return false;
    if (!_scaleEffect) _d2d->CreateEffect(CLSID_D2D1Scale, &_scaleEffect);
    if (!_satEffect) _d2d->CreateEffect(CLSID_D2D1Saturation, &_satEffect);
    if (!_blurEffect) _d2d->CreateEffect(CLSID_D2D1GaussianBlur, &_blurEffect);
    if (!_scaleEffect || !_satEffect || !_blurEffect) {
        return drawBitmapFitted(bitmap, dest, opacity, radius);
    }

    const D2D1_SIZE_F bmpSize = bitmap->GetSize();
    if (bmpSize.width <= 0.0f || bmpSize.height <= 0.0f) return false;
    const float coverScale = (std::max)(dest.width() / bmpSize.width, dest.height() / bmpSize.height);
    const float sw = bmpSize.width * coverScale;
    const float sh = bmpSize.height * coverScale;

    _scaleEffect->SetInput(0, bitmap);
    _scaleEffect->SetValue(D2D1_SCALE_PROP_SCALE, D2D1::Vector2F(coverScale, coverScale));
    _scaleEffect->SetValue(D2D1_SCALE_PROP_INTERPOLATION_MODE, D2D1_SCALE_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);

    _satEffect->SetInputEffect(0, _scaleEffect.Get());
    _satEffect->SetValue(D2D1_SATURATION_PROP_SATURATION, std::clamp(saturation, 0.0f, 3.0f));

    _blurEffect->SetInputEffect(0, _satEffect.Get());
    _blurEffect->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, (std::max)(0.0f, blurDip / 3.0f));
    _blurEffect->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);
    _blurEffect->SetValue(D2D1_GAUSSIANBLUR_PROP_OPTIMIZATION, D2D1_GAUSSIANBLUR_OPTIMIZATION_SPEED);

    const float ox = dest.left + (dest.width() - sw) * 0.5f;
    const float oy = dest.top + (dest.height() - sh) * 0.5f;
    if (radius > 0.5f) pushRoundedClip(dest, radius);
    else pushClip(dest);
    if (opacity < 0.999f) pushOpacityLayer(dest, opacity);
    _d2d->DrawImage(_blurEffect.Get(), D2D1::Point2F(ox, oy));
    if (opacity < 0.999f) popOpacityLayer();
    if (radius > 0.5f) popRoundedClip();
    else popClip();

    _scaleEffect->SetInput(0, nullptr);
    return true;
}

bool Renderer::drawBitmapFitted(ID2D1Bitmap1* bitmap, const Rect& rect, float opacity, float radius) {
    if (!bitmap) return false;
    const D2D1_SIZE_F size = bitmap->GetSize();
    return drawBitmapRect(bitmap, rect, {0.0f, 0.0f, size.width, size.height}, false, opacity, radius);
}

bool Renderer::drawFileImage(std::wstring_view filePath, const Rect& rect, float opacity) {
    return drawBitmapFitted(fileBitmap(filePath), rect, opacity, 0.0f);
}

bool Renderer::drawCoverPixels(std::wstring_view cacheKey, const uint8_t* pbgra, int pixelWidth, int pixelHeight,
                               int stride, const Rect& rect, float opacity, float radius) {
    if (!_d2d || !pbgra || pixelWidth <= 0 || pixelHeight <= 0 || pixelWidth > 16384 || pixelHeight > 16384 ||
        stride < pixelWidth * 4 || cacheKey.empty())
        return false;
    const std::wstring key(cacheKey);
    ID2D1Bitmap1* bmp = nullptr;
    if (const auto found = _fileBitmaps.find(key); found != _fileBitmaps.end()) {
        found->second.lastFrame = _frameSeq;
        bmp = found->second.bitmap.Get();
    } else {
        while ((_fileBitmaps.size() >= 192 || _fileBitmapBytes > kMaxGpuCoverBytes) && !_fileBitmaps.empty()) {
            auto oldest = _fileBitmaps.begin();
            for (auto it = _fileBitmaps.begin(); it != _fileBitmaps.end(); ++it) {
                if (it->second.lastFrame < oldest->second.lastFrame) oldest = it;
            }
            if (_frameSeq - oldest->second.lastFrame <= 2) break;   // protect textures painted in last 2 frames
            _fileBitmapBytes -= oldest->second.bytes;
            _fileBitmaps.erase(oldest);
        }
        const D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        ComPtr<ID2D1Bitmap1> created;
        if (FAILED(_d2d->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(pixelWidth), static_cast<UINT32>(pixelHeight)),
                                      pbgra, static_cast<UINT32>(stride), &props, &created))) {
            return false;
        }
        const size_t bytes = static_cast<size_t>(pixelWidth) * pixelHeight * 4;
        _fileBitmapBytes += bytes;
        bmp = _fileBitmaps.emplace(key, CachedBitmapEntry{std::move(created), _frameSeq, bytes})
                  .first->second.bitmap.Get();
    }
    return drawBitmapFitted(bmp, rect, opacity, radius);
}

bool Renderer::drawCachedCover(std::wstring_view sourceUrlOrPath, const Rect& rect, float opacity, float radius) {
    if (!_d2d || sourceUrlOrPath.empty() || rect.width() <= 0.0f || rect.height() <= 0.0f) return false;
    const int targetPx = static_cast<int>(std::ceil((std::max)(rect.width(), rect.height()) * _dpiScale));
    const auto cover = CoverImageCache::get().request(sourceUrlOrPath, (std::max)(64, targetPx));
    if (!cover || cover->pbgra.empty()) return false;
    return drawCoverPixels(cover->cacheKey, cover->pbgra.data(), cover->width, cover->height, cover->stride, rect,
                           opacity, radius);
}

bool Renderer::drawEmbeddedTiledImage(std::wstring_view resourceName, const Rect& rect, float opacity) {
    if (!_d2d || rect.width() <= 0.0f || rect.height() <= 0.0f) return false;
    ID2D1Bitmap1* bitmap = embeddedBitmap(resourceName);
    if (!bitmap) return false;
    const std::wstring key(resourceName);
    ID2D1BitmapBrush1* brush = nullptr;
    if (const auto found = _tiledBrushes.find(key); found != _tiledBrushes.end()) {
        brush = found->second.Get();
    } else {
        const D2D1_BITMAP_BRUSH_PROPERTIES1 props = D2D1::BitmapBrushProperties1(
            D2D1_EXTEND_MODE_WRAP, D2D1_EXTEND_MODE_WRAP, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
        const D2D1_BRUSH_PROPERTIES bp = D2D1::BrushProperties(1.0f, D2D1::Matrix3x2F::Identity());
        ComPtr<ID2D1BitmapBrush1> created;
        if (SUCCEEDED(_d2d->CreateBitmapBrush(bitmap, &props, &bp, &created))) {
            brush = _tiledBrushes.emplace(key, std::move(created)).first->second.Get();
        }
    }
    if (!brush) return false;
    const float s = (std::max)(0.5f, _dpiScale);
    brush->SetTransform(D2D1::Matrix3x2F::Scale(1.0f / s, 1.0f / s));
    brush->SetOpacity(std::clamp(opacity, 0.0f, 1.0f));
    _d2d->FillRectangle(D2D1::RectF(rect.left, rect.top, rect.right, rect.bottom), brush);
    return true;
}

void Renderer::fillCircle(float cx, float cy, float radius, const Color& color) {
    if (!_d2d || !_brush || radius <= 0.0f) return;
    _brush->SetColor(toD2D(color));
    _d2d->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), _brush.Get());
}

void Renderer::strokeCircle(float cx, float cy, float radius, const Color& color, float thickness) {
    if (!_d2d || !_brush || radius <= 0.0f || thickness <= 0.0f) return;
    _brush->SetColor(toD2D(color));
    _d2d->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), _brush.Get(), thickness);
}

IDWriteTextFormat* Renderer::textFormat(float fontSize, TextAlign align, int weight, float lineHeight, bool wrap,
                                        TextFont font, float opsz, bool italic) {
    IDWriteFactory* dw = Device::get().dwriteFactory();
    if (!dw) return nullptr;
    const float clampedOpsz = opsz > 0.0f ? opsz : std::clamp(fontSize, 12.0f, 96.0f);
    const FormatKey key{
        static_cast<int>(std::lround(fontSize * 10.0f)),
        static_cast<int>(align),
        weight,
        static_cast<int>(std::lround(lineHeight * 10.0f)),
        static_cast<int>(std::lround(clampedOpsz * 10.0f)),
        static_cast<int>(font),
        wrap,
        italic,
    };
    if (const auto found = _formats.find(key); found != _formats.end()) return found->second.Get();
    if (_formats.size() >= 512) _formats.clear();

    const wchar_t* family = fontFallback::interfaceFamily;
    IDWriteFontCollection* collection = nullptr;
    const EmbeddedFonts& fonts = Device::get().fonts();
    if (font == TextFont::Monospace) {
        if (fonts.available()) {
            family = fonts.monospaceFamily();
            collection = fonts.collection();
        } else {
            family = fontFallback::monospaceFamily;
        }
    } else if (font == TextFont::EmbeddedDisplay || _interfaceFontOverride.empty()) {
        if (fonts.available()) {
            family = fonts.interfaceFamily();
            collection = fonts.collection();
        }
    } else {
        family = _interfaceFontOverride.c_str();
        collection = _interfaceFontFromSystem ? nullptr : fonts.collection();
    }

    ComPtr<IDWriteTextFormat> format;
    ComPtr<IDWriteFactory6> dw6;
    if (SUCCEEDED(dw->QueryInterface(IID_PPV_ARGS(&dw6))) && dw6) {
        const DWRITE_FONT_AXIS_VALUE axes[3] = {
            {DWRITE_FONT_AXIS_TAG_WEIGHT, static_cast<FLOAT>(std::clamp(weight, 100, 900))},
            {DWRITE_FONT_AXIS_TAG_OPTICAL_SIZE, clampedOpsz},
            {DWRITE_FONT_AXIS_TAG_ITALIC, italic ? 1.0f : 0.0f},
        };
        ComPtr<IDWriteTextFormat3> f3;
        if (SUCCEEDED(dw6->CreateTextFormat(family, collection, axes, 3, fontSize, L"en-us", &f3)) && f3) {
            format = f3;
        }
    }
    if (!format) {
        const DWRITE_FONT_WEIGHT dwWeight =
            weight <= 320 ? DWRITE_FONT_WEIGHT_LIGHT
                          : (weight >= 580 ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
        if (FAILED(dw->CreateTextFormat(family, collection, dwWeight,
                                        italic ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL,
                                        DWRITE_FONT_STRETCH_NORMAL, fontSize, L"en-us", &format))) {
            return nullptr;
        }
    }

    switch (align) {
        case TextAlign::Center: format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER); break;
        case TextAlign::Right: format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING); break;
        default: format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING); break;
    }
    format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    format->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    ComPtr<IDWriteInlineObject> trimmingSign;
    if (!wrap && SUCCEEDED(dw->CreateEllipsisTrimmingSign(format.Get(), &trimmingSign))) {
        const DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        format->SetTrimming(&trimming, trimmingSign.Get());
    }
    if (lineHeight > 0.0f) {
        format->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, lineHeight, lineHeight * 0.8f);
    }
    return _formats.emplace(key, std::move(format)).first->second.Get();
}

void Renderer::drawText(std::wstring_view text, const Rect& rect, float fontSize, const Color& color,
                        TextAlign align, bool bold, bool wrap, TextFont font, bool light) {
    const int weight = light ? 300 : (bold ? 600 : 400);
    drawTextStyled(text, rect, fontSize, color, align, weight, 0.0f, 0.0f, wrap, font, 0.0f);
}

void Renderer::drawTextStyled(std::wstring_view text, const Rect& rect, float fontSize, const Color& color,
                              TextAlign align, int weight, float lineHeight, float tracking, bool wrap,
                              TextFont font, float opsz, bool italic) {
    if (!_d2d || !_brush || text.empty()) return;
    IDWriteTextFormat* format = textFormat(fontSize, align, weight, lineHeight, wrap, font, opsz, italic);
    if (!format) return;
    _brush->SetColor(toD2D(color));
    float dpiX = 96.0f, dpiY = 96.0f;
    _d2d->GetDpi(&dpiX, &dpiY);
    const float scaleX = (std::max)(0.5f, dpiX / 96.0f);
    const float scaleY = (std::max)(0.5f, dpiY / 96.0f);
    const float textLeft = std::round(rect.left * scaleX) / scaleX;
    const float textTop = std::round(rect.top * scaleY) / scaleY;
    if (std::fabs(tracking) > 0.001f) {
        IDWriteFactory* dw = Device::get().dwriteFactory();
        ComPtr<IDWriteTextLayout> layout;
        if (dw && SUCCEEDED(dw->CreateTextLayout(text.data(), static_cast<UINT32>(text.size()), format,
                                                 (std::max)(1.0f, rect.width()), (std::max)(1.0f, rect.height()),
                                                 &layout)) &&
            layout) {
            ComPtr<IDWriteTextLayout1> l1;
            if (SUCCEEDED(layout.As(&l1)) && l1) {
                const float half = tracking * fontSize * 0.5f;
                l1->SetCharacterSpacing(half, half, 0.0f, {0u, static_cast<UINT32>(text.size())});
            }
            _d2d->DrawTextLayout(D2D1::Point2F(textLeft, textTop), layout.Get(), _brush.Get(),
                                 D2D1_DRAW_TEXT_OPTIONS_CLIP);
            return;
        }
    }
    _d2d->DrawTextW(text.data(), static_cast<UINT32>(text.size()), format,
                    D2D1::RectF(textLeft, textTop, rect.right, rect.bottom), _brush.Get(),
                    D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

bool Renderer::drawKaraokeLine(std::wstring_view text, const Rect& rect, float fontSize, const Color& sungColor,
                               const Color& restColor, float sweepCharProgress, TextAlign align, bool bold,
                               bool wrap, TextFont font) {
    IDWriteFactory* dw = Device::get().dwriteFactory();
    if (!_d2d || !_brush || !dw || text.empty() || rect.width() <= 1.0f || rect.height() <= 1.0f) return false;
    IDWriteTextFormat* format = textFormat(fontSize, align, bold ? 600 : 400, 0.0f, wrap, font, 0.0f);
    if (!format) return false;
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dw->CreateTextLayout(text.data(), static_cast<UINT32>(text.size()), format, rect.width(),
                                    rect.height(), &layout)) ||
        !layout) {
        return false;
    }

    const float totalChars = static_cast<float>(text.size());
    if (sweepCharProgress >= totalChars) {
        _brush->SetColor(toD2D(sungColor));
        pushClip(rect);
        _d2d->DrawTextLayout(D2D1::Point2F(rect.left, rect.top), layout.Get(), _brush.Get(),
                             D2D1_DRAW_TEXT_OPTIONS_CLIP);
        popClip();
        return true;
    }

    pushClip(rect);
    _brush->SetColor(toD2D(restColor));
    _d2d->DrawTextLayout(D2D1::Point2F(rect.left, rect.top), layout.Get(), _brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    popClip();

    if (sweepCharProgress <= 0.0f) return true;

    const UINT32 charIdx =
        (std::min<UINT32>)(static_cast<UINT32>(text.size() - 1), static_cast<UINT32>(std::floor(sweepCharProgress)));
    const float frac = std::clamp(sweepCharProgress - static_cast<float>(charIdx), 0.0f, 1.0f);
    FLOAT hx = 0.0f, hy = 0.0f;
    DWRITE_HIT_TEST_METRICS htm{};
    if (FAILED(layout->HitTestTextPosition(charIdx, FALSE, &hx, &hy, &htm))) return true;

    _brush->SetColor(toD2D(sungColor));
    if (htm.top > 0.5f) {
        const Rect above{rect.left, rect.top, rect.right, (std::min)(rect.bottom, rect.top + htm.top)};
        if (above.height() > 0.5f) {
            pushClip(above);
            _d2d->DrawTextLayout(D2D1::Point2F(rect.left, rect.top), layout.Get(), _brush.Get(),
                                 D2D1_DRAW_TEXT_OPTIONS_CLIP);
            popClip();
        }
    }
    const float sweepX = rect.left + htm.left + frac * htm.width;
    const Rect currentRowClip{rect.left, (std::max)(rect.top, rect.top + htm.top), (std::min)(rect.right, sweepX),
                              (std::min)(rect.bottom, rect.top + htm.top + htm.height)};
    if (currentRowClip.width() > 0.25f && currentRowClip.height() > 0.25f) {
        pushClip(currentRowClip);
        _d2d->DrawTextLayout(D2D1::Point2F(rect.left, rect.top), layout.Get(), _brush.Get(),
                             D2D1_DRAW_TEXT_OPTIONS_CLIP);
        popClip();
    }
    return true;
}

bool Renderer::drawHighlightedText(std::wstring_view text, const Rect& rect, float fontSize, const Color& baseColor,
                                   const Color& highlightColor, const Color& highlightFill,
                                   const std::vector<std::pair<uint32_t, uint32_t>>& ranges, TextAlign align,
                                   bool bold, bool wrap, TextFont font) {
    IDWriteFactory* dw = Device::get().dwriteFactory();
    if (!_d2d || !dw || text.empty() || rect.width() <= 1.0f || rect.height() <= 1.0f) return false;
    IDWriteTextFormat* format = textFormat(fontSize, align, bold ? 600 : 400, 0.0f, wrap, font, 0.0f);
    if (!format) return false;
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dw->CreateTextLayout(text.data(), static_cast<UINT32>(text.size()), format, rect.width(), rect.height(),
                                    &layout)))
        return false;

    const UINT32 total = static_cast<UINT32>(text.size());
    if (!_highlightBrush) _d2d->CreateSolidColorBrush(toD2D(highlightColor), &_highlightBrush);
    if (_highlightBrush) _highlightBrush->SetColor(toD2D(highlightColor));
    for (const auto& [start, end] : ranges) {
        if (start >= end || start >= total) continue;
        const UINT32 len = (std::min)(end, total) - start;
        UINT32 actual = 0;
        layout->HitTestTextRange(start, len, 0.0f, 0.0f, nullptr, 0, &actual);
        if (actual > 0 && highlightFill.a > 0.0f) {
            std::vector<DWRITE_HIT_TEST_METRICS> boxes(actual);
            if (SUCCEEDED(layout->HitTestTextRange(start, len, 0.0f, 0.0f, boxes.data(), actual, &actual))) {
                for (UINT32 i = 0; i < actual; ++i) {
                    const auto& b = boxes[i];
                    fillRect({rect.left + b.left - 2.0f, rect.top + b.top, rect.left + b.left + b.width + 2.0f,
                              rect.top + b.top + b.height},
                             highlightFill, 3.0f);
                }
            }
        }
        if (_highlightBrush) layout->SetDrawingEffect(_highlightBrush.Get(), DWRITE_TEXT_RANGE{start, len});
    }
    if (_brush) {
        _brush->SetColor(toD2D(baseColor));
        _d2d->DrawTextLayout({rect.left, rect.top}, layout.Get(), _brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
    return true;
}

bool Renderer::savePng(const fs::path& file) {
    _pendingCapture = file;
    _captureOk = false;
    return true;
}

bool Renderer::writeCapture(IDXGISwapChain1* swapChain, const fs::path& file) {
    ID3D11Device* dev = Device::get().d3dDevice();
    ID3D11DeviceContext* ctx = Device::get().d3dContext();
    IWICImagingFactory* wic = Device::get().wicFactory();
    if (!swapChain || !dev || !ctx) return false;

    ComPtr<ID3D11Texture2D> backBuffer;
    if (FAILED(swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer)))) return false;

    D3D11_TEXTURE2D_DESC desc{};
    backBuffer->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.BindFlags = 0;
    desc.MiscFlags = 0;
    desc.SampleDesc.Count = 1;

    ComPtr<ID3D11Texture2D> staging;
    if (FAILED(dev->CreateTexture2D(&desc, nullptr, &staging))) return false;
    ctx->CopyResource(staging.Get(), backBuffer.Get());

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return false;

    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);

    bool ok = false;
    if (wic) {
        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapEncoder> encoder;
        ComPtr<IWICBitmapFrameEncode> frame;
        ComPtr<IPropertyBag2> properties;

        if (SUCCEEDED(wic->CreateStream(&stream)) &&
            SUCCEEDED(stream->InitializeFromFilename(file.c_str(), GENERIC_WRITE)) &&
            SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) &&
            SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) &&
            SUCCEEDED(encoder->CreateNewFrame(&frame, &properties)) && SUCCEEDED(frame->Initialize(properties.Get())) &&
            SUCCEEDED(frame->SetSize(desc.Width, desc.Height))) {
            WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
            if (SUCCEEDED(frame->SetPixelFormat(&format)) &&
                SUCCEEDED(frame->WritePixels(desc.Height, mapped.RowPitch, mapped.RowPitch * desc.Height,
                                             static_cast<BYTE*>(mapped.pData))) &&
                SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit())) {
                ok = true;
            }
        }
    }

    ctx->Unmap(staging.Get(), 0);
    return ok;
}

} // namespace ot::gfx
