#include "core/ShareCard.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>

#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <windows.h>

namespace ot::core {
namespace {

using Microsoft::WRL::ComPtr;

D2D1_COLOR_F colorFromRgb(uint32_t rgb, float alpha = 1.0f) {
    const float r = static_cast<float>((rgb >> 16) & 0xFF) / 255.0f;
    const float g = static_cast<float>((rgb >> 8) & 0xFF) / 255.0f;
    const float b = static_cast<float>(rgb & 0xFF) / 255.0f;
    return D2D1::ColorF(r, g, b, alpha);
}

uint32_t darkenRgb(uint32_t rgb, float factor) {
    const auto scale = [factor](uint32_t c) {
        return static_cast<uint32_t>((std::clamp)(static_cast<int>(std::lround(static_cast<float>(c) * factor)), 0, 255));
    };
    const uint32_t r = scale((rgb >> 16) & 0xFF);
    const uint32_t g = scale((rgb >> 8) & 0xFF);
    const uint32_t b = scale(rgb & 0xFF);
    return (r << 16) | (g << 8) | b;
}

float relativeLuminance(uint32_t rgb) {
    const float r = static_cast<float>((rgb >> 16) & 0xFF) / 255.0f;
    const float g = static_cast<float>((rgb >> 8) & 0xFF) / 255.0f;
    const float b = static_cast<float>(rgb & 0xFF) / 255.0f;
    return 0.2126f * r + 0.7152f * g + 0.0722f * b;
}

struct ScopedComInit {
    HRESULT hr = E_FAIL;
    ScopedComInit() { hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED); }
    ~ScopedComInit() {
        if (SUCCEEDED(hr)) CoUninitialize();
    }
};

} // namespace

std::pair<int, int> shareCardPixelSize(ShareCardRatio ratio) {
    const int shortEdge = static_cast<int>(kShareCardShortEdgeUnits * kShareCardExportScale); // 1080
    switch (ratio) {
        case ShareCardRatio::Square: return {shortEdge, shortEdge};             // 1080 x 1080
        case ShareCardRatio::Story: return {shortEdge, shortEdge * 16 / 9};     // 1080 x 1920
        case ShareCardRatio::Wide: return {shortEdge * 16 / 9, shortEdge};      // 1920 x 1080
    }
    return {shortEdge, shortEdge};
}

ShareCardInk resolveShareCardInk(ShareCardStyle style, uint32_t accentRgb) {
    ShareCardInk ink;
    ink.accentRgb = accentRgb ? accentRgb : 0xE8E8EB;
    switch (style) {
        case ShareCardStyle::Dark:
            ink.bgRgb = 0x0D0D10;
            ink.cardRgb = 0x14151A;
            ink.primaryTextRgb = 0xF2F3F6;
            ink.secondaryTextRgb = 0xA7ABB6;
            break;
        case ShareCardStyle::Light:
            ink.bgRgb = 0xF3F4F6;
            ink.cardRgb = 0xFFFFFF;
            ink.primaryTextRgb = 0x14110E;
            ink.secondaryTextRgb = 0x575049;
            break;
        case ShareCardStyle::Blurred:
            ink.bgRgb = darkenRgb(ink.accentRgb, 0.28f);
            ink.cardRgb = darkenRgb(ink.accentRgb, 0.20f);
            ink.primaryTextRgb = 0xFFFFFF;
            ink.secondaryTextRgb = 0xE2DFD7;
            break;
        case ShareCardStyle::Gradient:
        default: {
            ink.bgRgb = darkenRgb(ink.accentRgb, 0.42f);
            ink.cardRgb = darkenRgb(ink.accentRgb, 0.26f);
            const bool brightBg = relativeLuminance(ink.bgRgb) > 0.58f;
            ink.primaryTextRgb = brightBg ? 0x141619 : 0xFAF8F4;
            ink.secondaryTextRgb = brightBg ? 0x3D4047 : 0xDFDCD3;
            break;
        }
    }
    return ink;
}

std::vector<std::wstring> clampShareLyricLines(std::span<const std::wstring> allLines,
                                               std::size_t startIndex,
                                               std::size_t count) {
    std::vector<std::wstring> out;
    if (allLines.empty() || startIndex >= allLines.size()) return out;
    const std::size_t clampedCount = (std::clamp<std::size_t>)(count, 1, kMaxShareLyricLines);
    for (std::size_t i = startIndex; i < allLines.size() && out.size() < clampedCount; ++i) {
        if (!allLines[i].empty()) out.push_back(allLines[i]);
    }
    return out;
}

bool renderShareCardBgra(const ShareCardSpec& spec,
                         std::vector<uint8_t>& outBgra,
                         int& outWidth,
                         int& outHeight,
                         std::string* error) {
    ScopedComInit com;
    const auto [w, h] = shareCardPixelSize(spec.ratio);
    outWidth = w;
    outHeight = h;

    ComPtr<IWICImagingFactory> wic;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
    if (FAILED(hr)) {
        if (error) *error = "WIC factory unavailable";
        return false;
    }

    ComPtr<IWICBitmap> wicBitmap;
    hr = wic->CreateBitmap(static_cast<UINT>(w), static_cast<UINT>(h), GUID_WICPixelFormat32bppPBGRA,
                           WICBitmapCacheOnDemand, &wicBitmap);
    if (FAILED(hr)) {
        if (error) *error = "Failed to allocate WIC bitmap";
        return false;
    }

    ComPtr<ID2D1Factory> d2dFactory;
    hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2dFactory.GetAddressOf());
    if (FAILED(hr)) {
        if (error) *error = "D2D1 factory unavailable";
        return false;
    }

    D2D1_RENDER_TARGET_PROPERTIES rtProps = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    ComPtr<ID2D1RenderTarget> rt;
    hr = d2dFactory->CreateWicBitmapRenderTarget(wicBitmap.Get(), rtProps, &rt);
    if (FAILED(hr)) {
        if (error) *error = "Failed to create WIC D2D render target";
        return false;
    }

    ComPtr<IDWriteFactory> dwrite;
    hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                             reinterpret_cast<IUnknown**>(dwrite.GetAddressOf()));
    if (FAILED(hr)) {
        if (error) *error = "DirectWrite factory unavailable";
        return false;
    }

    const ShareCardInk ink = resolveShareCardInk(spec.style, spec.accentRgb);
    const float fw = static_cast<float>(w);
    const float fh = static_cast<float>(h);
    const float pad = (std::min)(fw, fh) * 0.085f;

    rt->BeginDraw();
    rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

    // 1. Background fill (solid or gradient)
    if (spec.style == ShareCardStyle::Gradient || spec.style == ShareCardStyle::Blurred) {
        D2D1_GRADIENT_STOP stops[2] = {};
        stops[0].position = 0.0f;
        stops[0].color = colorFromRgb(ink.accentRgb, spec.style == ShareCardStyle::Blurred ? 0.55f : 0.85f);
        stops[1].position = 1.0f;
        stops[1].color = colorFromRgb(ink.bgRgb, 1.0f);
        ComPtr<ID2D1GradientStopCollection> stopCol;
        ComPtr<ID2D1LinearGradientBrush> gradBrush;
        if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 2, &stopCol)) &&
            SUCCEEDED(rt->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(0.0f, 0.0f), D2D1::Point2F(fw, fh)),
                stopCol.Get(), &gradBrush))) {
            rt->Clear(colorFromRgb(ink.bgRgb));
            rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, fw, fh), gradBrush.Get());
        } else {
            rt->Clear(colorFromRgb(ink.bgRgb));
        }
    } else {
        rt->Clear(colorFromRgb(ink.bgRgb));
    }

    // 2. Inner card plate with hairline border
    const D2D1_ROUNDED_RECT cardRect = D2D1::RoundedRect(
        D2D1::RectF(pad, pad, fw - pad, fh - pad), 36.0f, 36.0f);
    ComPtr<ID2D1SolidColorBrush> cardBrush;
    ComPtr<ID2D1SolidColorBrush> borderBrush;
    ComPtr<ID2D1SolidColorBrush> textBrush;
    ComPtr<ID2D1SolidColorBrush> subBrush;
    ComPtr<ID2D1SolidColorBrush> accentBrush;
    rt->CreateSolidColorBrush(colorFromRgb(ink.cardRgb, spec.style == ShareCardStyle::Light ? 0.96f : 0.82f), &cardBrush);
    rt->CreateSolidColorBrush(colorFromRgb(ink.primaryTextRgb, 0.14f), &borderBrush);
    rt->CreateSolidColorBrush(colorFromRgb(ink.primaryTextRgb, 1.0f), &textBrush);
    rt->CreateSolidColorBrush(colorFromRgb(ink.secondaryTextRgb, 0.92f), &subBrush);
    rt->CreateSolidColorBrush(colorFromRgb(ink.accentRgb, 1.0f), &accentBrush);

    if (cardBrush) rt->FillRoundedRectangle(cardRect, cardBrush.Get());
    if (borderBrush) rt->DrawRoundedRectangle(cardRect, borderBrush.Get(), 2.0f);

    const float innerLeft = pad + 56.0f;
    const float innerRight = fw - pad - 56.0f;
    const float innerTop = pad + 56.0f;
    const float innerBottom = fh - pad - 56.0f;
    const float innerW = innerRight - innerLeft;

    // 3. Header: Cover thumbnail (or accent monogram square) + Track Title + Artist
    const float thumbSize = 112.0f;
    const D2D1_ROUNDED_RECT thumbRect = D2D1::RoundedRect(
        D2D1::RectF(innerLeft, innerTop, innerLeft + thumbSize, innerTop + thumbSize), 18.0f, 18.0f);
    if (accentBrush) rt->FillRoundedRectangle(thumbRect, accentBrush.Get());

    // Optional cover image from disk
    if (!spec.coverPath.empty() && std::filesystem::exists(spec.coverPath)) {
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICFormatConverter> converter;
        ComPtr<ID2D1Bitmap> d2dCover;
        if (SUCCEEDED(wic->CreateDecoderFromFilename(spec.coverPath.c_str(), nullptr, GENERIC_READ,
                                                     WICDecodeMetadataCacheOnLoad, &decoder)) &&
            SUCCEEDED(decoder->GetFrame(0, &frame)) &&
            SUCCEEDED(wic->CreateFormatConverter(&converter)) &&
            SUCCEEDED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                            nullptr, 0.0f, WICBitmapPaletteTypeCustom)) &&
            SUCCEEDED(rt->CreateBitmapFromWicBitmap(converter.Get(), nullptr, &d2dCover))) {
            rt->DrawBitmap(d2dCover.Get(), thumbRect.rect, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }
    }

    ComPtr<IDWriteTextFormat> titleFmt;
    ComPtr<IDWriteTextFormat> artistFmt;
    ComPtr<IDWriteTextFormat> lyricFmt;
    ComPtr<IDWriteTextFormat> brandFmt;
    dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL,
                             DWRITE_FONT_STRETCH_NORMAL, 40.0f, L"en-US", &titleFmt);
    dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
                             DWRITE_FONT_STRETCH_NORMAL, 28.0f, L"en-US", &artistFmt);
    const float lyricSize = spec.lyricLines.size() <= 2 ? 58.0f : (spec.lyricLines.size() <= 4 ? 46.0f : 38.0f);
    dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL,
                             DWRITE_FONT_STRETCH_NORMAL, lyricSize, L"en-US", &lyricFmt);
    dwrite->CreateTextFormat(L"Consolas", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
                             DWRITE_FONT_STRETCH_NORMAL, 22.0f, L"en-US", &brandFmt);

    const std::wstring titleText = spec.title.empty() ? L"Untitled Track" : spec.title;
    const std::wstring artistText = spec.artist.empty() ? L"Unknown Artist" : spec.artist;

    if (titleFmt && textBrush) {
        rt->DrawTextW(titleText.c_str(), static_cast<UINT32>(titleText.size()), titleFmt.Get(),
                      D2D1::RectF(innerLeft + thumbSize + 28.0f, innerTop + 8.0f, innerRight, innerTop + 62.0f),
                      textBrush.Get());
    }
    if (artistFmt && subBrush) {
        std::wstring meta = artistText;
        if (!spec.album.empty()) meta += L"  \u2022  " + spec.album;
        rt->DrawTextW(meta.c_str(), static_cast<UINT32>(meta.size()), artistFmt.Get(),
                      D2D1::RectF(innerLeft + thumbSize + 28.0f, innerTop + 64.0f, innerRight, innerTop + 112.0f),
                      subBrush.Get());
    }

    // 4. Center body: Lyrics quote lines (or Track Share Card tagline)
    if (lyricFmt && textBrush) {
        lyricFmt->SetTextAlignment(spec.centered ? DWRITE_TEXT_ALIGNMENT_CENTER : DWRITE_TEXT_ALIGNMENT_LEADING);
        lyricFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        std::wstring body;
        if (!spec.lyricLines.empty()) {
            const std::size_t n = (std::min)(spec.lyricLines.size(), kMaxShareLyricLines);
            for (std::size_t i = 0; i < n; ++i) {
                if (i > 0) body += L"\n";
                body += spec.lyricLines[i];
            }
        } else {
            body = L"\u201C" + titleText + L"\u201D\n" + artistText;
        }
        rt->DrawTextW(body.c_str(), static_cast<UINT32>(body.size()), lyricFmt.Get(),
                      D2D1::RectF(innerLeft, innerTop + thumbSize + 40.0f, innerLeft + innerW, innerBottom - 70.0f),
                      textBrush.Get());
    }

    // 5. Footer: OmniTune badge
    if (brandFmt && subBrush) {
        const std::wstring badge = L"OMNITUNE  \u2022  NOW PLAYING";
        rt->DrawTextW(badge.c_str(), static_cast<UINT32>(badge.size()), brandFmt.Get(),
                      D2D1::RectF(innerLeft, innerBottom - 36.0f, innerRight, innerBottom),
                      subBrush.Get());
    }

    hr = rt->EndDraw();
    if (FAILED(hr)) {
        if (error) *error = "D2D EndDraw failed";
        return false;
    }

    const UINT stride = static_cast<UINT>(w) * 4u;
    outBgra.resize(static_cast<std::size_t>(stride) * static_cast<std::size_t>(h));
    hr = wicBitmap->CopyPixels(nullptr, stride, static_cast<UINT>(outBgra.size()), outBgra.data());
    if (FAILED(hr)) {
        if (error) *error = "WIC CopyPixels failed";
        return false;
    }
    return true;
}

bool encodeShareCardPng(const ShareCardSpec& spec,
                        std::vector<uint8_t>& outPngBytes,
                        int* outWidth,
                        int* outHeight,
                        std::string* error) {
    std::vector<uint8_t> bgra;
    int w = 0, h = 0;
    if (!renderShareCardBgra(spec, bgra, w, h, error)) return false;
    if (outWidth) *outWidth = w;
    if (outHeight) *outHeight = h;

    ScopedComInit com;
    ComPtr<IWICImagingFactory> wic;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
    if (FAILED(hr)) {
        if (error) *error = "WIC factory unavailable for PNG encode";
        return false;
    }

    ComPtr<IStream> memStream;
    hr = CreateStreamOnHGlobal(nullptr, TRUE, &memStream);
    if (FAILED(hr)) {
        if (error) *error = "CreateStreamOnHGlobal failed";
        return false;
    }

    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    hr = wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
    if (FAILED(hr) || FAILED(encoder->Initialize(memStream.Get(), WICBitmapEncoderNoCache)) ||
        FAILED(encoder->CreateNewFrame(&frame, nullptr)) || FAILED(frame->Initialize(nullptr))) {
        if (error) *error = "WIC PNG encoder init failed";
        return false;
    }

    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    frame->SetSize(static_cast<UINT>(w), static_cast<UINT>(h));
    frame->SetPixelFormat(&fmt);
    const UINT stride = static_cast<UINT>(w) * 4u;
    hr = frame->WritePixels(static_cast<UINT>(h), stride, static_cast<UINT>(bgra.size()), bgra.data());
    if (FAILED(hr) || FAILED(frame->Commit()) || FAILED(encoder->Commit())) {
        if (error) *error = "WIC PNG WritePixels/Commit failed";
        return false;
    }

    STATSTG stat = {};
    if (FAILED(memStream->Stat(&stat, STATFLAG_NONAME)) || stat.cbSize.QuadPart == 0) {
        if (error) *error = "Empty PNG output";
        return false;
    }
    HGLOBAL hg = nullptr;
    if (FAILED(GetHGlobalFromStream(memStream.Get(), &hg)) || !hg) {
        if (error) *error = "GetHGlobalFromStream failed";
        return false;
    }
    const void* ptr = GlobalLock(hg);
    if (!ptr) {
        if (error) *error = "GlobalLock failed";
        return false;
    }
    outPngBytes.resize(static_cast<std::size_t>(stat.cbSize.QuadPart));
    std::memcpy(outPngBytes.data(), ptr, outPngBytes.size());
    GlobalUnlock(hg);
    return true;
}

bool saveShareCardPng(const ShareCardSpec& spec,
                      const std::filesystem::path& outputPath,
                      std::string* error) {
    std::vector<uint8_t> png;
    if (!encodeShareCardPng(spec, png, nullptr, nullptr, error)) return false;

    std::error_code ec;
    if (outputPath.has_parent_path()) std::filesystem::create_directories(outputPath.parent_path(), ec);
    const std::filesystem::path tmp = outputPath.wstring() + L".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            if (error) *error = "Failed to open temporary PNG path";
            return false;
        }
        out.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
        if (!out.good()) {
            if (error) *error = "Failed to write PNG bytes";
            return false;
        }
    }
    if (!MoveFileExW(tmp.c_str(), outputPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        if (error) *error = "Atomic rename failed";
        return false;
    }
    return true;
}

bool copyShareCardToClipboard(const ShareCardSpec& spec, std::string* error) {
    std::vector<uint8_t> bgra;
    int w = 0, h = 0;
    if (!renderShareCardBgra(spec, bgra, w, h, error)) return false;

    std::vector<uint8_t> png;
    if (!encodeShareCardPng(spec, png, nullptr, nullptr, error)) return false;

    if (!OpenClipboard(nullptr)) {
        if (error) *error = "OpenClipboard failed";
        return false;
    }
    EmptyClipboard();

    // 1. CF_DIB (bottom-up 32bpp BI_RGB)
    const std::size_t dibBytes = sizeof(BITMAPINFOHEADER) + bgra.size();
    if (HGLOBAL hDib = GlobalAlloc(GMEM_MOVEABLE, dibBytes)) {
        if (auto* dst = static_cast<uint8_t*>(GlobalLock(hDib))) {
            BITMAPINFOHEADER bih = {};
            bih.biSize = sizeof(BITMAPINFOHEADER);
            bih.biWidth = w;
            bih.biHeight = h; // bottom-up
            bih.biPlanes = 1;
            bih.biBitCount = 32;
            bih.biCompression = BI_RGB;
            std::memcpy(dst, &bih, sizeof(bih));
            const std::size_t rowBytes = static_cast<std::size_t>(w) * 4u;
            for (int y = 0; y < h; ++y) {
                std::memcpy(dst + sizeof(bih) + static_cast<std::size_t>(h - 1 - y) * rowBytes,
                            bgra.data() + static_cast<std::size_t>(y) * rowBytes, rowBytes);
            }
            GlobalUnlock(hDib);
            if (!SetClipboardData(CF_DIB, hDib)) GlobalFree(hDib);
        } else {
            GlobalFree(hDib);
        }
    }

    // 2. Registered "PNG" clipboard format
    const UINT pngFmt = RegisterClipboardFormatW(L"PNG");
    if (pngFmt != 0) {
        if (HGLOBAL hPng = GlobalAlloc(GMEM_MOVEABLE, png.size())) {
            if (void* dst = GlobalLock(hPng)) {
                std::memcpy(dst, png.data(), png.size());
                GlobalUnlock(hPng);
                if (!SetClipboardData(pngFmt, hPng)) GlobalFree(hPng);
            } else {
                GlobalFree(hPng);
            }
        }
    }

    CloseClipboard();
    return true;
}

} // namespace ot::core
