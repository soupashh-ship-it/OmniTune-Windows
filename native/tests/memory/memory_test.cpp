#include "TestHarness.h"
#include "gfx/Acrylic.h"
#include "gfx/CoverImageCache.h"
#include "gfx/Device.h"
#include "gfx/Renderer.h"
#include "gfx/TextShape.h"
#include "gfx/Window.h"

#include <wincodec.h>
#include <wrl/client.h>

#include <atomic>
#include <filesystem>
#include <vector>

using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;
using namespace ot::gfx;

namespace {

std::vector<uint8_t> makeSolidPng(uint8_t r, uint8_t g, uint8_t b, int w = 64, int h = 64) {
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IStream> stream;
    ComPtr<IWICBitmapEncoder> enc;
    ComPtr<IWICBitmapFrameEncode> frame;
    if (FAILED(::CoInitializeEx(nullptr, COINIT_MULTITHREADED)) &&
        FAILED(::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) {
        return {};
    }
    if (FAILED(::CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) ||
        FAILED(::CreateStreamOnHGlobal(nullptr, TRUE, &stream)) ||
        FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) ||
        FAILED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache)) ||
        FAILED(enc->CreateNewFrame(&frame, nullptr)) || FAILED(frame->Initialize(nullptr)) ||
        FAILED(frame->SetSize(static_cast<UINT>(w), static_cast<UINT>(h)))) {
        return {};
    }
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(frame->SetPixelFormat(&fmt))) return {};
    std::vector<uint8_t> px(static_cast<size_t>(w) * h * 4);
    for (int i = 0; i < w * h; ++i) {
        px[i * 4 + 0] = b;
        px[i * 4 + 1] = g;
        px[i * 4 + 2] = r;
        px[i * 4 + 3] = 255;
    }
    if (FAILED(frame->WritePixels(static_cast<UINT>(h), static_cast<UINT>(w * 4), static_cast<UINT>(px.size()), px.data())) ||
        FAILED(frame->Commit()) || FAILED(enc->Commit())) {
        return {};
    }
    STATSTG st{};
    LARGE_INTEGER zero{};
    if (FAILED(stream->Seek(zero, STREAM_SEEK_SET, nullptr)) || FAILED(stream->Stat(&st, STATFLAG_NONAME))) return {};
    std::vector<uint8_t> out(static_cast<size_t>(st.cbSize.QuadPart));
    ULONG read = 0;
    if (FAILED(stream->Read(out.data(), static_cast<ULONG>(out.size()), &read))) return {};
    out.resize(read);
    return out;
}

void testCoverBucketsFrameShieldExpiryAndRetry() {
    EXPECT_EQ(CoverImageCache::normalizeBucket(1), 64);
    EXPECT_EQ(CoverImageCache::normalizeBucket(64), 64);
    EXPECT_EQ(CoverImageCache::normalizeBucket(65), 128);
    EXPECT_EQ(CoverImageCache::normalizeBucket(192), 192);
    EXPECT_EQ(CoverImageCache::normalizeBucket(1024), 1024);
    EXPECT_EQ(CoverImageCache::normalizeBucket(1400), 1280);
    EXPECT_EQ(CoverImageCache::kDefaultBudgetBytes, 64u * 1024 * 1024);

    const fs::path tmpDir = fs::temp_directory_path() /
                            (L"ot_memory_test_" + std::to_wstring(::GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);

    auto& cache = CoverImageCache::get();
    cache.clear();
    cache.setDiskCacheDirForTests(tmpDir);

    double fakeNowMs = 1000.0;
    cache.setNowMsForTests([&] { return fakeNowMs; });

    const auto png = makeSolidPng(210, 70, 90, 64, 64);
    EXPECT(!png.empty());
    std::atomic<int> httpCalls{0};
    std::atomic<int> statusToReturn{200};
    cache.setHttpFetcherForTests([&](std::string_view) -> ot::core::HttpResponse {
        ++httpCalls;
        ot::core::HttpResponse r;
        r.status = statusToReturn.load();
        if (r.status == 200) {
            r.contentType = "image/png";
            r.body.assign(reinterpret_cast<const char*>(png.data()), png.size());
        }
        return r;
    });

    // Decode 2 entries; current-frame Shield prevents keepVisible trim from dropping active textures.
    cache.beginScope();
    cache.beginFrame();
    auto a = cache.decodeNow(L"https://i.scdn.co/image/mem_a", 64);
    auto b = cache.decodeNow(L"https://i.scdn.co/image/mem_b", 64);
    EXPECT(a != nullptr && b != nullptr);
    EXPECT_EQ(cache.entryCount(), 2u);

    // Budget = 1 byte with keepVisible=true stops at entries painted in last 2 frames.
    cache.trim(1, true);
    EXPECT_EQ(cache.entryCount(), 2u);

    // Advance 4 frames (> 2 frame shield) -> trim(1, true) now evicts.
    for (int i = 0; i < 4; ++i) cache.beginFrame();
    cache.trim(1, true);
    EXPECT_EQ(cache.entryCount(), 0u);

    // Scope + 20s idle expiry: current and previous scope survive, >=2 scopes behind & >20s expire.
    cache.beginScope();
    fakeNowMs = 5000.0;
    EXPECT(cache.decodeNow(L"https://i.scdn.co/image/mem_scope1", 64) != nullptr);
    cache.beginScope();   // still within scope + 1 >= currentScope
    fakeNowMs = 26000.0;
    cache.expire(CoverImageCache::kDefaultIdleMs);
    EXPECT_EQ(cache.entryCount(), 1u);
    cache.beginScope();   // now scope + 1 < currentScope AND idle > 20s
    cache.expire(CoverImageCache::kDefaultIdleMs);
    EXPECT_EQ(cache.entryCount(), 0u);

    // Transient failure backoff (30s base) vs permanent 404 (600s base).
    statusToReturn = 503;
    httpCalls = 0;
    EXPECT(cache.decodeNow(L"https://i.scdn.co/image/transient", 64) == nullptr);
    EXPECT_EQ(httpCalls.load(), 1);
    EXPECT(cache.request(L"https://i.scdn.co/image/transient", 64) == nullptr);
    EXPECT_EQ(httpCalls.load(), 1);   // suppressed during 30s backoff

    statusToReturn = 404;
    EXPECT(cache.decodeNow(L"https://i.scdn.co/image/missing404", 64) == nullptr);
    fakeNowMs += 31'000.0;   // > 30s transient retry allowed, < 600s permanent still blocked
    statusToReturn = 200;
    EXPECT(cache.request(L"https://i.scdn.co/image/missing404", 64) == nullptr);

    // Automatic LRU eviction when decoded entries exceed configured budget across frames.
    cache.clear();
    statusToReturn = 200;
    cache.setBudgetBytes(40u * 1024);
    for (int i = 0; i < 6; ++i) {
        cache.beginFrame();
        const std::wstring url = L"https://i.scdn.co/image/lru_" + std::to_wstring(i);
        EXPECT(cache.decodeNow(url, 64) != nullptr);
    }
    EXPECT(cache.entryCount() <= 3u);
    for (int i = 0; i < 3; ++i) cache.beginFrame();
    cache.trim(40u * 1024, true);
    EXPECT(cache.memoryBytes() <= 40u * 1024);

    // Malformed HTTP body without image signature is rejected and never cached.
    cache.setHttpFetcherForTests([&](std::string_view) -> ot::core::HttpResponse {
        ot::core::HttpResponse r;
        r.status = 200;
        r.contentType = "image/png";
        r.body = "not-an-image-payload";
        return r;
    });
    EXPECT(cache.decodeNow(L"https://i.scdn.co/image/corrupt_body", 64) == nullptr);

    cache.clear();
    cache.setNowMsForTests({});
    cache.setHttpFetcherForTests({});
    cache.setDiskCacheDirForTests({});
    cache.setBudgetBytes(CoverImageCache::kDefaultBudgetBytes);
    fs::remove_all(tmpDir, ec);
}

void testSvgCacheCapAndDeviceTrimRelease() {
    Window window;
    WindowOptions opts;
    opts.resizable = false;
    opts.customChrome = true;
    opts.postQuitOnDestroy = false;
    EXPECT(window.create(L"Memory Test Window", 640, 480, opts));

    Acrylic acrylic;
    TextShape shape;
    size_t smallCount = 0;
    size_t smallBytes = 0;
    size_t largeCount = 0;
    size_t largeBytes = 0;

    window.setPaint([&](Renderer& r) {
        r.clear({0.05f, 0.06f, 0.08f, 1.0f});
        // <= 96 px SVG builds GPU mask cache entry.
        EXPECT(r.drawEmbeddedSvg(L"icons/24/album.svg", {16.0f, 16.0f, 40.0f, 40.0f}, {1.0f, 1.0f, 1.0f, 1.0f}));
        smallCount = r.svgMaskCount();
        smallBytes = r.svgMaskBytes();

        // > 96 px SVG renders directly from ID2D1SvgDocument without caching large mask bitmaps.
        EXPECT(r.drawEmbeddedSvg(L"icons/24/album.svg", {60.0f, 16.0f, 300.0f, 256.0f}, {0.8f, 0.85f, 0.95f, 1.0f}));
        largeCount = r.svgMaskCount();
        largeBytes = r.svgMaskBytes();

        acrylic.capture(r, {100.0f, 100.0f, 320.0f, 260.0f}, {0.1f, 0.12f, 0.16f, 1.0f}, 1, 1, 100.0, true, false);
        acrylic.paint(r, {100.0f, 100.0f, 320.0f, 260.0f}, 10.0f, {0.05f, 0.06f, 0.08f, 1.0f},
                      {0.1f, 0.12f, 0.16f, 1.0f}, false);
    });

    EXPECT(window.paintOnce(false));
    EXPECT_EQ(smallCount, 1u);
    EXPECT(smallBytes > 0);
    EXPECT_EQ(largeCount, 1u);
    EXPECT_EQ(largeBytes, smallBytes);
    EXPECT(Acrylic::liveBytes() > 0);

    Device::get().trim();
    Device::get().trimPool();
    EXPECT(Device::get().ready());

    // Idle Device::release() drops GPU device and clears hooked Acrylic / Renderer caches.
    const uint64_t gen = Device::get().generation();
    Device::get().release();
    EXPECT(!Device::get().ready());
    EXPECT(Device::get().generation() > gen);
    EXPECT_EQ(window.renderer().svgMaskCount(), 0u);
    EXPECT_EQ(window.renderer().svgMaskBytes(), 0u);
    EXPECT_EQ(Acrylic::liveBytes(), 0u);

    // Next paint recovers transparently.
    EXPECT(window.paintOnce(false));
    EXPECT(Device::get().ready());
    EXPECT(window.renderer().hasSwapChain());

    acrylic.release();
    shape.release();
    window.closeNow();
}

} // namespace

int main() {
    testCoverBucketsFrameShieldExpiryAndRetry();
    testSvgCacheCapAndDeviceTrimRelease();
    return ottest::report("memory_test");
}
