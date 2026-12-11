// The executable carries its logos, icon frames, fonts, catalogs, theme tokens and remote UI files as RCDATA.
#include "core/Resources.h"
#include "core/I18n.h"
#include "gfx/EmbeddedFonts.h"
#include "TestHarness.h"

#include <windows.h>
#include <shlwapi.h>
#include <xmllite.h>

#include <array>
#include <limits>
#include <string>
#include <string_view>
#include <wrl/client.h>

namespace {

bool parsesXml(std::string_view text) {
    if (text.empty() || text.size() > std::numeric_limits<UINT>::max()) return false;
    IStream* stream = ::SHCreateMemStream(reinterpret_cast<const BYTE*>(text.data()), static_cast<UINT>(text.size()));
    if (!stream) return false;
    IXmlReader* reader = nullptr;
    HRESULT hr = ::CreateXmlReader(__uuidof(IXmlReader), reinterpret_cast<void**>(&reader), nullptr);
    if (SUCCEEDED(hr)) hr = reader->SetInput(stream);
    XmlNodeType node = XmlNodeType_None;
    while (hr == S_OK) hr = reader->Read(&node);
    if (reader) reader->Release();
    stream->Release();
    return hr == S_FALSE;
}

void testRepresentativeResourcesAndSvgXml() {
    const std::array<std::wstring_view, 6> brandSvgs{
        L"logo/logo-wordmark.svg", L"logo/logo-mono-white.svg", L"logo/logo-mono-black.svg",
        L"logo/logo-mark.svg", L"logo/logo-full.svg", L"logo/app-icon.svg"};
    for (const auto path : brandSvgs) {
        const auto resource = ot::core::resources::load(path);
        EXPECT(!resource.empty());
        EXPECT(parsesXml(resource));
    }

    for (int frame = 0; frame < 12; ++frame) {
        std::wstring path = L"animations/equalizer/frame-";
        path.push_back(static_cast<wchar_t>(L'0' + frame / 10));
        path.push_back(static_cast<wchar_t>(L'0' + frame % 10));
        path += L".svg";
        const auto resource = ot::core::resources::load(path);
        EXPECT(!resource.empty());
        EXPECT(parsesXml(resource));
    }

    EXPECT(ot::core::resources::exists(L"tokens/tokens.dark.json"));
    EXPECT(ot::core::resources::exists(L"tokens/tokens.light.json"));
    EXPECT(ot::core::resources::exists(L"i18n/en.json"));
    EXPECT(ot::core::resources::exists(L"i18n/ko.json"));
    EXPECT(ot::core::resources::exists(L"fonts/BricolageGrotesque.ttf"));
    EXPECT(ot::core::resources::exists(L"fonts/JetBrainsMono.ttf"));
    EXPECT(ot::core::resources::exists(L"textures/noise-tile.png"));
    EXPECT(ot::core::resources::exists(L"remote/index.html"));
    EXPECT(ot::core::resources::exists(L"remote/app.js"));
    EXPECT(ot::core::resources::exists(L"remote/app.css"));
    EXPECT(ot::core::resources::exists(L"icons/24/play.svg"));
    HICON icon = static_cast<HICON>(::LoadImageW(::GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON, 0, 0,
                                                 LR_DEFAULTSIZE));
    EXPECT(icon != nullptr);
    if (icon) ::DestroyIcon(icon);

    auto& i18n = ot::core::I18n::get();
    i18n.loadEmbedded("");
    EXPECT(i18n.catalogLoaded());
    EXPECT_EQ(i18n.keyCount(), static_cast<size_t>(2633));
    EXPECT_EQ(ot::core::I18n::supported().size(), static_cast<size_t>(11));
}

void testEmbeddedFontCollection() {
    Microsoft::WRL::ComPtr<IDWriteFactory> factory;
    HRESULT hr = ::DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                       reinterpret_cast<IUnknown**>(factory.GetAddressOf()));
    EXPECT(SUCCEEDED(hr));
    if (FAILED(hr)) return;

    ot::gfx::EmbeddedFonts fonts;
    EXPECT(fonts.initialize(factory.Get()));
    if (!fonts.available()) return;
    IDWriteFontCollection* collection = fonts.collection();
    EXPECT(collection != nullptr);
    if (!collection) return;
    EXPECT_EQ(collection->GetFontFamilyCount(), 2u);
    UINT32 familyIndex = 0;
    BOOL exists = FALSE;
    EXPECT(SUCCEEDED(collection->FindFamilyName(fonts.interfaceFamily(), &familyIndex, &exists)) && exists);
    exists = FALSE;
    EXPECT(SUCCEEDED(collection->FindFamilyName(fonts.monospaceFamily(), &familyIndex, &exists)) && exists);
    EXPECT(std::wstring_view(fonts.interfaceFamily()).find(L"Bricolage") != std::wstring_view::npos);
    EXPECT(std::wstring_view(fonts.monospaceFamily()).find(L"JetBrains") != std::wstring_view::npos);
}

} // namespace

int main() {
    const HRESULT com = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    testRepresentativeResourcesAndSvgXml();
    testEmbeddedFontCollection();
    if (SUCCEEDED(com)) ::CoUninitialize();
    return ottest::report("embedded_assets_test");
}
