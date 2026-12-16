#pragma once

#include "app/CoverGradient.h"
#include "gfx/Device.h"
#include "gfx/Renderer.h"
#include "ui/Anim.h"

#include <wrl/client.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace ot::gfx {
class Window;
}

namespace ot::app {

class CoverBackdrop {
public:
    CoverBackdrop();
    ~CoverBackdrop();

    double paint(gfx::Renderer& r, gfx::Window* owner, const gfx::Rect& rect, const std::wstring& artworkSource,
                 bool drift, bool grain, const gfx::Theme& theme);
    void release();

    const cover::Band& band() const { return _band; }
    gfx::Color labelColor() const { return _label; }
    const cover::Palette* palette() const { return _hasPalette ? &_toRaw : nullptr; }

    static bool animationsAllowed();
    static constexpr double kDriftStepMs = 1000.0 / 12.0;

    struct Stats {
        int renders = 0;
        double renderMs = 0.0;
        int texelsW = 0;
        int texelsH = 0;
    };

    Stats takeStats();

private:
    struct PendingResult {
        std::wstring source;
        uint64_t token = 0;
        HWND hwnd = nullptr;
        std::mutex mutex;
        bool cancelled = false;
        bool ready = false;
        cover::Palette palette;
    };

    void cancelPending();
    void setPalette(const cover::Palette& p, const gfx::Theme& theme);
    void refit(const gfx::Theme& theme);
    void ensureGrain();
    void pollPending(const gfx::Theme& theme);

    std::wstring _url;
    uint64_t _token = 0;
    bool _requested = false;
    bool _hasPalette = false;
    cover::Palette _toRaw{};
    cover::Fitted _from{};
    cover::Fitted _to{};
    ui::Anim _mix{1.0f};
    cover::Band _band{};
    gfx::Color _label{};
    uint64_t _themeSig = 0;

    std::vector<uint32_t> _texels;
    int _texW = 0;
    int _texH = 0;
    double _driftT = 0.0;
    double _lastPaint = 0.0;
    double _lastRender = -1e9;
    bool _dirty = true;
    Stats _stats{};

    Microsoft::WRL::ComPtr<ID2D1Bitmap1> _field;
    uint64_t _fieldGen = 0;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> _grainTile;
    uint64_t _grainGen = 0;
    gfx::DeviceHook _deviceHook;
    std::shared_ptr<PendingResult> _pending;
    std::thread _worker;
};

} // namespace ot::app
