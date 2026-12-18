#include "TestHarness.h"
#include "gfx/CoverImageCache.h"
#include "gfx/FrameClock.h"

#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <vector>

using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;
using namespace ot::gfx;

namespace {

fs::path tempRoot() {
    wchar_t base[MAX_PATH]{};
    ::GetTempPathW(MAX_PATH, base);
    fs::path dir = fs::path(base) / (L"omnitune_cover_test_" + std::to_wstring(::GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

std::vector<uint8_t> encodePngSolid(uint8_t r, uint8_t g, uint8_t b, int w = 16, int h = 16) {
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IStream> memStream;
    ComPtr<IWICBitmapEncoder> enc;
    ComPtr<IWICBitmapFrameEncode> frame;
    if (FAILED(::CoInitializeEx(nullptr, COINIT_MULTITHREADED)) &&
        FAILED(::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) {
        return {};
    }
    if (FAILED(::CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) ||
        FAILED(::CreateStreamOnHGlobal(nullptr, TRUE, &memStream)) ||
        FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) ||
        FAILED(enc->Initialize(memStream.Get(), WICBitmapEncoderNoCache)) ||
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
    if (FAILED(memStream->Seek(zero, STREAM_SEEK_SET, nullptr)) || FAILED(memStream->Stat(&st, STATFLAG_NONAME)))
        return {};
    std::vector<uint8_t> bytes(static_cast<size_t>(st.cbSize.QuadPart));
    ULONG read = 0;
    if (FAILED(memStream->Read(bytes.data(), static_cast<ULONG>(bytes.size()), &read))) return {};
    bytes.resize(read);
    return bytes;
}

void writeBe32(std::vector<uint8_t>& dst, uint32_t v) {
    dst.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
    dst.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    dst.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    dst.push_back(static_cast<uint8_t>(v & 0xFF));
}

void writeSynchsafe(std::vector<uint8_t>& dst, uint32_t v) {
    dst.push_back(static_cast<uint8_t>((v >> 21) & 0x7F));
    dst.push_back(static_cast<uint8_t>((v >> 14) & 0x7F));
    dst.push_back(static_cast<uint8_t>((v >> 7) & 0x7F));
    dst.push_back(static_cast<uint8_t>(v & 0x7F));
}

void testExtractAccentAlgorithm() {
    EXPECT(!extractAccent(nullptr, 10, 10, 40).has_value());

    // Monochrome/grayscale art returns nullopt so the theme accent remains in control.
    std::vector<uint8_t> gray(16 * 16 * 4);
    for (int i = 0; i < 16 * 16; ++i) {
        gray[i * 4 + 0] = 128;
        gray[i * 4 + 1] = 128;
        gray[i * 4 + 2] = 128;
        gray[i * 4 + 3] = 255;
    }
    EXPECT(!extractAccent(gray.data(), 16, 16, 64).has_value());

    // Vivid electric blue beats muted background pixels cleanly.
    std::vector<uint8_t> mixed(16 * 16 * 4);
    for (int y = 0; y < 16; ++y) {
        for (int x = 0; x < 16; ++x) {
            const size_t o = static_cast<size_t>((y * 16 + x) * 4);
            if (x < 8) {
                mixed[o + 0] = 60;
                mixed[o + 1] = 60;
                mixed[o + 2] = 60;
            } else {
                mixed[o + 0] = 240;   // vibrant blue/violet
                mixed[o + 1] = 80;
                mixed[o + 2] = 40;
            }
            mixed[o + 3] = 255;
        }
    }
    const auto acc = extractAccent(mixed.data(), 16, 16, 64);
    EXPECT(acc.has_value());
    if (acc) {
        EXPECT(acc->b > acc->r);
        EXPECT(acc->b > 0.6f);
    }
}

void testFrameClockAndLocalId3PlusHttpCoverCache() {
    const double t0 = FrameClock::nowMs();
    ::Sleep(5);
    const double t1 = FrameClock::nowMs();
    EXPECT(t1 >= t0);
    EXPECT(FrameClock::displayRefreshHz() >= 24);
    EXPECT(FrameClock::frameIntervalMs() >= 4.0 && FrameClock::frameIntervalMs() <= 34.0);
    EXPECT(FrameClock::timerIntervalMs() >= 4 && FrameClock::timerIntervalMs() <= 16);
    EXPECT_EQ(FrameClock::clampDeltaSeconds(10.0, 1000.0), 0.050f);
    EXPECT_EQ(FrameClock::clampDeltaSeconds(10.0, 10.1), 0.001f);

    const fs::path root = tempRoot();
    auto& cache = CoverImageCache::get();
    cache.clear();
    cache.setDiskCacheDirForTests(root / L"imgcache");

    // 1. Real PNG embedded inside synthetic ID3v2.3 MP3 APIC frame -> decoded + accent extracted!
    const auto png = encodePngSolid(220, 40, 90, 24, 24);   // vibrant magenta/red
    EXPECT(!png.empty());
    if (!png.empty()) {
        std::vector<uint8_t> apicBody;
        apicBody.push_back(0x00);   // ISO-8859-1
        const char mime[] = "image/png";
        apicBody.insert(apicBody.end(), mime, mime + sizeof(mime));   // includes trailing NUL
        apicBody.push_back(0x03);                                     // front cover
        apicBody.push_back(0x00);                                     // empty description
        apicBody.insert(apicBody.end(), png.begin(), png.end());

        std::vector<uint8_t> mp3 = {'I', 'D', '3', 3, 0, 0};
        const uint32_t tagBytes = static_cast<uint32_t>(10 + apicBody.size());
        writeSynchsafe(mp3, tagBytes);
        mp3.insert(mp3.end(), {'A', 'P', 'I', 'C'});
        writeBe32(mp3, static_cast<uint32_t>(apicBody.size()));
        mp3.push_back(0);
        mp3.push_back(0);
        mp3.insert(mp3.end(), apicBody.begin(), apicBody.end());

        const fs::path mp3Path = root / L"song.mp3";
        std::ofstream out(mp3Path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(mp3.data()), static_cast<std::streamsize>(mp3.size()));
        out.close();

        const auto decoded = cache.decodeNow(mp3Path.wstring(), 128);
        EXPECT(decoded != nullptr);
        if (decoded) {
            EXPECT_EQ(decoded->width, 24);
            EXPECT_EQ(decoded->height, 24);
            EXPECT(decoded->accent.has_value());
            if (decoded->accent) EXPECT(decoded->accent->r > decoded->accent->g);
        }
        EXPECT(cache.accentOf(mp3Path.wstring()).has_value());
    }

    // 2. Mocked HTTP artwork download -> disk cache -> memory cache clear -> disk reuse (no 2nd fetch).
    const auto remotePng = encodePngSolid(30, 200, 120, 20, 20);
    std::atomic<int> httpCalls{0};
    cache.setHttpFetcherForTests([&](std::string_view url) -> ot::core::HttpResponse {
        ++httpCalls;
        ot::core::HttpResponse r;
        if (url == "https://i.scdn.co/image/cover20") {
            r.status = 200;
            r.contentType = "image/png";
            r.body.assign(reinterpret_cast<const char*>(remotePng.data()), remotePng.size());
        } else {
            r.status = 404;
        }
        return r;
    });

    const auto c1 = cache.decodeNow(L"https://i.scdn.co/image/cover20", 128);
    EXPECT(c1 != nullptr);
    EXPECT_EQ(httpCalls.load(), 1);
    cache.clear();
    const auto c2 = cache.decodeNow(L"https://i.scdn.co/image/cover20", 128);
    EXPECT(c2 != nullptr);
    EXPECT_EQ(httpCalls.load(), 1);   // served from disk cache!

    // 3. Unmocked loopback URL is blocked cleanly by PublicHostGuard.
    cache.setHttpFetcherForTests({});
    EXPECT(cache.decodeNow(L"http://127.0.0.1/secret.png", 128) == nullptr);

    // 4. FLAC METADATA_BLOCK_PICTURE (type 6) embedded cover extraction.
    if (!png.empty()) {
        std::vector<uint8_t> pic;
        writeBe32(pic, 3); // front cover
        const char mime[] = "image/png";
        writeBe32(pic, static_cast<uint32_t>(sizeof(mime) - 1));
        pic.insert(pic.end(), mime, mime + sizeof(mime) - 1);
        writeBe32(pic, 0); // description len
        writeBe32(pic, 24); writeBe32(pic, 24); writeBe32(pic, 32); writeBe32(pic, 0);
        writeBe32(pic, static_cast<uint32_t>(png.size()));
        pic.insert(pic.end(), png.begin(), png.end());

        std::vector<uint8_t> flac = {'f', 'L', 'a', 'C'};
        flac.push_back(0x80 | 6); // last block + PICTURE
        flac.push_back(static_cast<uint8_t>((pic.size() >> 16) & 0xFF));
        flac.push_back(static_cast<uint8_t>((pic.size() >> 8) & 0xFF));
        flac.push_back(static_cast<uint8_t>(pic.size() & 0xFF));
        flac.insert(flac.end(), pic.begin(), pic.end());

        const fs::path flacPath = root / L"song.flac";
        std::ofstream out(flacPath, std::ios::binary);
        out.write(reinterpret_cast<const char*>(flac.data()), static_cast<std::streamsize>(flac.size()));
        out.close();

        const auto flacDecoded = cache.decodeNow(flacPath.wstring(), 128);
        EXPECT(flacDecoded != nullptr);
        if (flacDecoded) {
            EXPECT_EQ(flacDecoded->width, 24);
            EXPECT_EQ(flacDecoded->height, 24);
        }
    }

    // 5. ID3v2.2 PIC frame extraction.
    if (!png.empty()) {
        std::vector<uint8_t> picBody;
        picBody.push_back(0x00); // ISO-8859-1
        picBody.insert(picBody.end(), {'P', 'N', 'G'});
        picBody.push_back(0x03); // front cover
        picBody.push_back(0x00); // empty description
        picBody.insert(picBody.end(), png.begin(), png.end());

        std::vector<uint8_t> mp3v22 = {'I', 'D', '3', 2, 0, 0};
        writeSynchsafe(mp3v22, static_cast<uint32_t>(6 + picBody.size()));
        mp3v22.insert(mp3v22.end(), {'P', 'I', 'C'});
        mp3v22.push_back(static_cast<uint8_t>((picBody.size() >> 16) & 0xFF));
        mp3v22.push_back(static_cast<uint8_t>((picBody.size() >> 8) & 0xFF));
        mp3v22.push_back(static_cast<uint8_t>(picBody.size() & 0xFF));
        mp3v22.insert(mp3v22.end(), picBody.begin(), picBody.end());

        const fs::path v22Path = root / L"song22.mp3";
        std::ofstream out(v22Path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(mp3v22.data()), static_cast<std::streamsize>(mp3v22.size()));
        out.close();

        EXPECT(cache.decodeNow(v22Path.wstring(), 128) != nullptr);
    }

    // 6. Strict host boundary validation for high-res thumbnail URL upgrade (S1/S2 hardening).
    EXPECT_EQ(CoverImageCache::upgradeThumbUrlForTarget(
                  "https://lh3.googleusercontent.com/abc=w120-h120-l90-rj", 256),
              std::string("https://lh3.googleusercontent.com/abc=w544-h544-l90-rj"));
    EXPECT_EQ(CoverImageCache::upgradeThumbUrlForTarget(
                  "https://yt3.ggpht.com/abc=s120", 512),
              std::string("https://yt3.ggpht.com/abc=w768-h768-l90-rj"));
    EXPECT_EQ(CoverImageCache::upgradeThumbUrlForTarget(
                  "https://LH3.GOOGLEUSERCONTENT.COM/abc=w60-h60?foo=1", 256),
              std::string("https://LH3.GOOGLEUSERCONTENT.COM/abc=w544-h544-l90-rj?foo=1"));
    // Substring / lookalike / userinfo / non-http hosts MUST be left untouched.
    const std::string hostile1 = "https://evil.example/lh3.googleusercontent.com/abc=w120-h120";
    const std::string hostile2 = "https://lh3.googleusercontent.com.evil.example/abc=w120-h120";
    const std::string hostile3 = "https://user@lh3.googleusercontent.com/abc=w120-h120";
    const std::string hostile4 = "https://evil.example/?x=yt3.ggpht.com/abc=w120-h120";
    const std::string hostile5 = "file://lh3.googleusercontent.com/abc=w120-h120";
    EXPECT_EQ(CoverImageCache::upgradeThumbUrlForTarget(hostile1, 512), hostile1);
    EXPECT_EQ(CoverImageCache::upgradeThumbUrlForTarget(hostile2, 512), hostile2);
    EXPECT_EQ(CoverImageCache::upgradeThumbUrlForTarget(hostile3, 512), hostile3);
    EXPECT_EQ(CoverImageCache::upgradeThumbUrlForTarget(hostile4, 512), hostile4);
    EXPECT_EQ(CoverImageCache::upgradeThumbUrlForTarget(hostile5, 512), hostile5);

    // 7. Concurrent 4-worker atomic disk write & clean multi-bucket fetch (no corruption/hang).
    std::atomic<int> concurrentCalls{0};
    cache.setHttpFetcherForTests([&](std::string_view) -> ot::core::HttpResponse {
        ++concurrentCalls;
        ::Sleep(15);
        ot::core::HttpResponse r;
        r.status = 200;
        r.contentType = "image/png";
        r.body.assign(reinterpret_cast<const char*>(remotePng.data()), remotePng.size());
        return r;
    });
    cache.clear();
    const std::wstring raceUrl = L"https://i.scdn.co/image/concurrent_race";
    EXPECT(cache.request(raceUrl, 64) == nullptr);
    EXPECT(cache.request(raceUrl, 128) == nullptr);
    EXPECT(cache.request(raceUrl, 256) == nullptr);
    EXPECT(cache.request(raceUrl, 512) == nullptr);
    for (int i = 0; i < 60 && cache.entryCount() < 4; ++i) ::Sleep(20);
    EXPECT_EQ(cache.entryCount(), static_cast<size_t>(4));
    EXPECT(concurrentCalls.load() >= 1);
    cache.clear();
    cache.setHttpFetcherForTests({});

    cache.clear();
    cache.setDiskCacheDirForTests({});
    std::error_code ec;
    fs::remove_all(root, ec);
}

} // namespace

int main() {
    testExtractAccentAlgorithm();
    testFrameClockAndLocalId3PlusHttpCoverCache();
    return ottest::report("cover_cache_test");
}
