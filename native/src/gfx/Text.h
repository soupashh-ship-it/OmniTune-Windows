#pragma once
// Text style, type presets and a measured text object (the subset of the widget toolkit's text layer).
#include "gfx/Renderer.h"
#include "gfx/Theme.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace ot::gfx {

enum class VAlign { Top, Center, Bottom };

struct TextStyle {
    float size = 14;
    float weight = 400;
    float lineHeight = 1.3f;
    float tracking = 0;
    bool mono = false;
    bool uppercase = false;
    float opsz = 0;
    bool italic = false;

    TextStyle withWeight(float w) const { TextStyle s = *this; s.weight = w; return s; }
    TextStyle withSize(float px) const { TextStyle s = *this; s.size = px; return s; }
    TextStyle withItalic(bool on = true) const { TextStyle s = *this; s.italic = on; return s; }
    bool operator==(const TextStyle&) const = default;
};

namespace type {
inline constexpr TextStyle hero{96, 800, 0.92f, -0.045f, false, false, 96};
inline constexpr TextStyle displayXL{88, 800, 0.90f, -0.05f, false, false, 96};
inline constexpr TextStyle displayL{64, 800, 1.0f, -0.04f, false, false, 96};
inline constexpr TextStyle displayM{56, 800, 1.0f, -0.04f, false, false, 96};
inline constexpr TextStyle displayS{36, 800, 1.0f, -0.04f};
inline constexpr TextStyle headline{28, 300, 1.1f, -0.02f};
inline constexpr TextStyle title{22, 700, 1.2f, -0.02f};
inline constexpr TextStyle sectionTitle{18, 700, 1.2f, -0.02f};
inline constexpr TextStyle bodyL{15, 400, 1.5f, 0};
inline constexpr TextStyle body{14, 600, 1.3f, 0};
inline constexpr TextStyle bodyRegular{14, 400, 1.3f, 0};
inline constexpr TextStyle secondary{13, 400, 1.3f, 0};
inline constexpr TextStyle caption{12, 400, 1.3f, 0};
inline constexpr TextStyle tiny{11, 400, 1.3f, 0};
inline constexpr TextStyle monoLabel{10, 500, 1.3f, 0.14f, true, true};
inline constexpr TextStyle monoMeta{11, 400, 1.3f, 0.06f, true};
inline constexpr TextStyle monoDuration{12, 400, 1.0f, 0.04f, true};
inline constexpr TextStyle monoBadge{9, 700, 1.0f, 0.10f, true, true};
} // namespace type

struct TextOptions {
    bool wrap = false;
    bool ellipsis = true;
    int maxLines = 0;
    TextAlign align = TextAlign::Left;
};

struct Size {
    float w = 0, h = 0;
};

struct TextRangeRect {
    float left = 0, top = 0, width = 0, height = 0;
};

class Text {
public:
    Text() = default;
    Text(std::wstring text, TextStyle style = {});
    void setText(std::wstring text) { _text = std::move(text); }
    void setText(std::string_view utf8);
    void setStyle(const TextStyle& style) { _style = style; }
    void setOptions(const TextOptions& opts) { _options = opts; }
    const std::wstring& text() const { return _text; }
    const TextStyle& style() const { return _style; }
    const TextOptions& options() const { return _options; }
    bool empty() const { return _text.empty(); }
    Size measure(float maxWidth = 100000.f, float maxHeight = 0) const;
    // DirectWrite hit testing over the single-line text (x, y relative to the layout's top-left).
    uint32_t hitTest(float x, float y, bool* trailing = nullptr) const;
    float caretX(size_t position) const;
    std::vector<TextRangeRect> rangeRects(size_t start, size_t length) const;

private:
    std::wstring _text;
    TextStyle _style;
    TextOptions _options;
};

} // namespace ot::gfx
