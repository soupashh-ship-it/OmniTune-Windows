// Windows shell integration implementation: AUMID identity (sandbox-guarded), SVG glyph/icon rasterizer,
// ThumbBar buttons + taskbar progress, Jump List tasks, and --command launch forwarding.
#include "winshell/WinShell.h"

#include "core/AppPaths.h"
#include "core/Log.h"
#include "core/Resources.h"
#include "core/Util.h"
#include "gfx/CoverImageCache.h"
#include "setup/SetupRegistration.h"

#include <d2d1_3.h>
#include <propvarutil.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <initguid.h>
#include <propkey.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <cwctype>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace ot::winshell {
namespace {

namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;

constexpr UINT kIdPrevious = 0x5400;
constexpr UINT kIdPlayPause = 0x5401;
constexpr UINT kIdNext = 0x5402;
constexpr const char* kThumbGlyphs[4] = {"prev", "play", "pause", "next"};
constexpr int kTaskIconSizes[] = {16, 20, 24, 32, 48};

std::atomic<int> g_jumpListLight{-1};
std::atomic<bool> g_shuttingDown{false};
struct ShellTask {
    std::shared_ptr<std::atomic<bool>> done;
    std::thread thread;
};
std::mutex g_shellWorkersMu;
std::vector<ShellTask> g_shellWorkers;

void spawnShellWorker(std::function<void()> fn) {
    std::lock_guard<std::mutex> lock(g_shellWorkersMu);
    if (g_shuttingDown.load(std::memory_order_acquire)) return;
    for (auto it = g_shellWorkers.begin(); it != g_shellWorkers.end();) {
        if (it->done && it->done->load(std::memory_order_acquire)) {
            if (it->thread.joinable()) it->thread.join();
            it = g_shellWorkers.erase(it);
        } else {
            ++it;
        }
    }
    if (g_shellWorkers.size() >= 4) return;
    auto done = std::make_shared<std::atomic<bool>>(false);
    g_shellWorkers.push_back(ShellTask{done, std::thread([done, fn = std::move(fn)] {
        try { fn(); } catch (...) {}
        done->store(true, std::memory_order_release);
    })});
}

struct ComScope {
    HRESULT hr = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    ComScope() = default;
    ComScope(const ComScope&) = delete;
    ComScope& operator=(const ComScope&) = delete;
    ~ComScope() {
        if (SUCCEEDED(hr)) ::CoUninitialize();
    }
};

std::wstring widenAscii(std::string_view s) {
    return ot::core::toWide(s);
}

bool equalsInsensitive(std::wstring_view a, std::wstring_view b) {
    return a.size() == b.size() &&
           ::CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(), static_cast<int>(b.size()), TRUE) ==
               CSTR_EQUAL;
}

std::vector<uint8_t> encodePng(IWICImagingFactory* wic, IWICBitmapSource* source) {
    ComPtr<IStream> stream;
    stream.Attach(::SHCreateMemStream(nullptr, 0));
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    if (!stream || FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) ||
        FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) ||
        FAILED(encoder->CreateNewFrame(&frame, nullptr)) || FAILED(frame->Initialize(nullptr)) ||
        FAILED(frame->WriteSource(source, nullptr)) || FAILED(frame->Commit()) || FAILED(encoder->Commit()))
        return {};
    STATSTG stat{};
    LARGE_INTEGER zero{};
    if (FAILED(stream->Stat(&stat, STATFLAG_NONAME)) || stat.cbSize.QuadPart > (1ULL << 26) ||
        FAILED(stream->Seek(zero, STREAM_SEEK_SET, nullptr)))
        return {};
    std::vector<uint8_t> out(static_cast<std::size_t>(stat.cbSize.QuadPart));
    ULONG read = 0;
    if (FAILED(stream->Read(out.data(), static_cast<ULONG>(out.size()), &read)) || read != out.size()) return {};
    return out;
}

template <class Visit>
bool rasterizeSvg(std::string_view svg, int px, Visit&& visit) {
    if (svg.empty() || px <= 0 || px > 512) return false;
    ComScope com;
    const UINT size = static_cast<UINT>(px);
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICBitmap> bitmap;
    ComPtr<ID2D1Factory1> factory;
    ComPtr<ID2D1RenderTarget> target;
    ComPtr<ID2D1DeviceContext5> dc;
    if (FAILED(::CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) ||
        FAILED(wic->CreateBitmap(size, size, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bitmap)) ||
        FAILED(::D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.GetAddressOf())))
        return false;
    const auto props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
    if (FAILED(factory->CreateWicBitmapRenderTarget(bitmap.Get(), props, &target)) || FAILED(target.As(&dc)))
        return false;
    ComPtr<IStream> stream;
    stream.Attach(::SHCreateMemStream(reinterpret_cast<const BYTE*>(svg.data()), static_cast<UINT>(svg.size())));
    ComPtr<ID2D1SvgDocument> doc;
    ComPtr<ID2D1SvgElement> root;
    const float fpx = static_cast<float>(px);
    if (!stream || FAILED(dc->CreateSvgDocument(stream.Get(), D2D1::SizeF(fpx, fpx), &doc))) return false;
    doc->GetRoot(&root);
    if (root) {
        root->SetAttributeValue(L"width", fpx);
        root->SetAttributeValue(L"height", fpx);
    }
    dc->BeginDraw();
    dc->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    dc->DrawSvgDocument(doc.Get());
    if (FAILED(dc->EndDraw())) return false;

    const WICRect all{0, 0, px, px};
    ComPtr<IWICBitmapLock> lock;
    UINT stride = 0;
    UINT bytes = 0;
    BYTE* pixels = nullptr;
    if (FAILED(bitmap->Lock(&all, WICBitmapLockRead, &lock)) || FAILED(lock->GetStride(&stride)) ||
        FAILED(lock->GetDataPointer(&bytes, &pixels)) || !pixels)
        return false;
    visit(static_cast<const BYTE*>(pixels), static_cast<std::size_t>(stride));
    return true;
}

HRESULT setPropString(IPropertyStore* store, const PROPERTYKEY& key, std::wstring_view value) {
    PROPVARIANT pv{};
    const std::wstring wide(value);
    HRESULT hr = ::InitPropVariantFromString(wide.c_str(), &pv);
    if (FAILED(hr)) return hr;
    hr = store->SetValue(key, pv);
    ::PropVariantClear(&pv);
    return hr;
}

HRESULT setPropEmpty(IPropertyStore* store, const PROPERTYKEY& key) {
    PROPVARIANT pv{};
    ::PropVariantInit(&pv);
    return store->SetValue(key, pv);
}

bool setRegistryString(HKEY root, std::wstring_view subKey, const wchar_t* valueName, std::wstring_view value,
                       std::string* error) {
    const std::wstring keyName(subKey);
    HKEY key = nullptr;
    const LSTATUS created = ::RegCreateKeyExW(root, keyName.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE,
                                              KEY_SET_VALUE | KEY_QUERY_VALUE, nullptr, &key, nullptr);
    if (created != ERROR_SUCCESS) {
        if (error) *error = "Cannot create/open registry key.";
        return false;
    }
    const std::wstring terminated(value);
    const DWORD bytes = static_cast<DWORD>((terminated.size() + 1) * sizeof(wchar_t));
    const LSTATUS set = ::RegSetValueExW(key, valueName, 0, REG_SZ,
                                         reinterpret_cast<const BYTE*>(terminated.c_str()), bytes);
    ::RegCloseKey(key);
    if (set != ERROR_SUCCESS && error) *error = "Cannot write registry string value.";
    return set == ERROR_SUCCESS;
}

} // namespace

Command parseCommand(std::wstring_view name) {
    if (equalsInsensitive(name, L"play-pause")) return Command::PlayPause;
    if (equalsInsensitive(name, L"next")) return Command::Next;
    if (equalsInsensitive(name, L"previous")) return Command::Previous;
    if (equalsInsensitive(name, L"mini")) return Command::Mini;
    return Command::None;
}

const wchar_t* commandName(Command c) {
    switch (c) {
        case Command::PlayPause: return L"play-pause";
        case Command::Next: return L"next";
        case Command::Previous: return L"previous";
        case Command::Mini: return L"mini";
        default: return L"";
    }
}

Command commandFromArgs(const wchar_t* commandLine) {
    if (!commandLine || !*commandLine) return Command::None;
    int argc = 0;
    LPWSTR* argv = ::CommandLineToArgvW(commandLine, &argc);
    if (!argv) return Command::None;
    Command result = Command::None;
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::wcscmp(argv[i], L"--command") == 0) {
            result = parseCommand(argv[i + 1]);
            break;
        }
    }
    ::LocalFree(argv);
    return result;
}

bool forwardCommand(Command c, const wchar_t* windowClass) {
    if (c == Command::None) return false;
    const UINT msg = ::RegisterWindowMessageW(kCommandMessage);
    if (msg == 0) return false;
    HWND target = ::FindWindowW(windowClass, nullptr);
    if (!target) target = ::FindWindowExW(nullptr, nullptr, windowClass, nullptr);
    if (!target) return false;
    if (c == Command::Mini) {
        DWORD pid = 0;
        ::GetWindowThreadProcessId(target, &pid);
        if (pid) ::AllowSetForegroundWindow(pid);
    }
    return ::PostMessageW(target, msg, static_cast<WPARAM>(c), 0) != FALSE;
}

bool registrationAllowed() {
    return !ot::core::AppPaths::isSandboxDataDir();
}

std::filesystem::path currentExe() {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = ::GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (n == 0) return {};
        if (n < buf.size()) {
            buf.resize(n);
            break;
        }
        buf.resize(buf.size() * 2);
    }
    return fs::path(buf);
}

std::filesystem::path shellDir() {
    return ot::core::AppPaths::get().base / L"shell";
}

bool writeIfChanged(const std::filesystem::path& path, const std::vector<uint8_t>& bytes) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if (fs::exists(path, ec) && !ec) {
        std::ifstream existing(path, std::ios::binary | std::ios::ate);
        if (existing) {
            const auto sz = existing.tellg();
            if (sz == static_cast<std::streamoff>(bytes.size())) {
                std::vector<uint8_t> buf(bytes.size());
                existing.seekg(0);
                if (existing.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size())) &&
                    buf == bytes)
                    return false;
            }
        }
    }
    const fs::path tmp = path.wstring() + L".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (!out) {
            out.close();
            fs::remove(tmp, ec);
            return false;
        }
    }
    if (!::MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

bool setProcessAppId() {
    if (!registrationAllowed()) return false;
    return SUCCEEDED(::SetCurrentProcessExplicitAppUserModelID(kAppUserModelId));
}

void setWindowIdentity(HWND hwnd, std::wstring_view exePath) {
    if (!registrationAllowed() || !hwnd || !::IsWindow(hwnd)) return;
    ComPtr<IPropertyStore> store;
    if (FAILED(::SHGetPropertyStoreForWindow(hwnd, IID_PPV_ARGS(&store)))) return;
    setPropString(store.Get(), PKEY_AppUserModel_ID, kAppUserModelId);
    const fs::path exe = exePath.empty() ? currentExe() : fs::path(exePath);
    if (!exe.empty()) {
        setPropString(store.Get(), PKEY_AppUserModel_RelaunchCommand, L"\"" + exe.wstring() + L"\"");
        setPropString(store.Get(), PKEY_AppUserModel_RelaunchDisplayNameResource, L"OmniTune");
        setPropString(store.Get(), PKEY_AppUserModel_RelaunchIconResource, exe.wstring() + L",0");
    }
}

void clearWindowIdentity(HWND hwnd) {
    if (!hwnd || !::IsWindow(hwnd)) return;
    ComPtr<IPropertyStore> store;
    if (FAILED(::SHGetPropertyStoreForWindow(hwnd, IID_PPV_ARGS(&store)))) return;
    setPropEmpty(store.Get(), PKEY_AppUserModel_ID);
    setPropEmpty(store.Get(), PKEY_AppUserModel_RelaunchCommand);
    setPropEmpty(store.Get(), PKEY_AppUserModel_RelaunchDisplayNameResource);
    setPropEmpty(store.Get(), PKEY_AppUserModel_RelaunchIconResource);
}

bool writeIdentityKey(HKEY root, std::wstring_view subKey, std::wstring_view displayName,
                      const std::filesystem::path& iconPng, std::string* error) {
    if (root == HKEY_CURRENT_USER && !registrationAllowed() &&
        equalsInsensitive(subKey, std::wstring(L"Software\\Classes\\AppUserModelId\\") + kAppUserModelId)) {
        return true;
    }
    if (!setRegistryString(root, subKey, L"DisplayName", displayName, error)) return false;
    if (!iconPng.empty() && !setRegistryString(root, subKey, L"IconUri", iconPng.wstring(), error)) return false;
    return true;
}

bool removeRegistryTreeIfPresent(HKEY root, std::wstring_view subKey) {
    const std::wstring keyName(subKey);
    const LSTATUS st = ::RegDeleteTreeW(root, keyName.c_str());
    return st == ERROR_SUCCESS || st == ERROR_FILE_NOT_FOUND || st == ERROR_PATH_NOT_FOUND;
}

void registerIdentity(const std::filesystem::path& exe) {
    if (!registrationAllowed()) return;
    ComScope com;
    const fs::path pngPath = shellDir() / L"OmniTune.png";
    const auto pixels = renderAppIcon(256, kDefaultAccentRgb);
    const auto png = pngFromArgb(pixels, 256);
    if (!png.empty()) writeIfChanged(pngPath, png);

    std::error_code ec;
    const std::wstring subKey = std::wstring(L"Software\\Classes\\AppUserModelId\\") + kAppUserModelId;
    std::string err;
    writeIdentityKey(HKEY_CURRENT_USER, subKey, L"OmniTune", fs::exists(pngPath, ec) ? pngPath : fs::path{}, &err);

    // Ensure Start Menu shortcut exists cleanly with OmniTune.Desktop AUMID when launched from an installed location
    wchar_t* programs = nullptr;
    if (SUCCEEDED(::SHGetKnownFolderPath(FOLDERID_Programs, 0, nullptr, &programs)) && programs && !exe.empty()) {
        const fs::path lnk = fs::path(programs) / L"OmniTune.lnk";
        if (!fs::exists(lnk, ec) || !ot::setup::shortcutTargets(lnk, exe)) {
            std::string scErr;
            ot::setup::createShortcut(lnk, exe, scErr);
        }
    }
    if (programs) ::CoTaskMemFree(programs);
}

bool systemUsesLightTheme() {
    DWORD value = 0;
    DWORD size = sizeof(value);
    const LSTATUS st = ::RegGetValueW(
        HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size);
    return st == ERROR_SUCCESS && value != 0;
}

uint32_t glyphColor(bool lightSurface) {
    return lightSurface ? 0x1A1A1Au : 0xFFFFFFu;
}

std::vector<uint32_t> renderGlyph(std::string_view name, int px, uint32_t rgb) {
    if (px <= 0 || px > 256 || name.empty()) return {};
    static constexpr int kSizesAsc[] = {12, 16, 20, 24};
    std::string_view svg;
    for (int sz : kSizesAsc) {
        if (sz < px && sz != 24) continue;
        svg = ot::core::resources::load(widenAscii("icons/" + std::to_string(sz) + "/" + std::string(name) + ".svg"));
        if (!svg.empty()) break;
    }
    if (svg.empty()) {
        static constexpr int kSizesDesc[] = {24, 20, 16, 12};
        for (int sz : kSizesDesc) {
            svg = ot::core::resources::load(widenAscii("icons/" + std::to_string(sz) + "/" + std::string(name) + ".svg"));
            if (!svg.empty()) break;
        }
    }
    if (svg.empty()) return {};
    std::vector<uint32_t> argb(static_cast<std::size_t>(px) * px);
    const bool ok = rasterizeSvg(svg, px, [&](const BYTE* pixels, std::size_t stride) {
        for (int y = 0; y < px; ++y) {
            for (int x = 0; x < px; ++x) {
                const uint32_t a = pixels[static_cast<std::size_t>(y) * stride + static_cast<std::size_t>(x) * 4 + 3];
                if (a == 0) {
                    argb[static_cast<std::size_t>(y) * px + x] = 0;
                } else {
                    const uint32_t r = (((rgb >> 16) & 0xFFu) * a) / 255u;
                    const uint32_t g = (((rgb >> 8) & 0xFFu) * a) / 255u;
                    const uint32_t b = ((rgb & 0xFFu) * a) / 255u;
                    argb[static_cast<std::size_t>(y) * px + x] = (a << 24) | (r << 16) | (g << 8) | b;
                }
            }
        }
    });
    return ok ? argb : std::vector<uint32_t>{};
}

std::vector<uint32_t> decodeEmbeddedPngScaled(std::wstring_view resourceName, int px) {
    if (px <= 0 || px > 512) return {};
    const std::string_view rawPng = ot::core::resources::load(resourceName);
    if (rawPng.empty()) return {};
    ComScope com;
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(::CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))))
        return {};
    ComPtr<IWICStream> stream;
    if (FAILED(wic->CreateStream(&stream))) return {};
    if (FAILED(stream->InitializeFromMemory(reinterpret_cast<BYTE*>(const_cast<char*>(rawPng.data())),
                                            static_cast<DWORD>(rawPng.size()))))
        return {};
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder)))
        return {};
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame))) return {};
    ComPtr<IWICBitmapScaler> scaler;
    if (FAILED(wic->CreateBitmapScaler(&scaler))) return {};
    if (FAILED(scaler->Initialize(frame.Get(), static_cast<UINT>(px), static_cast<UINT>(px),
                                  WICBitmapInterpolationModeHighQualityCubic)))
        return {};
    ComPtr<IWICFormatConverter> converter;
    if (FAILED(wic->CreateFormatConverter(&converter))) return {};
    if (FAILED(converter->Initialize(scaler.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr,
                                     0.0, WICBitmapPaletteTypeCustom)))
        return {};
    std::vector<uint32_t> argb(static_cast<std::size_t>(px) * px);
    if (FAILED(converter->CopyPixels(nullptr, static_cast<UINT>(px * 4),
                                     static_cast<UINT>(argb.size() * sizeof(uint32_t)),
                                     reinterpret_cast<BYTE*>(argb.data()))))
        return {};
    return argb;
}

std::vector<uint32_t> renderAppIcon(int px, uint32_t /*accentRgb*/) {
    if (px <= 0 || px > 512) return {};
    // Use the exact canonical OmniTune installer icon (cropped & multi-DPI ready).
    if (auto argb = decodeEmbeddedPngScaled(L"logo/omnitune-icon.png", px); !argb.empty()) {
        return argb;
    }
    std::string_view rawSvg = ot::core::resources::load(L"logo/app-icon.svg");
    if (rawSvg.empty()) return {};
    std::vector<uint32_t> argb(static_cast<std::size_t>(px) * px);
    const bool ok = rasterizeSvg(rawSvg, px, [&](const BYTE* pixels, std::size_t stride) {
        for (int y = 0; y < px; ++y) {
            for (int x = 0; x < px; ++x) {
                const BYTE* p = pixels + static_cast<std::size_t>(y) * stride + static_cast<std::size_t>(x) * 4;
                argb[static_cast<std::size_t>(y) * px + x] =
                    (static_cast<uint32_t>(p[3]) << 24) | (static_cast<uint32_t>(p[2]) << 16) |
                    (static_cast<uint32_t>(p[1]) << 8) | static_cast<uint32_t>(p[0]);
            }
        }
    });
    return ok ? argb : std::vector<uint32_t>{};
}

std::vector<uint8_t> pngFromArgb(const std::vector<uint32_t>& argb, int px) {
    if (px <= 0 || argb.size() != static_cast<std::size_t>(px) * px) return {};
    ComScope com;
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICBitmap> bmp;
    if (FAILED(::CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))))
        return {};
    std::vector<uint32_t> copy = argb;
    if (FAILED(wic->CreateBitmapFromMemory(static_cast<UINT>(px), static_cast<UINT>(px),
                                           GUID_WICPixelFormat32bppPBGRA, static_cast<UINT>(px * 4),
                                           static_cast<UINT>(copy.size() * 4),
                                           reinterpret_cast<BYTE*>(copy.data()), &bmp)))
        return {};
    return encodePng(wic.Get(), bmp.Get());
}

std::vector<uint8_t> squareCoverPng(std::wstring_view source, int targetPx) {
    if (source.empty()) return {};
    const auto cover = ot::gfx::CoverImageCache::get().request(source, targetPx);
    if (!cover || cover->pbgra.empty() || cover->width <= 0 || cover->height <= 0 || cover->stride <= 0) return {};
    const int side = (std::min)(cover->width, cover->height);
    const int offX = (cover->width - side) / 2;
    const int offY = (cover->height - side) / 2;
    std::vector<uint32_t> argb(static_cast<std::size_t>(side) * side);
    for (int y = 0; y < side; ++y) {
        const uint8_t* row = cover->pbgra.data() + static_cast<std::size_t>(y + offY) * cover->stride;
        for (int x = 0; x < side; ++x) {
            const uint8_t* p = row + (x + offX) * 4;
            argb[static_cast<std::size_t>(y) * side + x] =
                (static_cast<uint32_t>(p[3]) << 24) | (static_cast<uint32_t>(p[2]) << 16) |
                (static_cast<uint32_t>(p[1]) << 8) | static_cast<uint32_t>(p[0]);
        }
    }
    return pngFromArgb(argb, side);
}

HICON makeIcon(const std::vector<uint32_t>& argb, int px) {
    if (px <= 0 || argb.size() != static_cast<std::size_t>(px) * px) return nullptr;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = px;
    bi.bmiHeader.biHeight = -px;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    const HBITMAP color = ::CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!color || !bits) {
        if (color) ::DeleteObject(color);
        return nullptr;
    }
    std::memcpy(bits, argb.data(), argb.size() * sizeof(uint32_t));
    const std::vector<uint8_t> zeros(static_cast<std::size_t>((px + 15) / 16) * 2 * px, 0);
    const HBITMAP mask = ::CreateBitmap(px, px, 1, 1, zeros.data());
    ICONINFO info{TRUE, 0, 0, mask, color};
    const HICON icon = mask ? ::CreateIconIndirect(&info) : nullptr;
    if (mask) ::DeleteObject(mask);
    ::DeleteObject(color);
    return icon;
}

HICON appIcon(int px, uint32_t accentRgb) {
    if (auto argb = renderAppIcon(px, accentRgb); !argb.empty()) {
        if (HICON icon = makeIcon(argb, px)) return icon;
    }
    return static_cast<HICON>(::LoadImageW(::GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON, px, px,
                                           LR_DEFAULTCOLOR));
}

HICON trayMarkIcon(int px, uint32_t rgb) {
    if (px <= 0 || px > 256) return nullptr;
    if (auto src = decodeEmbeddedPngScaled(L"logo/omnitune-icon.png", px); !src.empty()) {
        std::vector<uint32_t> argb(src.size(), 0);
        for (std::size_t i = 0; i < src.size(); ++i) {
            const uint32_t p = src[i];
            const uint32_t sa = (p >> 24) & 0xFFu;
            if (sa < 20u) continue;
            const uint32_t sr = ((p >> 16) & 0xFFu) * 255u / sa;
            const uint32_t sg = ((p >> 8) & 0xFFu) * 255u / sa;
            const uint32_t sb = (p & 0xFFu) * 255u / sa;
            const uint32_t lum = (std::max)({sr, sg, sb});
            if (lum <= 34u) continue;
            const double norm = std::clamp((static_cast<double>(lum) - 34.0) / 140.0, 0.0, 1.0);
            const uint32_t a = static_cast<uint32_t>(std::llround(norm * static_cast<double>(sa)));
            if (a == 0u) continue;
            const uint32_t r = (((rgb >> 16) & 0xFFu) * a) / 255u;
            const uint32_t g = (((rgb >> 8) & 0xFFu) * a) / 255u;
            const uint32_t b = ((rgb & 0xFFu) * a) / 255u;
            argb[i] = (a << 24) | (r << 16) | (g << 8) | b;
        }
        if (HICON icon = makeIcon(argb, px)) return icon;
    }
    const std::string_view rawSvg = ot::core::resources::load(L"logo/logo-mark.svg");
    if (rawSvg.empty()) return nullptr;
    std::vector<uint32_t> argb(static_cast<std::size_t>(px) * px);
    const bool ok = rasterizeSvg(rawSvg, px, [&](const BYTE* pixels, std::size_t stride) {
        for (int y = 0; y < px; ++y) {
            for (int x = 0; x < px; ++x) {
                const BYTE* p = pixels + static_cast<std::size_t>(y) * stride + static_cast<std::size_t>(x) * 4;
                const uint32_t lum = (static_cast<uint32_t>(p[2]) + static_cast<uint32_t>(p[1]) +
                                      static_cast<uint32_t>(p[0])) /
                                     3u;
                const uint32_t a = p[3] > 20 ? (lum > 100 ? p[3] : 0u) : 0u;
                if (a == 0) {
                    argb[static_cast<std::size_t>(y) * px + x] = 0;
                } else {
                    const uint32_t r = (((rgb >> 16) & 0xFFu) * a) / 255u;
                    const uint32_t g = (((rgb >> 8) & 0xFFu) * a) / 255u;
                    const uint32_t b = ((rgb & 0xFFu) * a) / 255u;
                    argb[static_cast<std::size_t>(y) * px + x] = (a << 24) | (r << 16) | (g << 8) | b;
                }
            }
        }
    });
    return ok ? makeIcon(argb, px) : nullptr;
}

std::vector<uint8_t> icoFile(const std::vector<IcoImage>& images) {
    std::vector<uint8_t> out;
    if (images.empty()) return out;
    auto put16 = [&](std::size_t v) {
        out.push_back(static_cast<uint8_t>(v & 0xFF));
        out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    };
    auto put32 = [&](std::size_t v) {
        put16(v & 0xFFFF);
        put16((v >> 16) & 0xFFFF);
    };
    auto maskStride = [](int px) { return static_cast<std::size_t>((px + 31) / 32) * 4; };
    auto imageBytes = [&](const IcoImage& im) {
        return 40 + static_cast<std::size_t>(im.px) * im.px * 4 + maskStride(im.px) * static_cast<std::size_t>(im.px);
    };
    put16(0);
    put16(1);
    put16(images.size());
    std::size_t offset = 6 + 16 * images.size();
    for (const auto& im : images) {
        out.push_back(static_cast<uint8_t>(im.px >= 256 ? 0 : im.px));
        out.push_back(static_cast<uint8_t>(im.px >= 256 ? 0 : im.px));
        out.push_back(0);
        out.push_back(0);
        put16(1);
        put16(32);
        const std::size_t bytes = imageBytes(im);
        put32(bytes);
        put32(offset);
        offset += bytes;
    }
    for (const auto& im : images) {
        put32(40);
        put32(static_cast<std::size_t>(im.px));
        put32(static_cast<std::size_t>(im.px) * 2);
        put16(1);
        put16(32);
        put32(0);
        put32(static_cast<std::size_t>(im.px) * im.px * 4);
        put32(0);
        put32(0);
        put32(0);
        put32(0);
        for (int y = im.px - 1; y >= 0; --y) {
            for (int x = 0; x < im.px; ++x) {
                put32(im.argb[static_cast<std::size_t>(y) * im.px + x]);
            }
        }
        const std::size_t ms = maskStride(im.px);
        out.insert(out.end(), ms * static_cast<std::size_t>(im.px), 0);
    }
    return out;
}

WindowIcon::~WindowIcon() {
    if (hwnd_ && ::IsWindow(hwnd_) && (big_ || small_)) {
        ::SendMessageW(hwnd_, WM_SETICON, ICON_BIG, 0);
        ::SendMessageW(hwnd_, WM_SETICON, ICON_SMALL, 0);
    }
    if (big_) ::DestroyIcon(big_);
    if (small_) ::DestroyIcon(small_);
}

void WindowIcon::apply(uint32_t rgb) {
    rgb &= 0xFFFFFFu;
    if (!hwnd_ || !::IsWindow(hwnd_)) return;
    const UINT dpi = ::GetDpiForWindow(hwnd_);
    if (rgb == rgb_ && dpi == dpi_ && big_) return;
    const int bigPx = ::GetSystemMetricsForDpi(SM_CXICON, dpi ? dpi : 96);
    const int smallPx = ::GetSystemMetricsForDpi(SM_CXSMICON, dpi ? dpi : 96);
    const HICON bigIcon = appIcon(bigPx, rgb);
    const HICON smallIcon = appIcon(smallPx, rgb);
    if (!bigIcon || !smallIcon) {
        if (bigIcon) ::DestroyIcon(bigIcon);
        if (smallIcon) ::DestroyIcon(smallIcon);
        return;
    }
    ::SendMessageW(hwnd_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(bigIcon));
    ::SendMessageW(hwnd_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(smallIcon));
    if (big_) ::DestroyIcon(big_);
    if (small_) ::DestroyIcon(small_);
    big_ = bigIcon;
    small_ = smallIcon;
    rgb_ = rgb;
    dpi_ = dpi;
}

std::vector<JumpTask> jumpTasks() {
    return {
        {Command::PlayPause, L"Play / Pause", "play"},
        {Command::Next, L"Next", "next"},
        {Command::Previous, L"Previous", "prev"},
        {Command::Mini, L"Mini player", "mini-player"},
    };
}

bool writeJumpListIcons(bool lightTheme, const std::filesystem::path& iconDir) {
    std::error_code ec;
    fs::create_directories(iconDir, ec);
    if (ec) return false;
    const uint32_t rgb = glyphColor(lightTheme);
    const wchar_t* themeTag = lightTheme ? L"light" : L"dark";
    bool anyWritten = false;
    for (const auto& task : jumpTasks()) {
        std::vector<IcoImage> images;
        for (int px : kTaskIconSizes) {
            if (auto argb = renderGlyph(task.glyph, px, rgb); !argb.empty()) {
                images.push_back({px, std::move(argb)});
            }
        }
        if (images.empty()) continue;
        const fs::path iconFile = iconDir / (std::wstring(commandName(task.command)) + L"-" + themeTag + L".ico");
        writeIfChanged(iconFile, icoFile(images));
        anyWritten = anyWritten || fs::exists(iconFile, ec);
    }
    return anyWritten;
}

bool buildJumpList(const std::filesystem::path& exe, bool lightTheme, const std::filesystem::path& iconDirOverride) {
    if (!registrationAllowed()) return false;
    if (exe.empty()) return false;
    ComScope com;
    const fs::path iconDir = iconDirOverride.empty() ? shellDir() : iconDirOverride;
    writeJumpListIcons(lightTheme, iconDir);
    const wchar_t* themeTag = lightTheme ? L"light" : L"dark";

    ComPtr<ICustomDestinationList> list;
    ComPtr<IObjectCollection> collection;
    UINT slots = 0;
    ComPtr<IObjectArray> removed;
    HRESULT hr = ::CoCreateInstance(CLSID_DestinationList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&list));
    if (SUCCEEDED(hr)) hr = list->SetAppID(kAppUserModelId);
    if (SUCCEEDED(hr)) hr = list->BeginList(&slots, IID_PPV_ARGS(&removed));
    if (SUCCEEDED(hr)) hr = ::CoCreateInstance(CLSID_EnumerableObjectCollection, nullptr, CLSCTX_INPROC_SERVER,
                                               IID_PPV_ARGS(&collection));
    if (FAILED(hr)) return false;

    const auto tasks = jumpTasks();
    std::error_code ec;
    for (std::size_t idx = 0; idx < tasks.size() && SUCCEEDED(hr); ++idx) {
        const auto& task = tasks[idx];
        if (task.command == Command::Mini) {
            ComPtr<IShellLinkW> sep;
            ComPtr<IPropertyStore> sepProps;
            PROPVARIANT pv{};
            ::InitPropVariantFromBoolean(TRUE, &pv);
            hr = ::CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&sep));
            if (SUCCEEDED(hr)) hr = sep.As(&sepProps);
            if (SUCCEEDED(hr)) hr = sepProps->SetValue(PKEY_AppUserModel_IsDestListSeparator, pv);
            ::PropVariantClear(&pv);
            if (SUCCEEDED(hr)) hr = sepProps->Commit();
            if (SUCCEEDED(hr)) hr = collection->AddObject(sep.Get());
            if (FAILED(hr)) break;
        }
        const fs::path icon = iconDir / (std::wstring(commandName(task.command)) + L"-" + themeTag + L".ico");
        const bool haveIcon = fs::exists(icon, ec);
        ComPtr<IShellLinkW> link;
        ComPtr<IPropertyStore> props;
        hr = ::CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link));
        if (SUCCEEDED(hr)) hr = link->SetPath(exe.c_str());
        if (SUCCEEDED(hr)) hr = link->SetWorkingDirectory(exe.parent_path().c_str());
        if (SUCCEEDED(hr)) hr = link->SetArguments((std::wstring(L"--command ") + commandName(task.command)).c_str());
        if (SUCCEEDED(hr)) hr = link->SetIconLocation(haveIcon ? icon.c_str() : exe.c_str(), 0);
        if (SUCCEEDED(hr)) hr = link->SetDescription(task.title.c_str());
        if (SUCCEEDED(hr)) hr = link.As(&props);
        if (SUCCEEDED(hr)) hr = setPropString(props.Get(), PKEY_Title, task.title);
        if (SUCCEEDED(hr)) hr = props->Commit();
        if (SUCCEEDED(hr)) hr = collection->AddObject(link.Get());
    }
    ComPtr<IObjectArray> array;
    if (SUCCEEDED(hr)) hr = collection.As(&array);
    if (SUCCEEDED(hr)) hr = list->AddUserTasks(array.Get());
    if (SUCCEEDED(hr)) hr = list->CommitList();
    if (FAILED(hr)) {
        if (list) list->AbortList();
        return false;
    }
    g_jumpListLight = lightTheme ? 1 : 0;
    return true;
}

void refreshJumpList() {
    if (!registrationAllowed() || g_shuttingDown.load(std::memory_order_acquire)) return;
    const int light = systemUsesLightTheme() ? 1 : 0;
    if (g_jumpListLight.load(std::memory_order_acquire) == light) return;
    spawnShellWorker([exe = currentExe(), light = (light != 0)] {
        if (g_shuttingDown.load(std::memory_order_acquire)) return;
        buildJumpList(exe, light);
    });
}

Progress progressFor(const ProgressInput& in) {
    Progress p;
    if (!in.enabled || !in.hasTrack || in.live) return p;
    auto withValue = [&](TBPFLAG flag) {
        p.flag = flag;
        p.total = 1000;
        if (in.durationMs > 0) {
            p.completed = static_cast<ULONGLONG>(std::clamp<int64_t>(in.positionMs * 1000 / in.durationMs, 0, 1000));
        }
        return p;
    };
    switch (in.status) {
        case PlayStatus::Idle: break;
        case PlayStatus::Resolving:
        case PlayStatus::Buffering:
            if (in.positionMs <= 0 || in.durationMs <= 0) p.flag = TBPF_INDETERMINATE;
            else withValue(TBPF_NORMAL);
            break;
        case PlayStatus::Playing:
            if (in.durationMs > 0) withValue(TBPF_NORMAL);
            break;
        case PlayStatus::Paused:
            if (in.durationMs > 0 && in.positionMs > 0) withValue(TBPF_PAUSED);
            break;
        case PlayStatus::Error:
            if (in.recentError) {
                withValue(TBPF_ERROR);
                if (in.durationMs <= 0 || p.completed == 0) p.completed = 1000;
            }
            break;
    }
    return p;
}

std::array<ThumbBar::Button, 3> ThumbBar::describe(const State& s) {
    return {{
        {kIdPrevious, Command::Previous, "prev", L"Previous", s.hasTrack},
        {kIdPlayPause, Command::PlayPause, s.playing ? "pause" : "play", s.playing ? L"Pause" : L"Play", s.hasTrack},
        {kIdNext, Command::Next, "next", L"Next", s.hasTrack && s.canNext},
    }};
}

ThumbBar::ThumbBar(HWND hwnd) : hwnd_(hwnd) {
    buttonCreatedMsg_ = ::RegisterWindowMessageW(L"TaskbarButtonCreated");
    if (hwnd_ && buttonCreatedMsg_) ::ChangeWindowMessageFilterEx(hwnd_, buttonCreatedMsg_, MSGFLT_ALLOW, nullptr);
    // Do not allow arbitrary WM_COMMAND messages across UIPI boundaries.
}

ThumbBar::~ThumbBar() {
    for (HICON icon : icons_) {
        if (icon) ::DestroyIcon(icon);
    }
}

bool ThumbBar::handleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    if (buttonCreatedMsg_ && msg == buttonCreatedMsg_) {
        add();
        return true;
    }
    if (msg == WM_COMMAND && HIWORD(wp) == THBN_CLICKED) {
        for (const auto& b : describe(state_)) {
            if (b.id != LOWORD(wp)) continue;
            if (const auto fn = onCommand) fn(b.command);
            return true;
        }
        return false;
    }
    if (msg == WM_DPICHANGED) {
        renderIcons(LOWORD(wp));
    } else if (msg == WM_SETTINGCHANGE && lp &&
               ::CompareStringOrdinal(reinterpret_cast<LPCWSTR>(lp), -1, L"ImmersiveColorSet", -1, TRUE) ==
                   CSTR_EQUAL) {
        renderIcons(::GetDpiForWindow(hwnd_));
    }
    return false;
}

void ThumbBar::setProgress(const Progress& p) {
    if (p == progress_) return;
    const bool flagChanged = p.flag != progress_.flag;
    progress_ = p;
    if (!taskbar_) return;
    if (flagChanged) applyProgress();
    else if (p.flag == TBPF_NORMAL || p.flag == TBPF_PAUSED || p.flag == TBPF_ERROR)
        taskbar_->SetProgressValue(hwnd_, p.completed, p.total);
}

void ThumbBar::applyProgress() {
    if (!taskbar_) return;
    if (progress_.flag == TBPF_NORMAL || progress_.flag == TBPF_PAUSED || progress_.flag == TBPF_ERROR)
        taskbar_->SetProgressValue(hwnd_, progress_.completed, progress_.total);
    taskbar_->SetProgressState(hwnd_, progress_.flag);
}

void ThumbBar::setState(const State& s) {
    if (s == state_) return;
    state_ = s;
    update();
}

std::array<THUMBBUTTON, 3> ThumbBar::buttons() const {
    std::array<THUMBBUTTON, 3> out{};
    const auto desc = describe(state_);
    for (std::size_t i = 0; i < desc.size(); ++i) {
        THUMBBUTTON& t = out[i];
        t.dwMask = THB_ICON | THB_TOOLTIP | THB_FLAGS;
        t.iId = desc[i].id;
        for (std::size_t g = 0; g < std::size(kThumbGlyphs); ++g) {
            if (std::strcmp(kThumbGlyphs[g], desc[i].glyph) == 0) t.hIcon = icons_[g];
        }
        ::wcsncpy_s(t.szTip, desc[i].tooltip, _TRUNCATE);
        t.dwFlags = desc[i].enabled ? THBF_ENABLED : THBF_DISABLED;
    }
    return out;
}

void ThumbBar::add() {
    added_ = false;
    taskbar_.Reset();
    ComPtr<ITaskbarList3> taskbar;
    HRESULT hr = ::CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&taskbar));
    if (SUCCEEDED(hr)) hr = taskbar->HrInit();
    if (FAILED(hr)) return;
    renderIcons(::GetDpiForWindow(hwnd_));
    auto b = buttons();
    hr = taskbar->ThumbBarAddButtons(hwnd_, static_cast<UINT>(b.size()), b.data());
    if (FAILED(hr)) hr = taskbar->ThumbBarUpdateButtons(hwnd_, static_cast<UINT>(b.size()), b.data());
    taskbar_ = std::move(taskbar);
    added_ = SUCCEEDED(hr);
    updateFailureLogged_ = false;
    applyProgress();
}

void ThumbBar::update() {
    if (!added_ || !taskbar_) return;
    auto b = buttons();
    const HRESULT hr = taskbar_->ThumbBarUpdateButtons(hwnd_, static_cast<UINT>(b.size()), b.data());
    if (FAILED(hr) && !updateFailureLogged_) {
        updateFailureLogged_ = true;
        ot::core::Log::warn("WinShell", "ThumbBarUpdateButtons failed");
    }
}

bool ThumbBar::renderIcons(UINT dpi) {
    const int px = ::GetSystemMetricsForDpi(SM_CXSMICON, dpi ? dpi : USER_DEFAULT_SCREEN_DPI);
    const bool light = systemUsesLightTheme();
    if (px == iconPx_ && light == iconLight_ && icons_[0]) return false;
    std::array<HICON, 4> fresh{};
    for (std::size_t i = 0; i < fresh.size(); ++i) {
        fresh[i] = makeIcon(renderGlyph(kThumbGlyphs[i], px, glyphColor(light)), px);
    }
    const auto old = icons_;
    icons_ = fresh;
    iconPx_ = px;
    iconLight_ = light;
    update();
    for (HICON icon : old) {
        if (icon) ::DestroyIcon(icon);
    }
    return true;
}

void initWinShell() {
    if (!registrationAllowed() || g_shuttingDown.load(std::memory_order_acquire)) return;
    const bool light = systemUsesLightTheme();
    spawnShellWorker([exe = currentExe(), light] {
        if (g_shuttingDown.load(std::memory_order_acquire)) return;
        ComScope com;
        registerIdentity(exe);
        if (g_shuttingDown.load(std::memory_order_acquire)) return;
        buildJumpList(exe, light);
    });
}

void shutdownWinShell() {
    g_shuttingDown.store(true, std::memory_order_release);
    std::vector<ShellTask> toJoin;
    {
        std::lock_guard<std::mutex> lock(g_shellWorkersMu);
        toJoin.swap(g_shellWorkers);
    }
    for (auto& task : toJoin) {
        if (task.thread.joinable()) task.thread.join();
    }
}

} // namespace ot::winshell
