#include "gfx/Renderer.h"

#include "core/Resources.h"
#include "gfx/CoverImageCache.h"

#include <d2d1_1helper.h>
#include <d3d10.h>
#include <d3d11_1.h>
#include <dxgi1_3.h>

#include <algorithm>
#include <limits>

using Microsoft::WRL::ComPtr;

namespace ot::gfx {

namespace {

D2D1_COLOR_F toD2D(const Color& color) { return D2D1::ColorF(color.r, color.g, color.b, color.a); }

uint64_t formatKey(float fontSize, TextAlign align, bool bold, bool wrap, TextFont font) {
    const auto size = static_cast<uint64_t>(std::lround(fontSize * 10.0f));
    return size | (static_cast<uint64_t>(align) << 16) | (static_cast<uint64_t>(bold) << 20) |
           (static_cast<uint64_t>(wrap) << 21) | (static_cast<uint64_t>(font) << 22);
}

} // namespace

bool Renderer::initialize(HWND hwnd, int width, int height, float dpiScale) {
    _hwnd = hwnd;
    _width = std::max(1, width);
    _height = std::max(1, height);
    _dpiScale = dpiScale > 0.1f ? dpiScale : 1.0f;

    _ownsDevice = true;
    if (FAILED(::D2D1CreateFactory(D2D1_FACTORY_TYPE_MULTI_THREADED, IID_PPV_ARGS(&_d2dFactory)))) {
        _error = L"D2D1CreateFactory failed";
        return false;
    }
    _d2dFactory.As(&_d2dMultithread);
    if (!createDeviceResources()) return false;
    if (!createSwapChain(hwnd)) return false;

    if (FAILED(::DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                     reinterpret_cast<IUnknown**>(_dwrite.GetAddressOf())))) {
        _error = L"DWriteCreateFactory failed";
        return false;
    }
    _embeddedFonts.initialize(_dwrite.Get()); // Older Windows builds keep using their installed UI fonts.
    if (FAILED(::CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&_wic)))) {
        _error = L"WIC imaging factory unavailable";
        return false;
    }
    resize(_width, _height);
    ++_generation;
    return true;
}

bool Renderer::initializeShared(HWND hwnd, int width, int height, float dpiScale, Renderer& sharedFrom) {
    if (!sharedFrom._device || !sharedFrom._d2dDevice || !sharedFrom._d2dFactory) return false;
    _hwnd = hwnd;
    _width = std::max(1, width);
    _height = std::max(1, height);
    _dpiScale = dpiScale > 0.1f ? dpiScale : 1.0f;
    _ownsDevice = false;
    _d2dFactory = sharedFrom._d2dFactory;
    _d2dMultithread = sharedFrom._d2dMultithread;
    _device = sharedFrom._device;
    _context = sharedFrom._context;
    _d2dDevice = sharedFrom._d2dDevice;
    _dwrite = sharedFrom._dwrite;
    _wic = sharedFrom._wic;
    _sharedFonts = sharedFrom._sharedFonts ? sharedFrom._sharedFonts : &sharedFrom._embeddedFonts;
    _generation = sharedFrom._generation;

    if (FAILED(_d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &_d2d))) {
        _error = L"CreateDeviceContext (shared) failed";
        return false;
    }
    _d2d->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    _d2d->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    if (FAILED(_d2d->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White), &_brush))) {
        _error = L"CreateSolidColorBrush failed";
        return false;
    }
    if (!createSwapChain(hwnd)) return false;
    resize(_width, _height);
    return true;
}

bool Renderer::createDeviceResources() {
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1};
    HRESULT hr = ::D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels,
                                     static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &_device, nullptr,
                                     &_context);
    if (FAILED(hr)) {
        // Software fallback keeps the app usable in VMs / RDP sessions.
        hr = ::D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, levels,
                                 static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &_device, nullptr,
                                 &_context);
    }
    if (FAILED(hr)) {
        _error = L"D3D11CreateDevice failed (no hardware or WARP device)";
        return false;
    }

    ComPtr<ID3D10Multithread> mt;
    if (SUCCEEDED(_device.As(&mt))) mt->SetMultithreadProtected(TRUE);

    ComPtr<IDXGIDevice> dxgiDevice;
    if (FAILED(_device.As(&dxgiDevice))) {
        _error = L"IDXGIDevice unavailable";
        return false;
    }
    if (FAILED(_d2dFactory->CreateDevice(dxgiDevice.Get(), &_d2dDevice))) {
        _error = L"ID2D1Factory1::CreateDevice failed";
        return false;
    }
    if (FAILED(_d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &_d2d))) {
        _error = L"CreateDeviceContext failed";
        return false;
    }
    _d2d->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    _d2d->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    if (FAILED(_d2d->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White), &_brush))) {
        _error = L"CreateSolidColorBrush failed";
        return false;
    }
    return true;
}

bool Renderer::createSwapChain(HWND hwnd) {
    ComPtr<ID3D10Multithread> mt;
    if (SUCCEEDED(_device.As(&mt))) mt->SetMultithreadProtected(TRUE);

    ComPtr<IDXGIDevice> dxgiDevice;
    if (FAILED(_device.As(&dxgiDevice))) return false;
    ComPtr<IDXGIAdapter> adapter;
    if (FAILED(dxgiDevice->GetAdapter(&adapter))) return false;
    ComPtr<IDXGIFactory2> factory;
    if (FAILED(adapter->GetParent(IID_PPV_ARGS(&factory)))) {
        _error = L"IDXGIFactory2 unavailable";
        return false;
    }

    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = static_cast<UINT>(_width);
    desc.Height = static_cast<UINT>(_height);
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;     // zero-copy presentation, no DWM blit
    desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    desc.Scaling = DXGI_SCALING_NONE;

    if (FAILED(factory->CreateSwapChainForHwnd(_device.Get(), hwnd, &desc, nullptr, nullptr, &_swapChain))) {
        _error = L"CreateSwapChainForHwnd failed";
        return false;
    }
    factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
    return true;
}

void Renderer::releaseTarget() {
    if (_d2d) _d2d->SetTarget(nullptr);
    _targetBitmap.Reset();
}

void Renderer::resize(int width, int height) {
    _width = std::max(1, width);
    _height = std::max(1, height);
    if (!_swapChain) return;

    releaseTarget();
    if (FAILED(_swapChain->ResizeBuffers(0, static_cast<UINT>(_width), static_cast<UINT>(_height),
                                         DXGI_FORMAT_UNKNOWN, 0))) {
        return;
    }

    ComPtr<IDXGISurface> surface;
    if (FAILED(_swapChain->GetBuffer(0, IID_PPV_ARGS(&surface)))) return;

    const D2D1_BITMAP_PROPERTIES1 properties = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96.0f, 96.0f);
    _d2d->CreateBitmapFromDxgiSurface(surface.Get(), &properties, &_targetBitmap);
    _d2d->SetTarget(_targetBitmap.Get());
}

void Renderer::setInterfaceFont(std::wstring_view family) {
    std::wstring_view accepted;
    const EmbeddedFonts& fonts = _sharedFonts ? *_sharedFonts : _embeddedFonts;
    if (fonts.available() &&
        (family == fonts.interfaceFamily() || family == fonts.monospaceFamily()))
        accepted = family;
    if (accepted == _interfaceFontOverride) return;
    _interfaceFontOverride.assign(accepted);
    _formats.clear();
}

void Renderer::shutdown() {
    releaseTarget();
    _embeddedBitmaps.clear();
    _fileBitmaps.clear();
    _brush.Reset();
    _formats.clear();
    if (_d2d) _d2d->SetTarget(nullptr);
    _d2d.Reset();
    _swapChain.Reset();
    if (_ownsDevice) {
        _embeddedFonts.reset();
        _d2dDevice.Reset();
        _d2dMultithread.Reset();
        _d2dFactory.Reset();
        _context.Reset();
        _device.Reset();
        _dwrite.Reset();
        _wic.Reset();
    } else {
        _d2dDevice.Reset();
        _d2dMultithread.Reset();
        _d2dFactory.Reset();
        _context.Reset();
        _device.Reset();
        _dwrite.Reset();
        _wic.Reset();
    }
}

bool Renderer::beginFrame() {
    if (!_d2d || !_targetBitmap) return false;
    _d2d->BeginDraw();
    // Work in DIPs: the transform maps them to physical pixels for the current monitor DPI.
    _d2d->SetTransform(D2D1::Matrix3x2F::Scale(_dpiScale, _dpiScale));
    _inFrame = true;
    return true;
}

void Renderer::endFrame(bool vsync) {
    if (!_inFrame) return;
    const HRESULT hr = _d2d->EndDraw();
    _inFrame = false;

    if (hr == D2DERR_RECREATE_TARGET) {
        releaseTarget();
        ++_generation;
        resize(_width, _height);
        return;
    }

    if (_pendingCapture) {
        _captureOk = writeCapture(*_pendingCapture);
        _pendingCapture.reset();
    }
    _swapChain->Present(vsync ? 1 : 0, 0);
}

void Renderer::fillRect(const Rect& rect, const Color& color, float radius) {
    if (!_d2d) return;
    _brush->SetColor(toD2D(color));
    const D2D1_RECT_F target = D2D1::RectF(rect.left, rect.top, rect.right, rect.bottom);
    if (radius > 0.5f) {
        const float r = std::min(radius, std::min(rect.width(), rect.height()) * 0.5f);
        _d2d->FillRoundedRectangle(D2D1::RoundedRect(target, r, r), _brush.Get());
    } else {
        _d2d->FillRectangle(target, _brush.Get());
    }
}

void Renderer::strokeRect(const Rect& rect, const Color& color, float thickness, float radius) {
    if (!_d2d) return;
    _brush->SetColor(toD2D(color));
    const D2D1_RECT_F target = D2D1::RectF(rect.left + thickness * 0.5f, rect.top + thickness * 0.5f,
                                           rect.right - thickness * 0.5f, rect.bottom - thickness * 0.5f);
    if (radius > 0.5f) {
        const float r = std::min(radius, std::min(rect.width(), rect.height()) * 0.5f);
        _d2d->DrawRoundedRectangle(D2D1::RoundedRect(target, r, r), _brush.Get(), thickness);
    } else {
        _d2d->DrawRectangle(target, _brush.Get(), thickness);
    }
}

void Renderer::pushClip(const Rect& rect) {
    if (!_d2d) return;
    _d2d->PushAxisAlignedClip(D2D1::RectF(rect.left, rect.top, rect.right, rect.bottom),
                              D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
}

void Renderer::popClip() {
    if (_d2d) _d2d->PopAxisAlignedClip();
}

ID2D1Bitmap1* Renderer::embeddedBitmap(std::wstring_view resourceName) {
    if (!_d2d || !_wic || resourceName.empty()) return nullptr;
    const std::wstring key(resourceName);
    if (const auto found = _embeddedBitmaps.find(key); found != _embeddedBitmaps.end()) return found->second.Get();

    const std::string_view bytes = ot::core::resources::load(resourceName);
    if (bytes.empty() || bytes.size() > std::numeric_limits<DWORD>::max()) return nullptr;

    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> converter;
    if (FAILED(_wic->CreateStream(&stream)) ||
        FAILED(stream->InitializeFromMemory(reinterpret_cast<BYTE*>(const_cast<char*>(bytes.data())),
                                            static_cast<DWORD>(bytes.size()))) ||
        FAILED(_wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(_wic->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr,
                                     0.0, WICBitmapPaletteTypeCustom))) {
        return nullptr;
    }

    ComPtr<ID2D1Bitmap1> bitmap;
    if (FAILED(_d2d->CreateBitmapFromWicBitmap(converter.Get(), nullptr, &bitmap))) return nullptr;
    return _embeddedBitmaps.emplace(key, std::move(bitmap)).first->second.Get();
}

ID2D1Bitmap1* Renderer::fileBitmap(std::wstring_view filePath) {
    if (!_d2d || !_wic || filePath.empty()) return nullptr;
    const std::wstring key(filePath);
    if (const auto found = _fileBitmaps.find(key); found != _fileBitmaps.end()) return found->second.Get();

    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> converter;
    if (FAILED(_wic->CreateDecoderFromFilename(key.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad,
                                               &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(_wic->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr,
                                     0.0, WICBitmapPaletteTypeCustom)))
        return nullptr;

    ComPtr<ID2D1Bitmap1> bitmap;
    if (FAILED(_d2d->CreateBitmapFromWicBitmap(converter.Get(), nullptr, &bitmap))) return nullptr;
    return _fileBitmaps.emplace(key, std::move(bitmap)).first->second.Get();
}

bool Renderer::drawEmbeddedImage(std::wstring_view resourceName, const Rect& rect, float opacity) {
    if (!_d2d || rect.width() <= 0.0f || rect.height() <= 0.0f) return false;
    ID2D1Bitmap1* bitmap = embeddedBitmap(resourceName);
    if (!bitmap) return false;
    _d2d->DrawBitmap(bitmap, D2D1::RectF(rect.left, rect.top, rect.right, rect.bottom),
                     std::clamp(opacity, 0.0f, 1.0f), D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, nullptr);
    return true;
}

bool Renderer::drawBitmapRect(ID2D1Bitmap1* bitmap, const Rect& dest, const Rect& src, bool contain,
                              float opacity, float radius) {
    if (!_d2d || !bitmap || dest.width() <= 0.0f || dest.height() <= 0.0f) return false;
    const D2D1_SIZE_F bmpSize = bitmap->GetSize();
    const float sw = src.width() > 0.0f ? std::min(src.width(), bmpSize.width - src.left) : bmpSize.width;
    const float sh = src.height() > 0.0f ? std::min(src.height(), bmpSize.height - src.top) : bmpSize.height;
    if (sw <= 0.0f || sh <= 0.0f) return false;

    D2D1_RECT_F source{src.left, src.top, src.left + sw, src.top + sh};
    D2D1_RECT_F target{dest.left, dest.top, dest.right, dest.bottom};
    const float targetAspect = dest.width() / dest.height();
    const float sourceAspect = sw / sh;
    if (contain) {
        if (sourceAspect > targetAspect) {
            const float fittedH = dest.width() / sourceAspect;
            const float padY = (dest.height() - fittedH) * 0.5f;
            target.top += padY;
            target.bottom = target.top + fittedH;
        } else if (sourceAspect < targetAspect) {
            const float fittedW = dest.height() * sourceAspect;
            const float padX = (dest.width() - fittedW) * 0.5f;
            target.left += padX;
            target.right = target.left + fittedW;
        }
    } else {
        if (sourceAspect > targetAspect) {
            const float cropW = sh * targetAspect;
            source.left += (sw - cropW) * 0.5f;
            source.right = source.left + cropW;
        } else if (sourceAspect < targetAspect) {
            const float cropH = sw / targetAspect;
            source.top += (sh - cropH) * 0.5f;
            source.bottom = source.top + cropH;
        }
    }

    const float alpha = std::clamp(opacity, 0.0f, 1.0f);
    if (radius > 0.5f && _d2dFactory) {
        const float r = std::min(radius, std::min(target.right - target.left, target.bottom - target.top) * 0.5f);
        ComPtr<ID2D1RoundedRectangleGeometry> geo;
        const D2D1_ROUNDED_RECT rr{target, r, r};
        if (SUCCEEDED(_d2dFactory->CreateRoundedRectangleGeometry(&rr, &geo))) {
            ComPtr<ID2D1BitmapBrush1> brush;
            const D2D1_BITMAP_BRUSH_PROPERTIES1 props = D2D1::BitmapBrushProperties1(
                D2D1_EXTEND_MODE_CLAMP, D2D1_EXTEND_MODE_CLAMP, D2D1_INTERPOLATION_MODE_LINEAR);
            const float sx = (target.right - target.left) / std::max(1.0f, source.right - source.left);
            const float sy = (target.bottom - target.top) / std::max(1.0f, source.bottom - source.top);
            const D2D1_BRUSH_PROPERTIES bp = D2D1::BrushProperties(
                alpha, D2D1::Matrix3x2F::Translation(-source.left, -source.top) * D2D1::Matrix3x2F::Scale(sx, sy) *
                           D2D1::Matrix3x2F::Translation(target.left, target.top));
            if (SUCCEEDED(_d2d->CreateBitmapBrush(bitmap, &props, &bp, &brush))) {
                _d2d->FillGeometry(geo.Get(), brush.Get());
                return true;
            }
        }
    }
    _d2d->DrawBitmap(bitmap, target, alpha, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, &source);
    return true;
}

bool Renderer::drawBitmapFitted(ID2D1Bitmap1* bitmap, const Rect& rect, float opacity, float radius) {
    if (!bitmap) return false;
    const D2D1_SIZE_F size = bitmap->GetSize();
    return drawBitmapRect(bitmap, rect, {0.0f, 0.0f, size.width, size.height}, false, opacity, radius);
}

bool Renderer::drawFileImage(std::wstring_view filePath, const Rect& rect, float opacity) {
    return drawBitmapFitted(fileBitmap(filePath), rect, opacity, 0.0f);
}

bool Renderer::drawCoverPixels(std::wstring_view cacheKey, const uint8_t* pbgra, int pixelWidth, int pixelHeight,
                               int stride, const Rect& rect, float opacity, float radius) {
    if (!_d2d || !pbgra || pixelWidth <= 0 || pixelHeight <= 0 || stride < pixelWidth * 4 || cacheKey.empty())
        return false;
    const std::wstring key(cacheKey);
    ID2D1Bitmap1* bmp = nullptr;
    if (const auto found = _fileBitmaps.find(key); found != _fileBitmaps.end()) {
        bmp = found->second.Get();
    } else {
        if (_fileBitmaps.size() > 160) _fileBitmaps.clear();
        const D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        ComPtr<ID2D1Bitmap1> created;
        if (FAILED(_d2d->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(pixelWidth), static_cast<UINT32>(pixelHeight)),
                                      pbgra, static_cast<UINT32>(stride), &props, &created))) {
            return false;
        }
        bmp = _fileBitmaps.emplace(key, std::move(created)).first->second.Get();
    }
    return drawBitmapFitted(bmp, rect, opacity, radius);
}

bool Renderer::drawCachedCover(std::wstring_view sourceUrlOrPath, const Rect& rect, float opacity, float radius) {
    if (!_d2d || sourceUrlOrPath.empty() || rect.width() <= 0.0f || rect.height() <= 0.0f) return false;
    const int targetPx = static_cast<int>(std::ceil(std::max(rect.width(), rect.height()) * _dpiScale));
    const auto cover = CoverImageCache::get().request(sourceUrlOrPath, std::max(64, targetPx));
    if (!cover || cover->pbgra.empty()) return false;
    return drawCoverPixels(cover->cacheKey, cover->pbgra.data(), cover->width, cover->height, cover->stride, rect,
                           opacity, radius);
}

bool Renderer::drawEmbeddedTiledImage(std::wstring_view resourceName, const Rect& rect, float opacity) {
    if (!_d2d || rect.width() <= 0.0f || rect.height() <= 0.0f) return false;
    ID2D1Bitmap1* bitmap = embeddedBitmap(resourceName);
    if (!bitmap) return false;
    const D2D1_SIZE_F tileSize = bitmap->GetSize();
    if (tileSize.width <= 0.0f || tileSize.height <= 0.0f) return false;

    const float alpha = std::clamp(opacity, 0.0f, 1.0f);
    pushClip(rect);
    for (float top = rect.top; top < rect.bottom; top += tileSize.height) {
        for (float left = rect.left; left < rect.right; left += tileSize.width) {
            _d2d->DrawBitmap(bitmap, D2D1::RectF(left, top, left + tileSize.width, top + tileSize.height),
                             alpha, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, nullptr);
        }
    }
    popClip();
    return true;
}

void Renderer::fillCircle(float cx, float cy, float radius, const Color& color) {
    if (!_d2d) return;
    _brush->SetColor(toD2D(color));
    _d2d->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), _brush.Get());
}

void Renderer::strokeCircle(float cx, float cy, float radius, const Color& color, float thickness) {
    if (!_d2d || radius <= 0.0f || thickness <= 0.0f) return;
    _brush->SetColor(toD2D(color));
    _d2d->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), _brush.Get(), thickness);
}

IDWriteTextFormat* Renderer::textFormat(float fontSize, TextAlign align, bool bold, bool wrap, TextFont font) {
    const uint64_t key = formatKey(fontSize, align, bold, wrap, font);
    if (const auto found = _formats.find(key); found != _formats.end()) return found->second.Get();

    ComPtr<IDWriteTextFormat> format;
    const wchar_t* family = L"Segoe UI Variable Display";
    const EmbeddedFonts& fonts = _sharedFonts ? *_sharedFonts : _embeddedFonts;
    if (fonts.available()) {
        if (font == TextFont::Monospace) family = fonts.monospaceFamily();
        else if (font == TextFont::EmbeddedDisplay || _interfaceFontOverride.empty())
            family = fonts.interfaceFamily();
        else family = _interfaceFontOverride.c_str();
    } else if (font == TextFont::Monospace) {
        family = L"Consolas";
    }
    if (FAILED(_dwrite->CreateTextFormat(family, fonts.collection(),
                                         bold ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL,
                                         DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, fontSize, L"en-us",
                                         &format))) {
        return nullptr;
    }
    switch (align) {
        case TextAlign::Center: format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER); break;
        case TextAlign::Right: format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING); break;
        default: format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING); break;
    }
    format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    format->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    return _formats.emplace(key, std::move(format)).first->second.Get();
}

void Renderer::drawText(std::wstring_view text, const Rect& rect, float fontSize, const Color& color,
                        TextAlign align, bool bold, bool wrap, TextFont font) {
    if (!_d2d || text.empty()) return;
    IDWriteTextFormat* format = textFormat(fontSize, align, bold, wrap, font);
    if (!format) return;
    _brush->SetColor(toD2D(color));
    _d2d->DrawTextW(text.data(), static_cast<UINT32>(text.size()), format,
                    D2D1::RectF(rect.left, rect.top, rect.right, rect.bottom), _brush.Get(),
                    D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

bool Renderer::drawKaraokeLine(std::wstring_view text, const Rect& rect, float fontSize, const Color& sungColor,
                               const Color& restColor, float sweepCharProgress, TextAlign align, bool bold,
                               bool wrap, TextFont font) {
    if (!_d2d || !_dwrite || text.empty() || rect.width() <= 1.0f || rect.height() <= 1.0f) return false;
    IDWriteTextFormat* format = textFormat(fontSize, align, bold, wrap, font);
    if (!format) return false;
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(_dwrite->CreateTextLayout(text.data(), static_cast<UINT32>(text.size()), format, rect.width(),
                                         rect.height(), &layout)) ||
        !layout) {
        return false;
    }

    const float totalChars = static_cast<float>(text.size());
    if (sweepCharProgress >= totalChars) {
        _brush->SetColor(toD2D(sungColor));
        pushClip(rect);
        _d2d->DrawTextLayout(D2D1::Point2F(rect.left, rect.top), layout.Get(), _brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        popClip();
        return true;
    }

    pushClip(rect);
    _brush->SetColor(toD2D(restColor));
    _d2d->DrawTextLayout(D2D1::Point2F(rect.left, rect.top), layout.Get(), _brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    popClip();

    if (sweepCharProgress <= 0.0f) return true;

    const UINT32 charIdx =
        (std::min<UINT32>)(static_cast<UINT32>(text.size() - 1), static_cast<UINT32>(std::floor(sweepCharProgress)));
    const float frac = std::clamp(sweepCharProgress - static_cast<float>(charIdx), 0.0f, 1.0f);
    FLOAT hx = 0.0f, hy = 0.0f;
    DWRITE_HIT_TEST_METRICS htm{};
    if (FAILED(layout->HitTestTextPosition(charIdx, FALSE, &hx, &hy, &htm))) return true;

    _brush->SetColor(toD2D(sungColor));
    if (htm.top > 0.5f) {
        const Rect above{rect.left, rect.top, rect.right, (std::min)(rect.bottom, rect.top + htm.top)};
        if (above.height() > 0.5f) {
            pushClip(above);
            _d2d->DrawTextLayout(D2D1::Point2F(rect.left, rect.top), layout.Get(), _brush.Get(),
                                 D2D1_DRAW_TEXT_OPTIONS_CLIP);
            popClip();
        }
    }
    const float sweepX = rect.left + htm.left + frac * htm.width;
    const Rect currentRowClip{rect.left, (std::max)(rect.top, rect.top + htm.top),
                              (std::min)(rect.right, sweepX),
                              (std::min)(rect.bottom, rect.top + htm.top + htm.height)};
    if (currentRowClip.width() > 0.25f && currentRowClip.height() > 0.25f) {
        pushClip(currentRowClip);
        _d2d->DrawTextLayout(D2D1::Point2F(rect.left, rect.top), layout.Get(), _brush.Get(),
                             D2D1_DRAW_TEXT_OPTIONS_CLIP);
        popClip();
    }
    return true;
}

bool Renderer::drawHighlightedText(std::wstring_view text, const Rect& rect, float fontSize, const Color& baseColor,
                                   const Color& highlightColor, const Color& highlightFill,
                                   const std::vector<std::pair<uint32_t, uint32_t>>& ranges, TextAlign align,
                                   bool bold, bool wrap, TextFont font) {
    if (!_d2d || !_dwrite || text.empty() || rect.width() <= 1.0f || rect.height() <= 1.0f) return false;
    IDWriteTextFormat* format = textFormat(fontSize, align, bold, wrap, font);
    if (!format) return false;
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(_dwrite->CreateTextLayout(text.data(), static_cast<UINT32>(text.size()), format, rect.width(),
                                         rect.height(), &layout)))
        return false;

    const UINT32 total = static_cast<UINT32>(text.size());
    ComPtr<ID2D1SolidColorBrush> hiBrush;
    _d2d->CreateSolidColorBrush(toD2D(highlightColor), &hiBrush);
    for (const auto& [start, end] : ranges) {
        if (start >= end || start >= total) continue;
        const UINT32 len = (std::min)(end, total) - start;
        UINT32 actual = 0;
        layout->HitTestTextRange(start, len, 0.0f, 0.0f, nullptr, 0, &actual);
        if (actual > 0 && highlightFill.a > 0.0f) {
            std::vector<DWRITE_HIT_TEST_METRICS> boxes(actual);
            if (SUCCEEDED(layout->HitTestTextRange(start, len, 0.0f, 0.0f, boxes.data(), actual, &actual))) {
                for (UINT32 i = 0; i < actual; ++i) {
                    const auto& b = boxes[i];
                    fillRect({rect.left + b.left - 2.0f, rect.top + b.top, rect.left + b.left + b.width + 2.0f,
                              rect.top + b.top + b.height},
                             highlightFill, 3.0f);
                }
            }
        }
        if (hiBrush) layout->SetDrawingEffect(hiBrush.Get(), DWRITE_TEXT_RANGE{start, len});
    }
    if (_brush) {
        _brush->SetColor(toD2D(baseColor));
        _d2d->DrawTextLayout({rect.left, rect.top}, layout.Get(), _brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
    return true;
}

bool Renderer::savePng(const fs::path& file) {
    _pendingCapture = file;
    _captureOk = false;   // set true by writeCapture on the next endFrame
    return true;
}

bool Renderer::writeCapture(const fs::path& file) {
    if (!_swapChain || !_device) return false;

    ComPtr<ID3D11Texture2D> backBuffer;
    if (FAILED(_swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer)))) return false;

    D3D11_TEXTURE2D_DESC desc{};
    backBuffer->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.BindFlags = 0;
    desc.MiscFlags = 0;
    desc.SampleDesc.Count = 1;

    ComPtr<ID3D11Texture2D> staging;
    if (FAILED(_device->CreateTexture2D(&desc, nullptr, &staging))) return false;
    _context->CopyResource(staging.Get(), backBuffer.Get());

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(_context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return false;

    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);

    bool ok = false;
    if (_wic) {
        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapEncoder> encoder;
        ComPtr<IWICBitmapFrameEncode> frame;
        ComPtr<IPropertyBag2> properties;

        if (SUCCEEDED(_wic->CreateStream(&stream)) &&
            SUCCEEDED(stream->InitializeFromFilename(file.c_str(), GENERIC_WRITE)) &&
            SUCCEEDED(_wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) &&
            SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) &&
            SUCCEEDED(encoder->CreateNewFrame(&frame, &properties)) &&
            SUCCEEDED(frame->Initialize(properties.Get())) &&
            SUCCEEDED(frame->SetSize(desc.Width, desc.Height))) {
            WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
            if (SUCCEEDED(frame->SetPixelFormat(&format)) &&
                SUCCEEDED(frame->WritePixels(desc.Height, mapped.RowPitch, mapped.RowPitch * desc.Height,
                                             static_cast<BYTE*>(mapped.pData))) &&
                SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit())) {
                ok = true;
            }
        }
    }

    _context->Unmap(staging.Get(), 0);
    return ok;
}

} // namespace ot::gfx
