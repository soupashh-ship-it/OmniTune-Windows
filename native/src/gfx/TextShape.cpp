#include "gfx/TextShape.h"

#include "gfx/Device.h"

#include <d2d1_1helper.h>

#include <algorithm>
#include <cmath>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace ot::gfx {
namespace {

class OffsetSink final : public IDWriteGeometrySink {
public:
    OffsetSink(ID2D1GeometrySink* target, float dx, float dy) : _target(target), _dx(dx), _dy(dy) {}

    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(++_refs); }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = static_cast<ULONG>(--_refs);
        if (n == 0) delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        if (!out) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IDWriteGeometrySink) ||
            riid == __uuidof(ID2D1SimplifiedGeometrySink)) {
            *out = this;
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }

    void STDMETHODCALLTYPE SetFillMode(D2D1_FILL_MODE fillMode) override { _target->SetFillMode(fillMode); }
    void STDMETHODCALLTYPE SetSegmentFlags(D2D1_PATH_SEGMENT vertexFlags) override { _target->SetSegmentFlags(vertexFlags); }
    void STDMETHODCALLTYPE BeginFigure(D2D1_POINT_2F startPoint, D2D1_FIGURE_BEGIN figureBegin) override {
        _target->BeginFigure(D2D1::Point2F(startPoint.x + _dx, startPoint.y + _dy), figureBegin);
    }
    void STDMETHODCALLTYPE AddLines(const D2D1_POINT_2F* points, UINT32 count) override {
        std::vector<D2D1_POINT_2F> moved(count);
        for (UINT32 i = 0; i < count; ++i) moved[i] = D2D1::Point2F(points[i].x + _dx, points[i].y + _dy);
        _target->AddLines(moved.data(), count);
    }
    void STDMETHODCALLTYPE AddBeziers(const D2D1_BEZIER_SEGMENT* beziers, UINT32 count) override {
        std::vector<D2D1_BEZIER_SEGMENT> moved(count);
        for (UINT32 i = 0; i < count; ++i) {
            moved[i] = {
                D2D1::Point2F(beziers[i].point1.x + _dx, beziers[i].point1.y + _dy),
                D2D1::Point2F(beziers[i].point2.x + _dx, beziers[i].point2.y + _dy),
                D2D1::Point2F(beziers[i].point3.x + _dx, beziers[i].point3.y + _dy),
            };
        }
        _target->AddBeziers(moved.data(), count);
    }
    void STDMETHODCALLTYPE EndFigure(D2D1_FIGURE_END figureEnd) override { _target->EndFigure(figureEnd); }
    HRESULT STDMETHODCALLTYPE Close() override { return S_OK; }

private:
    ID2D1GeometrySink* _target = nullptr;
    float _dx = 0.0f;
    float _dy = 0.0f;
    LONG _refs = 0;
};

class Collector final : public IDWriteTextRenderer {
public:
    Collector(ID2D1Factory1* factory, float pxPerDip) : _factory(factory), _pxPerDip(pxPerDip) {}

    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(++_refs); }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = static_cast<ULONG>(--_refs);
        if (n == 0) delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        if (!out) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IDWritePixelSnapping) ||
            riid == __uuidof(IDWriteTextRenderer)) {
            *out = this;
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE IsPixelSnappingDisabled(void*, BOOL* isDisabled) override {
        *isDisabled = FALSE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetCurrentTransform(void*, DWRITE_MATRIX* transform) override {
        *transform = {1, 0, 0, 1, 0, 0};
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPixelsPerDip(void*, FLOAT* pixelsPerDip) override {
        *pixelsPerDip = _pxPerDip;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DrawGlyphRun(void*, FLOAT baselineOriginX, FLOAT baselineOriginY,
                                           DWRITE_MEASURING_MODE, const DWRITE_GLYPH_RUN* run,
                                           const DWRITE_GLYPH_RUN_DESCRIPTION*, IUnknown*) override {
        if (!run || !run->fontFace || run->glyphCount == 0) return S_OK;
        ComPtr<ID2D1GeometrySink> sink;
        if (!path) {
            if (FAILED(_factory->CreatePathGeometry(&path)) || FAILED(path->Open(&pathSink))) return E_FAIL;
            pathSink->SetFillMode(D2D1_FILL_MODE_WINDING);
        }
        const float snappedY = std::round(baselineOriginY * _pxPerDip) / _pxPerDip;
        const float dy = snappedY - baselineOriginY;
        const HRESULT hr = run->fontFace->GetGlyphRunOutline(
            run->fontEmSize, run->glyphIndices, run->glyphAdvances, run->glyphOffsets, run->glyphCount,
            run->isSideways, (run->bidiLevel & 1) != 0,
            ComPtr<IDWriteGeometrySink>(new OffsetSink(pathSink.Get(), baselineOriginX, baselineOriginY + dy)).Get());
        if (SUCCEEDED(hr)) ++rows;
        return hr;
    }

    HRESULT STDMETHODCALLTYPE DrawUnderline(void*, FLOAT, FLOAT, const DWRITE_UNDERLINE*, IUnknown*) override {
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DrawStrikethrough(void*, FLOAT, FLOAT, const DWRITE_STRIKETHROUGH*, IUnknown*) override {
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DrawInlineObject(void*, FLOAT, FLOAT, IDWriteInlineObject*, BOOL, BOOL,
                                               IUnknown*) override {
        hasUnsupported = true;
        return E_NOTIMPL;
    }

    ComPtr<ID2D1PathGeometry> path;
    ComPtr<ID2D1GeometrySink> pathSink;
    int rows = 0;
    bool hasUnsupported = false;

private:
    ID2D1Factory1* _factory = nullptr;
    float _pxPerDip = 1.0f;
    LONG _refs = 0;
};

} // namespace

struct TextShape::Impl {
    uint64_t generation = 0;
    ComPtr<ID2D1GeometryRealization> realization;
};

TextShapeRegistry::TextShapeRegistry() {
    _hookId = Device::get().addReleaseHook([this] { releaseAll(); });
}

TextShapeRegistry::~TextShapeRegistry() {
    if (_hookId != 0) Device::get().removeReleaseHook(_hookId);
}

TextShapeRegistry& TextShapeRegistry::get() {
    static TextShapeRegistry instance;
    return instance;
}

void TextShapeRegistry::track(const std::shared_ptr<TextShape::Impl>& entry) {
    std::lock_guard lock(_mutex);
    std::erase_if(_entries, [](const std::weak_ptr<TextShape::Impl>& w) { return w.expired(); });
    _entries.push_back(entry);
}

void TextShapeRegistry::releaseAll() {
    std::lock_guard lock(_mutex);
    for (const auto& weak : _entries) {
        if (auto impl = weak.lock()) {
            impl->realization.Reset();
            impl->generation = 0;
        }
    }
    _entries.clear();
}

size_t TextShapeRegistry::liveShapes() {
    std::lock_guard lock(_mutex);
    std::erase_if(_entries, [](const std::weak_ptr<TextShape::Impl>& w) { return w.expired(); });
    return _entries.size();
}

bool TextShape::build(IDWriteTextLayout* layout, float pxPerDip, int maxZoom) {
    release();
    auto& dev = Device::get();
    if (!layout || !dev.ensure() || !dev.d2dFactory() || !dev.resourceContext()) return false;
    pxPerDip = (std::max)(0.5f, pxPerDip);

    ComPtr<ID2D1DeviceContext1> dc1;
    if (FAILED(dev.resourceContext()->QueryInterface(IID_PPV_ARGS(&dc1))) || !dc1) return false;

    ComPtr<Collector> collector(new Collector(dev.d2dFactory(), pxPerDip));
    if (FAILED(layout->Draw(nullptr, collector.Get(), 0.0f, 0.0f)) || collector->hasUnsupported ||
        !collector->path || !collector->pathSink) {
        return false;
    }
    if (FAILED(collector->pathSink->Close())) return false;

    const float tolerance = D2D1::ComputeFlatteningTolerance(
        D2D1::Matrix3x2F::Identity(), 96.0f * pxPerDip, 96.0f * pxPerDip,
        static_cast<float>((std::max)(1, maxZoom)));

    ComPtr<ID2D1GeometryRealization> realization;
    if (FAILED(dc1->CreateFilledGeometryRealization(collector->path.Get(), tolerance, &realization)) || !realization) {
        return false;
    }

    auto impl = std::make_shared<Impl>();
    impl->generation = dev.generation();
    impl->realization = std::move(realization);
    _impl = impl;
    _pxPerDip = pxPerDip;
    _rowsBuilt = collector->rows;
    TextShapeRegistry::get().track(impl);
    return true;
}

void TextShape::release() {
    _impl.reset();
    _pxPerDip = 0.0f;
    _rowsBuilt = 0;
}

bool TextShape::ready() const {
    return _impl && _impl->realization && _impl->generation == Device::get().generation();
}

void TextShape::draw(ID2D1DeviceContext* dc, float x, float y, const Color& color,
                     ID2D1SolidColorBrush* sharedBrush) const {
    if (!dc || !ready()) return;
    ComPtr<ID2D1DeviceContext1> dc1;
    if (FAILED(dc->QueryInterface(IID_PPV_ARGS(&dc1))) || !dc1) return;

    ComPtr<ID2D1SolidColorBrush> ownedBrush;
    ID2D1SolidColorBrush* brush = sharedBrush;
    if (!brush) {
        if (FAILED(dc->CreateSolidColorBrush(D2D1::ColorF(color.r, color.g, color.b, color.a), &ownedBrush))) {
            return;
        }
        brush = ownedBrush.Get();
    } else {
        brush->SetColor(D2D1::ColorF(color.r, color.g, color.b, color.a));
    }

    D2D1_MATRIX_3X2_F prev{};
    dc->GetTransform(&prev);
    dc->SetTransform(D2D1::Matrix3x2F::Translation(x, y) * prev);
    dc1->DrawGeometryRealization(_impl->realization.Get(), brush);
    dc->SetTransform(prev);
}

} // namespace ot::gfx
