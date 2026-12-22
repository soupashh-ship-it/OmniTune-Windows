// Direct3D 11 + DXGI waitable flip-model swapchain (via Device / WindowTarget) with Direct2D 1.1+
// GPU effects, DirectWrite variable font axes, and ID2D1SvgDocument icon rendering.
#pragma once

#include "gfx/Device.h"
#include "gfx/EmbeddedFonts.h"
#include "gfx/Theme.h"

#include <d2d1_3.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <dwrite_3.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ot::gfx {

namespace fs = std::filesystem;

struct Point {
    float x = 0.0f;
    float y = 0.0f;
};

struct Rect {
    float left = 0, top = 0, right = 0, bottom = 0;
    float width() const { return right - left; }
    float height() const { return bottom - top; }
    bool empty() const { return right <= left || bottom <= top; }
    bool contains(float x, float y) const { return x >= left && x < right && y >= top && y < bottom; }
    bool contains(Point p) const { return contains(p.x, p.y); }
    bool intersects(const Rect& o) const { return left < o.right && o.left < right && top < o.bottom && o.top < bottom; }
    float cx() const { return (left + right) * 0.5f; }
    float cy() const { return (top + bottom) * 0.5f; }
    Rect intersect(const Rect& o) const {
        const float l = left > o.left ? left : o.left;
        const float t = top > o.top ? top : o.top;
        const float r = right < o.right ? right : o.right;
        const float b = bottom < o.bottom ? bottom : o.bottom;
        return r > l && b > t ? Rect{l, t, r, b} : Rect{};
    }
    Rect center(float cw, float ch) const {
        return {left + (width() - cw) * 0.5f, top + (height() - ch) * 0.5f, left + (width() + cw) * 0.5f,
                top + (height() + ch) * 0.5f};
    }
    Rect scaled(float s) const { return center(width() * s, height() * s); }
    Rect inset(float dx, float dy) const { return {left + dx, top + dy, right - dx, bottom - dy}; }
    Rect inset(float d) const { return inset(d, d); }
    Rect offset(float dx, float dy) const { return {left + dx, top + dy, right + dx, bottom + dy}; }
};

inline Rect makeRect(float x, float y, float w, float h) { return {x, y, x + w, y + h}; }

enum class TextAlign { Left, Center, Right };
enum class TextFont { Interface, Monospace, EmbeddedDisplay };

class Renderer {
public:
    Renderer();
    ~Renderer();

    bool initialize(HWND hwnd, int width, int height, float dpiScale);
    bool initializeShared(HWND hwnd, int width, int height, float dpiScale, Renderer& sharedFrom);
    void shutdown();

    ID3D11Device* d3dDevice() const { return Device::get().d3dDevice(); }
    ID3D11DeviceContext* d3dContext() const { return Device::get().d3dContext(); }
    ID2D1DeviceContext* d2dContext() const {
        return _d2d ? _d2d.Get() : (_target.dc() ? _target.dc() : Device::get().resourceContext());
    }
    ID2D1Multithread* d2dMultithread() const { return Device::get().d2dMultithread(); }
    uint64_t generation() const { return Device::get().generation(); }

    void useComposition(bool on) { _target.useComposition(on); }
    bool usingComposition() const { return _target.usingComposition(); }
    bool hasSwapChain() const { return _target.hasSwapChain(); }
    HANDLE frameLatencyWaitable() const { return _target.frameLatencyWaitable(); }
    void releaseTarget() { _target.release(); }
    void abandonTarget() { _target.abandon(); }

    bool drawBitmapRect(ID2D1Bitmap1* bitmap, const Rect& dest, const Rect& src, bool contain = true,
                        float opacity = 1.0f, float radius = 0.0f);
    bool drawBitmapStretch(ID2D1Bitmap1* bitmap, const Rect& dest, const Rect& src, float opacity = 1.0f);
    bool fillTiledBitmap(ID2D1Bitmap1* bitmap, const Rect& rect, float opacity = 1.0f);
    bool drawBlurredBitmap(ID2D1Bitmap1* bitmap, const Rect& dest, float blurDip, float saturation = 1.0f,
                           float opacity = 1.0f, float radius = 0.0f);
    bool resize(int width, int height);
    void setDpiScale(float scale);
    void setInterfaceFont(std::wstring_view family);

    bool beginFrame();
    bool endFrame(bool vsync = true, uint32_t syncInterval = 1, const RECT* dirtyRect = nullptr);

    void clear(const Color& color);
    void fillSurface(const Rect& rect, const Color& color, bool translucent, float radius = 0.0f);
    void fillRect(const Rect& rect, const Color& color, float radius = 0.0f);
    void fillVerticalGradient(const Rect& rect, const Color& topColor, const Color& bottomColor, float radius = 0.0f);
    void fillHorizontalGradient(const Rect& rect, const Color& leftColor, const Color& rightColor, float radius = 0.0f);
    void fillLinearGradient(const Rect& rect, Point from, Point to, const std::pair<float, Color>* stops,
                            size_t count);
    void fillElevationShadow(const Rect& rect, float radius, const Color& shadowColor, float spread = 10.0f,
                             float offsetY = 3.0f);
    void strokeRect(const Rect& rect, const Color& color, float thickness = 1.0f, float radius = 0.0f);
    void drawLine(float x1, float y1, float x2, float y2, const Color& color, float thickness = 1.5f);
    void drawArc(Point center, float radius, float startDeg, float sweepDeg, const Color& color, float thickness = 1.5f);
    void drawPolyline(const std::pair<float, float>* points, std::size_t count, const Color& color,
                      float thickness = 2.0f);
    void drawSkeleton(const Rect& rect, float radius, double animMs, const Color& base, const Color& shine);

    float measureTextWidth(std::wstring_view text, float fontSize, bool bold = false,
                           TextFont font = TextFont::Interface, bool light = false);
    void pushClip(const Rect& rect);
    void popClip();
    void pushRoundedClip(const Rect& rect, float radius);
    void popRoundedClip();
    void pushOpacityLayer(const Rect& bounds, float opacity);
    void popOpacityLayer();
    void pushFade(const Rect& bounds, float topAlpha, float bottomAlpha);
    void pushFadeAlong(const Rect& bounds, Point from, Point to, float startAlpha, float endAlpha);
    void popFade();
    void pushTranslation(float x, float y);
    void pushScale(float scale, Point center);
    void popTransform();

    bool drawEmbeddedImage(std::wstring_view resourceName, const Rect& rect, float opacity = 1.0f);
    bool drawEmbeddedSvg(std::wstring_view resourceName, const Rect& rect, const Color& color, float opacity = 1.0f);
    bool drawEmbeddedTiledImage(std::wstring_view resourceName, const Rect& rect, float opacity = 1.0f);
    bool drawFileImage(std::wstring_view filePath, const Rect& rect, float opacity = 1.0f);
    bool drawCoverPixels(std::wstring_view cacheKey, const uint8_t* pbgra, int pixelWidth, int pixelHeight, int stride,
                         const Rect& rect, float opacity = 1.0f, float radius = 0.0f);
    bool drawCachedCover(std::wstring_view sourceUrlOrPath, const Rect& rect, float opacity = 1.0f,
                         float radius = 0.0f);
    void fillCircle(float cx, float cy, float radius, const Color& color);
    void strokeCircle(float cx, float cy, float radius, const Color& color, float thickness = 1.0f);

    void drawText(std::wstring_view text, const Rect& rect, float fontSize, const Color& color,
                  TextAlign align = TextAlign::Left, bool bold = false, bool wrap = false,
                  TextFont font = TextFont::Interface, bool light = false);
    void drawTextStyled(std::wstring_view text, const Rect& rect, float fontSize, const Color& color,
                        TextAlign align = TextAlign::Left, int weight = 400, float lineHeight = 0.0f,
                        float tracking = 0.0f, bool wrap = false, TextFont font = TextFont::Interface,
                        float opsz = 0.0f, bool italic = false);
    bool drawKaraokeLine(std::wstring_view text, const Rect& rect, float fontSize, const Color& sungColor,
                         const Color& restColor, float sweepCharProgress, TextAlign align = TextAlign::Center,
                         bool bold = true, bool wrap = true, TextFont font = TextFont::Interface);
    bool drawHighlightedText(std::wstring_view text, const Rect& rect, float fontSize, const Color& baseColor,
                             const Color& highlightColor, const Color& highlightFill,
                             const std::vector<std::pair<uint32_t, uint32_t>>& ranges,
                             TextAlign align = TextAlign::Left, bool bold = false, bool wrap = false,
                             TextFont font = TextFont::Interface);

    void clearSvgCache();
    size_t svgMaskCount() const { return _svgBitmaps.size(); }
    size_t svgMaskBytes() const { return _svgMaskBytes; }

    // Queues a PNG of the next presented frame (captured between EndDraw and Present1).
    bool savePng(const fs::path& file);
    bool captureSucceeded() const { return _captureOk; }

    int width() const { return _width; }
    int height() const { return _height; }
    float dpiScale() const { return _dpiScale; }
    const wchar_t* lastError() const { return _error.c_str(); }

private:
    void clearDeviceCaches();
    void ensureBrush();
    IDWriteTextFormat* textFormat(float fontSize, TextAlign align, int weight, float lineHeight, bool wrap,
                                  TextFont font, float opsz, bool italic = false);
    ID2D1Bitmap1* embeddedBitmap(std::wstring_view resourceName);
    ID2D1Bitmap1* fileBitmap(std::wstring_view filePath);
    ID2D1SvgDocument* embeddedSvgDocument(std::wstring_view resourceName);
    bool drawBitmapFitted(ID2D1Bitmap1* bitmap, const Rect& rect, float opacity, float radius);
    bool writeCapture(IDXGISwapChain1* swapChain, const fs::path& file);

    struct CachedBitmapEntry {
        Microsoft::WRL::ComPtr<ID2D1Bitmap1> bitmap;
        uint64_t lastFrame = 0;
        size_t bytes = 0;
    };

    struct FormatKey {
        int sizeTenths = 0;
        int align = 0;
        int weight = 400;
        int lineHeightTenths = 0;
        int opszTenths = 0;
        int font = 0;
        bool wrap = false;
        bool italic = false;
        bool operator==(const FormatKey&) const = default;
    };

    struct FormatKeyHash {
        size_t operator()(const FormatKey& k) const noexcept {
            size_t h = std::hash<int>{}(k.sizeTenths);
            const auto mix = [&](size_t v) { h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2); };
            mix(static_cast<size_t>(k.align));
            mix(static_cast<size_t>(k.weight));
            mix(static_cast<size_t>(k.lineHeightTenths));
            mix(static_cast<size_t>(k.opszTenths));
            mix(static_cast<size_t>(k.font));
            mix(static_cast<size_t>((k.wrap ? 1 : 0) | (k.italic ? 2 : 0)));
            return h;
        }
    };

    struct WidthCacheKey {
        std::wstring text;
        int sizeTenths = 0;
        int weight = 400;
        int font = 0;
    };

    struct WidthCacheLookup {
        std::wstring_view text;
        int sizeTenths = 0;
        int weight = 400;
        int font = 0;
    };

    struct WidthCacheHash {
        using is_transparent = void;
        static size_t compute(std::wstring_view text, int sizeTenths, int weight, int font) noexcept {
            size_t h = std::hash<std::wstring_view>{}(text);
            const auto mix = [&](size_t v) { h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2); };
            mix(static_cast<size_t>(sizeTenths));
            mix(static_cast<size_t>(weight));
            mix(static_cast<size_t>(font));
            return h;
        }
        size_t operator()(const WidthCacheKey& k) const noexcept {
            return compute(k.text, k.sizeTenths, k.weight, k.font);
        }
        size_t operator()(const WidthCacheLookup& k) const noexcept {
            return compute(k.text, k.sizeTenths, k.weight, k.font);
        }
    };

    struct WidthCacheEq {
        using is_transparent = void;
        static bool equal(std::wstring_view aText, int aSz, int aW, int aF,
                          std::wstring_view bText, int bSz, int bW, int bF) noexcept {
            return aSz == bSz && aW == bW && aF == bF && aText == bText;
        }
        bool operator()(const WidthCacheKey& a, const WidthCacheKey& b) const noexcept {
            return equal(a.text, a.sizeTenths, a.weight, a.font, b.text, b.sizeTenths, b.weight, b.font);
        }
        bool operator()(const WidthCacheKey& a, const WidthCacheLookup& b) const noexcept {
            return equal(a.text, a.sizeTenths, a.weight, a.font, b.text, b.sizeTenths, b.weight, b.font);
        }
        bool operator()(const WidthCacheLookup& a, const WidthCacheKey& b) const noexcept {
            return equal(a.text, a.sizeTenths, a.weight, a.font, b.text, b.sizeTenths, b.weight, b.font);
        }
    };

    WindowTarget _target;
    DeviceHook _deviceHook;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> _d2d;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> _brush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> _highlightBrush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> _shadowWhiteBrush;
    Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> _skeletonStops;
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> _skeletonBrush;
    uint64_t _skeletonColorKey = 0;
    bool _skeletonHasBrush = false;
    Microsoft::WRL::ComPtr<ID2D1BitmapBrush1> _bitmapBrush;
    Microsoft::WRL::ComPtr<ID2D1BitmapBrush1> _tileBrush;
    Microsoft::WRL::ComPtr<ID2D1StrokeStyle> _roundCaps;

    Microsoft::WRL::ComPtr<ID2D1Effect> _shadowEffect;
    Microsoft::WRL::ComPtr<ID2D1Effect> _blurEffect;
    Microsoft::WRL::ComPtr<ID2D1Effect> _satEffect;
    Microsoft::WRL::ComPtr<ID2D1Effect> _scaleEffect;
    Microsoft::WRL::ComPtr<ID2D1Effect> _floodEffect;

    std::unordered_map<FormatKey, Microsoft::WRL::ComPtr<IDWriteTextFormat>, FormatKeyHash> _formats;
    std::unordered_map<WidthCacheKey, float, WidthCacheHash, WidthCacheEq> _widthCache;
    std::unordered_map<uint64_t, Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush>> _gradientBrushes;
    std::unordered_map<std::wstring, Microsoft::WRL::ComPtr<ID2D1BitmapBrush1>> _tiledBrushes;
    std::unordered_map<std::wstring, Microsoft::WRL::ComPtr<ID2D1Bitmap1>> _embeddedBitmaps;
    std::unordered_map<std::wstring, Microsoft::WRL::ComPtr<ID2D1Bitmap1>> _svgBitmaps;
    std::unordered_map<std::wstring, Microsoft::WRL::ComPtr<ID2D1SvgDocument>> _svgDocs;
    std::unordered_map<std::wstring, CachedBitmapEntry> _fileBitmaps;

    size_t _svgMaskBytes = 0;
    size_t _fileBitmapBytes = 0;
    uint64_t _frameSeq = 0;
    std::vector<D2D1_MATRIX_3X2_F> _transformStack;
    uint32_t _opacityLayerDepth = 0;
    std::wstring _interfaceFontOverride;
    bool _interfaceFontFromSystem = false;
    HWND _hwnd = nullptr;
    int _width = 1;
    int _height = 1;
    float _dpiScale = 1.0f;
    bool _inFrame = false;
    bool _captureOk = true;
    std::optional<fs::path> _pendingCapture;
    std::wstring _error;
};

} // namespace ot::gfx
