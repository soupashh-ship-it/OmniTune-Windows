#include "gfx/Text.h"

#include "core/Util.h"
#include "gfx/Device.h"

#include <dwrite_3.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>

namespace ot::gfx {

using Microsoft::WRL::ComPtr;

namespace {

ComPtr<IDWriteTextLayout> makeLayout(const std::wstring& text, const TextStyle& style, const TextOptions& options,
                                     float maxWidth, float maxHeight, IDWriteTextFormat** formatOut = nullptr,
                                     ComPtr<IDWriteTextFormat>* formatStore = nullptr) {
    if (text.empty()) return {};
    IDWriteFactory* dw = Device::get().dwriteFactory();
    if (!dw) return {};
    const EmbeddedFonts& fonts = Device::get().fonts();
    const wchar_t* family = fontFallback::interfaceFamily;
    if (fonts.available()) family = style.mono ? fonts.monospaceFamily() : fonts.interfaceFamily();
    else if (style.mono) family = fontFallback::monospaceFamily;
    ComPtr<IDWriteTextFormat> format;
    const float clampedWeight = static_cast<float>(std::clamp(static_cast<int>(std::lround(style.weight)), 100, 900));
    const float clampedOpsz = style.opsz > 0.0f ? style.opsz : std::clamp(style.size, 12.0f, 96.0f);
    ComPtr<IDWriteFactory6> dw6;
    if (SUCCEEDED(dw->QueryInterface(IID_PPV_ARGS(&dw6))) && dw6) {
        const DWRITE_FONT_AXIS_VALUE axes[3] = {
            {DWRITE_FONT_AXIS_TAG_WEIGHT, clampedWeight},
            {DWRITE_FONT_AXIS_TAG_OPTICAL_SIZE, clampedOpsz},
            {DWRITE_FONT_AXIS_TAG_ITALIC, style.italic ? 1.0f : 0.0f},
        };
        ComPtr<IDWriteTextFormat3> f3;
        if (SUCCEEDED(dw6->CreateTextFormat(family, fonts.available() ? fonts.collection() : nullptr,
                                            axes, 3, style.size, L"en-us", &f3)) && f3) {
            format = f3;
        }
    }
    if (!format && (FAILED(dw->CreateTextFormat(family, fonts.available() ? fonts.collection() : nullptr,
                                    static_cast<DWRITE_FONT_WEIGHT>(static_cast<int>(clampedWeight)),
                                    style.italic ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL,
                                    DWRITE_FONT_STRETCH_NORMAL, style.size, L"en-us",
                                    &format)) || !format))
        return {};
    format->SetWordWrapping(options.wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    format->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, style.size * style.lineHeight,
                           style.size * style.lineHeight * 0.8f);
    ComPtr<IDWriteInlineObject> trimmingSign;
    if (options.ellipsis && !options.wrap && SUCCEEDED(dw->CreateEllipsisTrimmingSign(format.Get(), &trimmingSign))) {
        const DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        format->SetTrimming(&trimming, trimmingSign.Get());
    }
    ComPtr<IDWriteTextLayout> layout;
    const float w = std::max(1.f, maxWidth);
    const float h = maxHeight > 0 ? maxHeight : 100000.f;
    if (FAILED(dw->CreateTextLayout(text.data(), static_cast<UINT32>(text.size()), format.Get(), w, h, &layout)) ||
        !layout)
        return {};
    if (std::fabs(style.tracking) > 0.001f) {
        ComPtr<IDWriteTextLayout1> layout1;
        if (SUCCEEDED(layout.As(&layout1)) && layout1) {
            const float spacing = style.tracking * style.size * 0.5f;
            layout1->SetCharacterSpacing(spacing, spacing, 0.0f, {0u, static_cast<UINT32>(text.size())});
        }
    }
    if (formatOut) {
        if (formatStore) *formatStore = format;
        *formatOut = format.Get();
    }
    return layout;
}

} // namespace

Text::Text(std::wstring text, TextStyle style) : _text(std::move(text)), _style(style) {}

void Text::setText(std::string_view utf8) { _text = ot::core::toWide(utf8); }

Size Text::measure(float maxWidth, float maxHeight) const {
    if (_text.empty()) return {0, 0};
    if (auto layout = makeLayout(_text, _style, _options, maxWidth, maxHeight)) {
        DWRITE_TEXT_METRICS m{};
        if (SUCCEEDED(layout->GetMetrics(&m))) return {m.width, m.height};
    }
    const float approx = static_cast<float>(_text.size()) * _style.size * (0.55f + _style.tracking);
    const int lines = _options.wrap && maxWidth > 0 ? std::max(1, static_cast<int>(std::ceil(approx / maxWidth))) : 1;
    return {std::min(approx, maxWidth > 0 ? maxWidth : approx), lines * _style.size * _style.lineHeight};
}

uint32_t Text::hitTest(float x, float y, bool* trailing) const {
    if (trailing) *trailing = false;
    if (_text.empty()) return 0;
    if (auto layout = makeLayout(_text, _style, _options, 100000.f, 0)) {
        BOOL isTrailing = FALSE, isInside = FALSE;
        DWRITE_HIT_TEST_METRICS m{};
        if (SUCCEEDED(layout->HitTestPoint(x, y, &isTrailing, &isInside, &m))) {
            if (trailing) *trailing = isTrailing != FALSE;
            return m.textPosition + (isTrailing ? m.length : 0);
        }
    }
    const float advance = std::max(1.f, _style.size * (0.55f + _style.tracking));
    return static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(x / advance)), 0,
                                            static_cast<int>(_text.size())));
}

float Text::caretX(size_t position) const {
    if (_text.empty()) return 0;
    position = std::min(position, _text.size());
    if (auto layout = makeLayout(_text, _style, _options, 100000.f, 0)) {
        FLOAT x = 0, y = 0;
        DWRITE_HIT_TEST_METRICS m{};
        if (SUCCEEDED(layout->HitTestTextPosition(static_cast<UINT32>(position), FALSE, &x, &y, &m))) return x;
    }
    return static_cast<float>(position) * _style.size * 0.55f;
}

std::vector<TextRangeRect> Text::rangeRects(size_t start, size_t length) const {
    std::vector<TextRangeRect> out;
    if (_text.empty() || length == 0 || start >= _text.size()) return out;
    length = std::min(length, _text.size() - start);
    if (auto layout = makeLayout(_text, _style, _options, 100000.f, 0)) {
        UINT32 count = 0;
        layout->HitTestTextRange(static_cast<UINT32>(start), static_cast<UINT32>(length), 0, 0, nullptr, 0, &count);
        if (count > 0) {
            out.resize(count);
            std::vector<DWRITE_HIT_TEST_METRICS> metrics(count);
            UINT32 actual = 0;
            if (SUCCEEDED(layout->HitTestTextRange(static_cast<UINT32>(start), static_cast<UINT32>(length), 0, 0,
                                                   metrics.data(), count, &actual))) {
                out.resize(actual);
                for (UINT32 i = 0; i < actual; ++i) {
                    out[i] = {metrics[i].left, metrics[i].top, metrics[i].width, metrics[i].height};
                }
                return out;
            }
        }
    }
    const float advance = _style.size * (0.55f + _style.tracking);
    out.push_back({static_cast<float>(start) * advance, 0, static_cast<float>(length) * advance,
                   _style.size * _style.lineHeight});
    return out;
}

} // namespace ot::gfx
