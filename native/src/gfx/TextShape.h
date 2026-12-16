#pragma once

#include "gfx/Theme.h"

#include <d2d1_3.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

namespace ot::gfx {

// Flattened glyph-outline realization snapped per visual row to physical pixel baselines so
// animated or zoomed display/lyric typography remains crisp without per-frame layout tessellation.
class TextShape {
public:
    TextShape() = default;
    ~TextShape() = default;
    TextShape(const TextShape&) = delete;
    TextShape& operator=(const TextShape&) = delete;

    bool build(IDWriteTextLayout* layout, float pxPerDip, int maxZoom = 2);
    void release();
    bool ready() const;
    int rowsBuilt() const { return _rowsBuilt; }
    float builtPxPerDip() const { return _pxPerDip; }

    void draw(ID2D1DeviceContext* dc, float x, float y, const Color& color,
              ID2D1SolidColorBrush* sharedBrush = nullptr) const;

private:
    struct Impl;
    friend class TextShapeRegistry;
    std::shared_ptr<Impl> _impl;
    float _pxPerDip = 0.0f;
    int _rowsBuilt = 0;
};

class TextShapeRegistry {
public:
    static TextShapeRegistry& get();

    void track(const std::shared_ptr<TextShape::Impl>& entry);
    void releaseAll();
    size_t liveShapes();

private:
    TextShapeRegistry();
    ~TextShapeRegistry();
    std::mutex _mutex;
    std::vector<std::weak_ptr<TextShape::Impl>> _entries;
    uint64_t _hookId = 0;
};

} // namespace ot::gfx
