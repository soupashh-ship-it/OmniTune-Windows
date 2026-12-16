#include "app/CoverBackdrop.h"

#include "gfx/CoverImageCache.h"
#include "gfx/Window.h"
#include "ui/Micro.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <random>
#include <thread>

namespace ot::app {

namespace {

constexpr float kDipPerTexel = 10.0f;
constexpr double kFadeMs = 1200.0;
constexpr double kFadeStepMs = 30.0;

struct LastPalette {
    std::wstring url;
    cover::Palette palette;
};

LastPalette& lastPalette() {
    static LastPalette g_last;
    return g_last;
}

uint64_t hashTheme(const gfx::Theme& t) {
    auto mixColor = [](uint64_t h, const gfx::Color& c) {
        const auto add = [&](float v) {
            const uint32_t q = static_cast<uint32_t>(std::clamp(std::lround(v * 1000.0f), 0l, 1000l));
            h ^= q + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
        };
        add(c.r);
        add(c.g);
        add(c.b);
        return h;
    };
    uint64_t h = t.light ? 0x517cc1b727220a95ull : 0x100000001b3ull;
    h = mixColor(h, t.bgBase);
    h = mixColor(h, t.fgPrimary);
    h = mixColor(h, t.fgSecondary);
    h = mixColor(h, t.fgTertiary);
    h = mixColor(h, t.accent);
    return h;
}

cover::Fitted groundOf(const gfx::Theme& t) {
    const cover::Palette flat{{t.bgBase, t.bgBase, t.bgBase, t.bgBase, t.bgBase}, 1};
    return cover::fit(flat, cover::textBand(t.fgPrimary, t.fgSecondary, t.bgBase), t.bgBase);
}

Microsoft::WRL::ComPtr<ID2D1Bitmap1> createBitmapFromMemory(const uint8_t* bgra, int w, int h, int stride) {
    ID2D1DeviceContext* dc = gfx::Device::get().resourceContext();
    if (!dc || !bgra || w <= 0 || h <= 0) return nullptr;
    D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> bmp;
    if (FAILED(dc->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(w), static_cast<UINT32>(h)), bgra,
                                static_cast<UINT32>(stride), &props, &bmp))) {
        return nullptr;
    }
    return bmp;
}

} // namespace

CoverBackdrop::CoverBackdrop() {
    _deviceHook.attach([this] {
        _field.Reset();
        _grainTile.Reset();
    });
}

CoverBackdrop::~CoverBackdrop() { release(); }

void CoverBackdrop::cancelPending() {
    if (_pending) {
        std::lock_guard lock(_pending->mutex);
        _pending->cancelled = true;
        _pending->hwnd = nullptr;
    }
    if (_worker.joinable()) _worker.join();
    _pending.reset();
}

bool CoverBackdrop::animationsAllowed() { return ui::motion::micro(); }

void CoverBackdrop::setPalette(const cover::Palette& p, const gfx::Theme& theme) {
    _from = cover::mix(_from, _to, _mix.value());
    _toRaw = p;
    _hasPalette = true;
    _to = cover::fit(p, _band, theme.bgBase);
    _mix.snap(0.0f);
    _mix.to(1.0f, !ui::motion::micro() ? 0.0 : kFadeMs, ui::Ease::Standard);
    _dirty = true;
}

void CoverBackdrop::refit(const gfx::Theme& theme) {
    _to = _hasPalette ? cover::fit(_toRaw, _band, theme.bgBase) : groundOf(theme);
    _from = _to;
    _mix.snap(1.0f);
    _dirty = true;
}

void CoverBackdrop::ensureGrain() {
    const uint64_t gen = gfx::Device::get().generation();
    if (_grainTile && _grainGen == gen) return;
    _grainTile.Reset();
    constexpr int kTile = 64;
    std::vector<uint32_t> px(kTile * kTile);
    std::mt19937 rng(0x5EED);
    std::uniform_real_distribution<float> u(0.0f, 1.0f);
    for (auto& p : px) {
        const bool light = u(rng) < 0.5f;
        const float a = u(rng) * (light ? 0.022f : 0.034f);
        const uint32_t alpha = static_cast<uint32_t>(std::lround(a * 255.0f));
        const uint32_t v = light ? alpha : 0;
        p = (alpha << 24) | (v << 16) | (v << 8) | v;
    }
    _grainTile = createBitmapFromMemory(reinterpret_cast<const uint8_t*>(px.data()), kTile, kTile, kTile * 4);
    if (_grainTile) _grainGen = gen;
}

void CoverBackdrop::pollPending(const gfx::Theme& theme) {
    if (!_pending) return;
    bool done = false;
    cover::Palette pal;
    {
        std::lock_guard lock(_pending->mutex);
        if (_pending->ready) {
            done = true;
            pal = _pending->palette;
        }
    }
    if (!done) return;
    if (_pending->token == _token && _pending->source == _url) {
        lastPalette() = {_url, pal};
        setPalette(pal, theme);
    }
    _pending.reset();
}

double CoverBackdrop::paint(gfx::Renderer& r, gfx::Window* owner, const gfx::Rect& rect,
                            const std::wstring& artworkSource, bool drift, bool grain, const gfx::Theme& theme) {
    if (rect.empty()) return 0.0;

    const uint64_t sig = hashTheme(theme);
    if (sig != _themeSig) {
        _themeSig = sig;
        _band = cover::textBand(theme.fgPrimary, theme.fgSecondary, theme.bgBase);
        _label = cover::readable(theme.fgTertiary, theme.fgPrimary, _band, 3.0f);
        refit(theme);
    }

    if (artworkSource != _url || (artworkSource.empty() && !_hasPalette)) {
        _url = artworkSource;
        ++_token;
        _requested = false;
        cancelPending();
        if (_url.empty()) {
            setPalette(cover::paletteFrom(theme.accent), theme);
        } else if (_url == lastPalette().url) {
            setPalette(lastPalette().palette, theme);
            _from = _to;
            _mix.snap(1.0f);
            _requested = true;
        }
    }

    pollPending(theme);

    if (!_url.empty() && !_requested) {
        if (auto decoded = gfx::CoverImageCache::get().request(_url, 128)) {
            cancelPending();
            _requested = true;
            auto pending = std::make_shared<PendingResult>();
            pending->source = _url;
            pending->token = _token;
            pending->hwnd = owner ? owner->hwnd() : nullptr;
            _pending = pending;
            try {
                _worker = std::thread([decoded, pending]() {
                    cover::Palette pal =
                        cover::extractPalette(decoded->pbgra.data(), decoded->width, decoded->height, decoded->stride);
                    HWND wakeHwnd = nullptr;
                    {
                        std::lock_guard lock(pending->mutex);
                        if (pending->cancelled) return;
                        pending->palette = pal;
                        pending->ready = true;
                        wakeHwnd = pending->hwnd;
                    }
                    if (wakeHwnd && IsWindow(wakeHwnd)) InvalidateRect(wakeHwnd, nullptr, FALSE);
                });
            } catch (...) {
                _pending.reset();
                _requested = false;
            }
        }
    }

    const double now = ui::frame::now();
    const bool drifting = drift && animationsAllowed();
    if (drifting && _lastPaint > 0.0) {
        _driftT += std::clamp(now - _lastPaint, 0.0, 150.0) / 1000.0;
    }
    _lastPaint = now;
    const bool fading = _mix.running();

    const int tw = std::clamp(static_cast<int>(std::ceil(rect.width() / kDipPerTexel)) + 1, 8, 400);
    const int th = std::clamp(static_cast<int>(std::ceil(rect.height() / kDipPerTexel)) + 1, 8, 300);
    const uint64_t devGen = gfx::Device::get().generation();
    const bool resized = tw != _texW || th != _texH || !_field || _fieldGen != devGen;
    if (resized || _dirty || (fading && now - _lastRender >= kFadeStepMs) ||
        (drifting && now - _lastRender >= kDriftStepMs - 4.0)) {
        const auto t0 = std::chrono::steady_clock::now();
        if (tw != _texW || th != _texH) {
            _texW = tw;
            _texH = th;
            _texels.assign(static_cast<size_t>(tw) * static_cast<size_t>(th), 0);
        }
        cover::renderField(_texels.data(), _texW, _texH, cover::mix(_from, _to, _mix.value()), _driftT);
        const auto* texels = reinterpret_cast<const uint8_t*>(_texels.data());
        if (resized || !_field) {
            _field = createBitmapFromMemory(texels, _texW, _texH, _texW * 4);
            _fieldGen = devGen;
        } else {
            const D2D1_RECT_U dst = D2D1::RectU(0, 0, static_cast<UINT32>(_texW), static_cast<UINT32>(_texH));
            if (FAILED(_field->CopyFromMemory(&dst, texels, static_cast<UINT32>(_texW * 4)))) {
                _field = createBitmapFromMemory(texels, _texW, _texH, _texW * 4);
                _fieldGen = devGen;
            }
        }
        _lastRender = now;
        _dirty = false;
        ++_stats.renders;
        _stats.renderMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        _stats.texelsW = _texW;
        _stats.texelsH = _texH;
    }

    const double next = drifting ? std::max(1.0, kDriftStepMs - (now - _lastRender)) : (fading ? kFadeStepMs : 0.0);
    if (grain) ensureGrain();
    if (_field) {
        const auto sz = _field->GetSize();
        const gfx::Rect src{0.5f, 0.5f, sz.width - 0.5f, sz.height - 0.5f};
        r.drawBitmapStretch(_field.Get(), rect, src, 1.0f);
    } else {
        r.fillRect(rect, theme.bgBase);
    }
    if (grain && _grainTile) r.fillTiledBitmap(_grainTile.Get(), rect, 1.0f);
    if (next > 0.0 && owner) owner->invalidateAfter(next);
    return next;
}

void CoverBackdrop::release() {
    ++_token;
    cancelPending();
    _field.Reset();
    _grainTile.Reset();
    _texels.clear();
    _texels.shrink_to_fit();
    _texW = _texH = 0;
    _url.clear();
    _requested = false;
    _hasPalette = false;
    _themeSig = 0;
    _lastPaint = 0.0;
    _lastRender = -1e9;
    _dirty = true;
}

CoverBackdrop::Stats CoverBackdrop::takeStats() {
    Stats s = _stats;
    _stats = {};
    _stats.texelsW = _texW;
    _stats.texelsH = _texH;
    return s;
}

} // namespace ot::app
