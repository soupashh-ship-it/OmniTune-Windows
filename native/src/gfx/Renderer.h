// Direct3D 11 + DXGI flip-model swapchain with a Direct2D 1.1 device context bound to the backbuffer, and
// DirectWrite for text. One context per window; drawing is immediate-mode so a page just paints in order.
#pragma once

#include "gfx/EmbeddedFonts.h"
#include "gfx/Theme.h"

#include <d2d1_1.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <filesystem>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ot::gfx {

namespace fs = std::filesystem;

struct Rect {
    float left = 0, top = 0, right = 0, bottom = 0;
    float width() const { return right - left; }
    float height() const { return bottom - top; }
    bool contains(float x, float y) const { return x >= left && x < right && y >= top && y < bottom; }
};

enum class TextAlign { Left, Center, Right };
enum class TextFont { Interface, Monospace, EmbeddedDisplay };

class Renderer {
public:
    bool initialize(HWND hwnd, int width, int height, float dpiScale);
    bool initializeShared(HWND hwnd, int width, int height, float dpiScale, Renderer& sharedFrom);
    void shutdown();
    ID3D11Device* d3dDevice() const { return _device.Get(); }
    ID3D11DeviceContext* d3dContext() const { return _context.Get(); }
    ID2D1DeviceContext* d2dContext() const { return _d2d.Get(); }
    ID2D1Multithread* d2dMultithread() const { return _d2dMultithread.Get(); }
    uint64_t generation() const { return _generation; }
    bool drawBitmapRect(ID2D1Bitmap1* bitmap, const Rect& dest, const Rect& src, bool contain = true,
                        float opacity = 1.0f, float radius = 0.0f);
    void resize(int width, int height);
    void setDpiScale(float scale) { _dpiScale = scale > 0.1f ? scale : 1.0f; }
    // Selects one of the embedded interface families; an empty or unknown name uses the default family.
    void setInterfaceFont(std::wstring_view family);

    bool beginFrame();
    void endFrame(bool vsync = true);

    void fillRect(const Rect& rect, const Color& color, float radius = 0.0f);
    void fillVerticalGradient(const Rect& rect, const Color& topColor, const Color& bottomColor, float radius = 0.0f);
    void fillHorizontalGradient(const Rect& rect, const Color& leftColor, const Color& rightColor, float radius = 0.0f);
    void fillElevationShadow(const Rect& rect, float radius, const Color& shadowColor, float spread = 10.0f,
                             float offsetY = 3.0f);
    void strokeRect(const Rect& rect, const Color& color, float thickness = 1.0f, float radius = 0.0f);
    void drawLine(float x1, float y1, float x2, float y2, const Color& color, float thickness = 1.5f);
    void drawPolyline(const std::pair<float, float>* points, std::size_t count, const Color& color,
                      float thickness = 2.0f);
    float measureTextWidth(std::wstring_view text, float fontSize, bool bold = false,
                           TextFont font = TextFont::Interface, bool light = false);
    void pushClip(const Rect& rect);
    void popClip();
    void pushOpacityLayer(const Rect& bounds, float opacity);
    void popOpacityLayer();
    void pushTranslation(float x, float y);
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
    bool drawKaraokeLine(std::wstring_view text, const Rect& rect, float fontSize, const Color& sungColor,
                         const Color& restColor, float sweepCharProgress, TextAlign align = TextAlign::Center,
                         bool bold = true, bool wrap = true, TextFont font = TextFont::Interface);
    bool drawHighlightedText(std::wstring_view text, const Rect& rect, float fontSize, const Color& baseColor,
                             const Color& highlightColor, const Color& highlightFill,
                             const std::vector<std::pair<uint32_t, uint32_t>>& ranges,
                             TextAlign align = TextAlign::Left, bool bold = false, bool wrap = false,
                             TextFont font = TextFont::Interface);

    // Queues a PNG of the next presented frame (captured before Present: a flip-model backbuffer is rotated by it).
    bool savePng(const fs::path& file);
    bool captureSucceeded() const { return _captureOk; }

    int width() const { return _width; }
    int height() const { return _height; }
    float dpiScale() const { return _dpiScale; }
    const wchar_t* lastError() const { return _error.c_str(); }

private:
    bool createDeviceResources();
    bool createSwapChain(HWND hwnd);
    void releaseTarget();
    IDWriteTextFormat* textFormat(float fontSize, TextAlign align, bool bold, bool wrap, TextFont font,
                                  bool light = false);
    ID2D1Bitmap1* embeddedBitmap(std::wstring_view resourceName);
    ID2D1Bitmap1* fileBitmap(std::wstring_view filePath);
    bool drawBitmapFitted(ID2D1Bitmap1* bitmap, const Rect& rect, float opacity, float radius);

    Microsoft::WRL::ComPtr<ID3D11Device> _device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> _context;
    Microsoft::WRL::ComPtr<IDXGISwapChain1> _swapChain;
    Microsoft::WRL::ComPtr<ID2D1Factory1> _d2dFactory;
    Microsoft::WRL::ComPtr<ID2D1Multithread> _d2dMultithread;
    Microsoft::WRL::ComPtr<ID2D1Device> _d2dDevice;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> _d2d;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> _targetBitmap;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> _brush;
    Microsoft::WRL::ComPtr<IDWriteFactory> _dwrite;
    EmbeddedFonts _embeddedFonts;
    const EmbeddedFonts* _sharedFonts = nullptr;
    Microsoft::WRL::ComPtr<IWICImagingFactory> _wic;
    bool _ownsDevice = true;
    uint64_t _generation = 1;

    std::unordered_map<uint64_t, Microsoft::WRL::ComPtr<IDWriteTextFormat>> _formats;
    std::unordered_map<uint64_t, float> _widthCache;
    std::unordered_map<uint64_t, Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush>> _gradientBrushes;
    std::unordered_map<std::wstring, Microsoft::WRL::ComPtr<ID2D1BitmapBrush1>> _tiledBrushes;
    Microsoft::WRL::ComPtr<ID2D1BitmapBrush1> _bitmapBrush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> _highlightBrush;
    std::unordered_map<std::wstring, Microsoft::WRL::ComPtr<ID2D1Bitmap1>> _embeddedBitmaps;
    std::unordered_map<std::wstring, Microsoft::WRL::ComPtr<ID2D1Bitmap1>> _svgBitmaps;
    std::unordered_map<std::wstring, Microsoft::WRL::ComPtr<ID2D1Bitmap1>> _fileBitmaps;
    std::vector<D2D1_MATRIX_3X2_F> _transformStack;
    uint32_t _opacityLayerDepth = 0;
    std::wstring _interfaceFontOverride;
    HWND _hwnd = nullptr;
    int _width = 0;
    int _height = 0;
    float _dpiScale = 1.0f;
    bool _inFrame = false;
    bool _captureOk = true;
    std::optional<fs::path> _pendingCapture;
    std::wstring _error;
    bool writeCapture(const fs::path& file);
};

} // namespace ot::gfx
