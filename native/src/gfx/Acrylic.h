#pragma once

#include "gfx/Renderer.h"

#include <d2d1_1.h>
#include <wrl/client.h>

#include <cstdint>

namespace ot::gfx {

// Captures and blurs underlying swapchain content at half resolution for elevated panels/overlays,
// matching ShadeTube's Windows Direct2D Acrylic pipeline (GaussianBlur + luminance-pull ColorMatrix + 1:1 noise).
class Acrylic {
public:
    static constexpr float kMarginDip = 40.0f;
    static constexpr float kBlurDip = 40.0f;
    static constexpr double kSettleMs = 150.0;
    static constexpr double kMaxStaleMs = 1000.0;
    static constexpr float kNoiseMax = 0.05f;

    Acrylic();
    ~Acrylic();
    Acrylic(const Acrylic&) = delete;
    Acrylic& operator=(const Acrylic&) = delete;

    void capture(Renderer& renderer, const Rect& area, const Color& surface, uint64_t themeGen,
                 uint64_t contentGen, double nowMs, bool allowed, bool lightTheme);
    void paint(Renderer& renderer, const Rect& rect, float radius, const Color& bgBase,
               const Color& surface, bool lightTheme) const;
    void release();

    bool ready() const { return _bitmap != nullptr && _brush != nullptr; }
    size_t bytes() const { return _bytes; }
    static int captureCount();
    static size_t liveBytes();

private:
    bool needsCapture(const Rect& area, const Color& surface, float scale, uint64_t themeGen,
                      uint64_t contentGen, double nowMs, float targetW, float targetH) const;

    Microsoft::WRL::ComPtr<ID2D1Bitmap1> _bitmap;
    Microsoft::WRL::ComPtr<ID2D1BitmapBrush1> _brush;
    Microsoft::WRL::ComPtr<ID2D1BitmapBrush1> _noiseBrush;
    Rect _area{};
    Color _surface{};
    float _scale = 1.0f;
    uint64_t _deviceGen = 0;
    uint64_t _themeGen = 0;
    uint64_t _contentGen = 0;
    uint64_t _seenGen = 0;
    double _capturedAtMs = 0.0;
    size_t _bytes = 0;
    uint64_t _hookId = 0;
};

} // namespace ot::gfx
