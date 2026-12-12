// The executable carries its logos, icon frames, fonts, catalogs, theme tokens and remote UI files as RCDATA.
#include "core/Resources.h"
#include "core/I18n.h"
#include "gfx/EmbeddedFonts.h"
#include "gfx/Renderer.h"
#include "ui/Shell.h"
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

void testEmbeddedNoiseTextureCanBeDrawn() {
    HWND target = ::CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 96, 96, nullptr, nullptr,
                                    ::GetModuleHandleW(nullptr), nullptr);
    EXPECT(target != nullptr);
    if (!target) return;

    ot::gfx::Renderer renderer;
    const bool initialized = renderer.initialize(target, 1280, 800, 1.0f);
    EXPECT(initialized);
    if (initialized) {
        renderer.setInterfaceFont(L"JetBrains Mono");
        EXPECT(renderer.beginFrame());
        ot::ui::ShellState state;
        state.uiFont = L"JetBrains Mono";
        state.route = ot::ui::Route::NowPlaying;
        state.playbackActive = true;
        state.playbackPlaying = true;
        state.nowPlayingTitle = L"Backdrop Preview";
        state.nowPlayingArtist = L"Embedded texture test";
        state.playbackDurationMs = 180'000;
        state.playbackBufferedMs = 180'000;
        state.playbackPositionMs = 52'000;
        state.coverAccent = {0.24f, 0.56f, 0.92f, 1.0f};
        state.coverAccentAvailable = true;
        state.coverBackdropTimeMs = 3'500;
        EXPECT(renderer.drawEmbeddedTiledImage(L"textures/noise-tile.png", {0, 0, 96, 96}, 0.04f));
        EXPECT(renderer.drawEmbeddedImage(L"textures/noise-tile.png", {0, 0, 96, 96}, 0.04f));
        ot::ui::paint(renderer, state);
        state.miniPlayerVolumeHudVisible = true;
        ot::ui::paintMiniPlayer(renderer, state);
        renderer.endFrame(false);
        renderer.setInterfaceFont(L"Bricolage Grotesque");
    }
    renderer.shutdown();
    ::DestroyWindow(target);
}

} // namespace

int main() {
    const HRESULT com = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    testRepresentativeResourcesAndSvgXml();
    testEmbeddedFontCollection();
    testEmbeddedNoiseTextureCanBeDrawn();
    if (SUCCEEDED(com)) ::CoUninitialize();
    return ottest::report("embedded_assets_test");
}
