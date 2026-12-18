#pragma once

#include <dwrite_3.h>
#include <wrl/client.h>

#include <string>
#include <vector>

namespace ot::gfx {

namespace fontFallback {
inline constexpr wchar_t interfaceFamily[] = L"Segoe UI Variable";
inline constexpr wchar_t monospaceFamily[] = L"Cascadia Mono";
} // namespace fontFallback

// Builds a DirectWrite collection from the executable's in-memory font resources. The loader is
// registered only while this owner retains the font files and collection.
class EmbeddedFonts {
public:
    EmbeddedFonts() = default;
    ~EmbeddedFonts();
    EmbeddedFonts(const EmbeddedFonts&) = delete;
    EmbeddedFonts& operator=(const EmbeddedFonts&) = delete;

    bool initialize(IDWriteFactory* factory);
    void reset();
    IDWriteFontCollection* collection() const { return _collection.Get(); }
    const wchar_t* interfaceFamily() const { return _interfaceFamily.c_str(); }
    const wchar_t* monospaceFamily() const { return _monospaceFamily.c_str(); }
    bool available() const { return _collection != nullptr; }

private:
    Microsoft::WRL::ComPtr<IDWriteFactory> _factory;
    Microsoft::WRL::ComPtr<IDWriteFactory3> _factory3;
    Microsoft::WRL::ComPtr<IDWriteFactory5> _factory5;
    Microsoft::WRL::ComPtr<IDWriteInMemoryFontFileLoader> _loader;
    std::vector<Microsoft::WRL::ComPtr<IDWriteFontFile>> _files;
    Microsoft::WRL::ComPtr<IDWriteFontCollection> _collection;
    std::wstring _interfaceFamily;
    std::wstring _monospaceFamily;
    bool _registered = false;
};

} // namespace ot::gfx
