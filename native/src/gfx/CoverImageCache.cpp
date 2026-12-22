#include "gfx/CoverImageCache.h"

#include "core/AppPaths.h"
#include "core/Util.h"
#include "core/Wave3C2Helpers.h"
#include "gfx/FrameClock.h"

#include <windows.h>
#include <bcrypt.h>
#include <wincodec.h>
#include <wrl/client.h>

#pragma comment(lib, "bcrypt.lib")

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <list>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>

using Microsoft::WRL::ComPtr;

namespace ot::gfx {

namespace fs = std::filesystem;

namespace {

constexpr size_t kMaxDownloadBytes = 16u * 1024 * 1024;
constexpr size_t kMaxLocalFileBytes = 32u * 1024 * 1024;
constexpr uint64_t kMaxPixels = 25ull * 1024 * 1024;
constexpr size_t kLruMaxEntries = 512;

struct UnitHsl {
    float h = 0.0f;
    float s = 0.0f;
    float l = 0.0f;
};

UnitHsl rgbToHsl(Color c) {
    const float mx = (std::max)({c.r, c.g, c.b});
    const float mn = (std::min)({c.r, c.g, c.b});
    const float d = mx - mn;
    UnitHsl hsl;
    hsl.l = (mx + mn) * 0.5f;
    if (d <= 1e-6f) return hsl;
    hsl.s = hsl.l > 0.5f ? d / (2.0f - mx - mn) : d / (mx + mn);
    if (mx == c.r) hsl.h = (c.g - c.b) / d + (c.g < c.b ? 6.0f : 0.0f);
    else if (mx == c.g) hsl.h = (c.b - c.r) / d + 2.0f;
    else hsl.h = (c.r - c.g) / d + 4.0f;
    hsl.h /= 6.0f;
    return hsl;
}

float hueToRgb(float p, float q, float t) {
    if (t < 0.0f) t += 1.0f;
    if (t > 1.0f) t -= 1.0f;
    if (t < 1.0f / 6.0f) return p + (q - p) * 6.0f * t;
    if (t < 0.5f) return q;
    if (t < 2.0f / 3.0f) return p + (q - p) * (2.0f / 3.0f - t) * 6.0f;
    return p;
}

Color hslToRgb(UnitHsl hsl) {
    if (hsl.s <= 1e-5f) return {hsl.l, hsl.l, hsl.l, 1.0f};
    const float q = hsl.l < 0.5f ? hsl.l * (1.0f + hsl.s) : hsl.l + hsl.s - hsl.l * hsl.s;
    const float p = 2.0f * hsl.l - q;
    return {hueToRgb(p, q, hsl.h + 1.0f / 3.0f), hueToRgb(p, q, hsl.h), hueToRgb(p, q, hsl.h - 1.0f / 3.0f), 1.0f};
}

std::wstring lowerExt(const fs::path& p) {
    std::wstring ext = p.extension().wstring();
    for (wchar_t& ch : ext) ch = static_cast<wchar_t>(::towlower(ch));
    return ext;
}

bool isImageExtension(std::wstring_view ext) {
    return ext == L".jpg" || ext == L".jpeg" || ext == L".png" || ext == L".webp" || ext == L".bmp" ||
           ext == L".gif";
}

uint32_t readBe32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

uint32_t readSynchsafe(const uint8_t* p) {
    return ((static_cast<uint32_t>(p[0]) & 0x7Fu) << 21) | ((static_cast<uint32_t>(p[1]) & 0x7Fu) << 14) |
           ((static_cast<uint32_t>(p[2]) & 0x7Fu) << 7) | (static_cast<uint32_t>(p[3]) & 0x7Fu);
}

bool hasImageSignature(const uint8_t* data, size_t len) {
    if (len >= 3 && data[0] == 0xFF && data[1] == 0xD8 && data[2] == 0xFF) return true;
    if (len >= 8 && data[0] == 0x89 && data[1] == 'P' && data[2] == 'N' && data[3] == 'G') return true;
    if (len >= 12 && std::memcmp(data, "RIFF", 4) == 0 && std::memcmp(data + 8, "WEBP", 4) == 0) return true;
    if (len >= 2 && data[0] == 'B' && data[1] == 'M') return true;
    return false;
}

std::vector<uint8_t> extractId3Cover(const std::vector<uint8_t>& fileBytes) {
    if (fileBytes.size() < 10 || fileBytes[0] != 'I' || fileBytes[1] != 'D' || fileBytes[2] != '3') return {};
    const uint8_t verMajor = fileBytes[3];
    const uint32_t tagSize = readSynchsafe(fileBytes.data() + 6);
    const size_t tagEnd = (std::min)(fileBytes.size(), static_cast<size_t>(10 + tagSize));
    size_t pos = 10;
    if ((fileBytes[5] & 0x40) != 0 && verMajor >= 3 && pos + 4 <= tagEnd) {
        const uint64_t extLen = verMajor == 4 ? readSynchsafe(fileBytes.data() + pos) : readBe32(fileBytes.data() + pos);
        const uint64_t advance = verMajor == 4 ? extLen : extLen + 4;
        if (advance > tagEnd - pos) return {};
        pos += static_cast<size_t>(advance);
    }

    if (verMajor == 3 || verMajor == 4) {
        while (pos + 10 <= tagEnd) {
            const uint8_t* fh = fileBytes.data() + pos;
            if (fh[0] == 0) break;
            const uint32_t frameSize = verMajor == 4 ? readSynchsafe(fh + 4) : readBe32(fh + 4);
            const size_t bodyStart = pos + 10;
            if (frameSize == 0 || bodyStart + frameSize > tagEnd) break;
            if (std::memcmp(fh, "APIC", 4) == 0 && frameSize > 4) {
                const uint8_t* d = fileBytes.data() + bodyStart;
                const uint8_t enc = d[0];
                size_t p = 1;
                while (p < frameSize && d[p] != 0) ++p;
                if (p + 2 < frameSize) {
                    p += 2;
                    if (enc == 1 || enc == 2) {
                        while (p + 1 < frameSize && (d[p] != 0 || d[p + 1] != 0)) p += 2;
                        if (p + 1 < frameSize) p += 2;
                    } else {
                        while (p < frameSize && d[p] != 0) ++p;
                        if (p < frameSize) ++p;
                    }
                    if (p < frameSize && hasImageSignature(d + p, frameSize - p)) {
                        return std::vector<uint8_t>(d + p, d + frameSize);
                    }
                }
            }
            pos = bodyStart + frameSize;
        }
    } else if (verMajor == 2) {
        while (pos + 6 <= tagEnd) {
            const uint8_t* fh = fileBytes.data() + pos;
            if (fh[0] == 0) break;
            const uint32_t frameSize = (static_cast<uint32_t>(fh[3]) << 16) |
                                       (static_cast<uint32_t>(fh[4]) << 8) | static_cast<uint32_t>(fh[5]);
            const size_t bodyStart = pos + 6;
            if (frameSize == 0 || bodyStart + frameSize > tagEnd) break;
            if (std::memcmp(fh, "PIC", 3) == 0 && frameSize > 6) {
                const uint8_t* d = fileBytes.data() + bodyStart;
                const uint8_t enc = d[0];
                size_t p = 5; // encoding (1) + image format (3) + picture type (1)
                if (enc == 1 || enc == 2) {
                    while (p + 1 < frameSize && (d[p] != 0 || d[p + 1] != 0)) p += 2;
                    if (p + 1 < frameSize) p += 2;
                } else {
                    while (p < frameSize && d[p] != 0) ++p;
                    if (p < frameSize) ++p;
                }
                if (p < frameSize && hasImageSignature(d + p, frameSize - p)) {
                    return std::vector<uint8_t>(d + p, d + frameSize);
                }
            }
            pos = bodyStart + frameSize;
        }
    }
    return {};
}

std::vector<uint8_t> extractFlacCover(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return {};
    char magic[4]{};
    if (!in.read(magic, 4) || std::memcmp(magic, "fLaC", 4) != 0) return {};
    std::vector<uint8_t> best;
    for (;;) {
        uint8_t header[4]{};
        if (!in.read(reinterpret_cast<char*>(header), 4)) break;
        const bool isLast = (header[0] & 0x80u) != 0;
        const uint8_t blockType = header[0] & 0x7Fu;
        const uint32_t blockLen = (static_cast<uint32_t>(header[1]) << 16) |
                                  (static_cast<uint32_t>(header[2]) << 8) | static_cast<uint32_t>(header[3]);
        if (blockType == 6 && blockLen >= 32 && blockLen <= kMaxDownloadBytes) {
            std::vector<uint8_t> body(blockLen);
            if (!in.read(reinterpret_cast<char*>(body.data()), static_cast<std::streamsize>(blockLen))) break;
            size_t p = 0;
            const auto readU32 = [&](uint32_t& out) -> bool {
                if (p + 4 > body.size()) return false;
                out = readBe32(body.data() + p);
                p += 4;
                return true;
            };
            uint32_t picType = 0, mimeLen = 0, descLen = 0, w = 0, h = 0, depth = 0, colors = 0, dataLen = 0;
            if (readU32(picType) && readU32(mimeLen) && p + mimeLen <= body.size()) {
                p += mimeLen;
                if (readU32(descLen) && p + descLen <= body.size()) {
                    p += descLen;
                    if (readU32(w) && readU32(h) && readU32(depth) && readU32(colors) && readU32(dataLen) &&
                        p + dataLen <= body.size() && hasImageSignature(body.data() + p, dataLen)) {
                        std::vector<uint8_t> img(body.data() + p, body.data() + p + dataLen);
                        if (picType == 3) return img; // front cover
                        if (best.empty()) best = std::move(img);
                    }
                }
            }
        } else {
            in.seekg(static_cast<std::streamoff>(blockLen), std::ios::cur);
            if (!in) break;
        }
        if (isLast) break;
    }
    return best;
}

bool asciiEqualsInsensitive(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        const unsigned char ca = static_cast<unsigned char>(a[i]);
        const unsigned char cb = static_cast<unsigned char>(b[i]);
        if (std::tolower(ca) != std::tolower(cb)) return false;
    }
    return true;
}

std::string upgradeThumbUrlImpl(std::string_view url, int targetPx) {
    if (targetPx <= 128) return std::string(url);
    std::string_view rest;
    if (url.starts_with("https://")) rest = url.substr(8);
    else if (url.starts_with("http://")) rest = url.substr(7);
    else return std::string(url);

    const size_t authEnd = rest.find_first_of("/?#");
    if (authEnd == std::string_view::npos) return std::string(url);
    const std::string_view authority = rest.substr(0, authEnd);
    const std::string_view pathAndRest = rest.substr(authEnd);
    // Reject embedded userinfo ("@") and non-path queries/fragments without path boundary.
    if (authority.find('@') != std::string_view::npos) return std::string(url);
    const size_t portSep = authority.find(':');
    const std::string_view host = portSep == std::string_view::npos ? authority : authority.substr(0, portSep);
    const bool isGoogleThumb = asciiEqualsInsensitive(host, "lh3.googleusercontent.com") ||
                               asciiEqualsInsensitive(host, "yt3.ggpht.com");
    if (!isGoogleThumb || !pathAndRest.starts_with("/")) return std::string(url);

    // Strip query/fragment when checking the trailing size modifier on the path segment.
    const size_t qf = pathAndRest.find_first_of("?#");
    const std::string_view path = qf == std::string_view::npos ? pathAndRest : pathAndRest.substr(0, qf);
    const size_t eq = path.rfind('=');
    if (eq == std::string_view::npos) return std::string(url);
    const std::string_view spec = path.substr(eq + 1);
    const int desired = targetPx >= 512 ? 768 : 544;
    if (spec.starts_with("w60-h60") || spec.starts_with("w120-h120") || spec.starts_with("w180-h180") ||
        spec.starts_with("w226-h226") || spec.starts_with("s60") || spec.starts_with("s120")) {
        const size_t schemeAndHostLen = url.size() - rest.size() + authEnd;
        const std::string_view tail = qf == std::string_view::npos ? std::string_view{} : pathAndRest.substr(qf);
        return std::string(url.substr(0, schemeAndHostLen + eq + 1)) + "w" + std::to_string(desired) + "-h" +
               std::to_string(desired) + "-l90-rj" + std::string(tail);
    }
    return std::string(url);
}

std::vector<uint8_t> extractMp4Cover(const std::vector<uint8_t>& bytes) {
    for (size_t i = 0; i + 24 < bytes.size(); ++i) {
        if (bytes[i] == 'c' && bytes[i + 1] == 'o' && bytes[i + 2] == 'v' && bytes[i + 3] == 'r') {
            if (i < 4) continue;
            const uint32_t covrSize = readBe32(bytes.data() + i - 4);
            if (covrSize < 24 || i - 4 + covrSize > bytes.size()) continue;
            const size_t end = i - 4 + covrSize;
            size_t p = i + 4;
            while (p + 16 <= end) {
                const uint32_t boxSize = readBe32(bytes.data() + p);
                if (boxSize < 16 || p + boxSize > end) break;
                if (std::memcmp(bytes.data() + p + 4, "data", 4) == 0) {
                    const size_t pay = p + 16;
                    const size_t payLen = boxSize - 16;
                    if (hasImageSignature(bytes.data() + pay, payLen)) {
                        return std::vector<uint8_t>(bytes.data() + pay, bytes.data() + pay + payLen);
                    }
                }
                p += boxSize;
            }
        }
    }
    return {};
}

std::vector<uint8_t> readWholeBounded(const fs::path& file, size_t maxBytes) {
    std::error_code ec;
    const auto sz = fs::file_size(file, ec);
    if (ec || sz == 0 || sz > maxBytes) return {};
    std::ifstream in(file, std::ios::binary);
    if (!in) return {};
    std::vector<uint8_t> out(static_cast<size_t>(sz));
    in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(sz));
    if (!in) return {};
    return out;
}

bool imageContentTypeOk(std::string_view type) {
    std::string t(type.substr(0, type.find(';')));
    for (char& c : t)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return !t.starts_with("audio/") && !t.starts_with("video/") && t != "text/html" && t != "application/ogg" &&
           t.find("mpegurl") == std::string::npos && t != "application/json";
}

bool isPermanentHttpStatus(int status) {
    return status >= 400 && status < 500 && status != 408 && status != 425 && status != 429;
}

std::string sha256Hex(std::wstring_view text) {
    struct AlgHolder {
        BCRYPT_ALG_HANDLE alg = nullptr;
        AlgHolder() { ::BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0); }
        ~AlgHolder() {
            if (alg) ::BCryptCloseAlgorithmProvider(alg, 0);
        }
    };
    static const AlgHolder kAlg;
    if (!kAlg.alg) return {};
    const std::string utf8 = core::toUtf8(text);
    uint8_t digest[32]{};
    if (!BCRYPT_SUCCESS(::BCryptHash(kAlg.alg, nullptr, 0,
                                     reinterpret_cast<PUCHAR>(const_cast<char*>(utf8.data())),
                                     static_cast<ULONG>(utf8.size()), digest, sizeof(digest)))) {
        return {};
    }
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.resize(64);
    for (size_t i = 0; i < 32; ++i) {
        out[i * 2] = kHex[(digest[i] >> 4) & 0xFu];
        out[i * 2 + 1] = kHex[digest[i] & 0xFu];
    }
    return out;
}

std::wstring asciiLowerWide(std::wstring_view src) {
    std::wstring out;
    out.reserve(src.size());
    for (wchar_t ch : src) {
        out.push_back((ch >= L'A' && ch <= L'Z') ? static_cast<wchar_t>(ch - L'A' + L'a') : ch);
    }
    return out;
}

bool hasUnsafePathPrefix(std::wstring_view src) {
    return src.rfind(L"\\\\", 0) == 0 || src.rfind(L"//", 0) == 0 ||
           src.rfind(L"\\??\\", 0) == 0 || src.rfind(L"\\\\?\\", 0) == 0 ||
           src.rfind(L"\\\\.\\", 0) == 0;
}

bool isHttpUrl(std::wstring_view src) {
    const std::wstring lower = asciiLowerWide(src);
    return lower.rfind(L"https://", 0) == 0 || lower.rfind(L"http://", 0) == 0;
}

bool isUnsafeUncOrRemoteFile(std::wstring_view src) {
    if (hasUnsafePathPrefix(src)) return true;
    const std::wstring lower = asciiLowerWide(src);
    if (lower.find(L"%00") != std::wstring::npos || src.find(L'\0') != std::wstring_view::npos) return true;
    if (lower.rfind(L"file://", 0) == 0) {
        if (lower.rfind(L"file:///", 0) != 0) return true; // file://host/share
        if (lower.rfind(L"file:////", 0) == 0) return true; // file:////server/share
        if (lower.rfind(L"file:///\\\\", 0) == 0) return true;
        if (lower.rfind(L"file:///\\??\\", 0) == 0) return true;
    }
    return false;
}

std::wstring parseFileUriOrPath(std::wstring_view src) {
    if (isUnsafeUncOrRemoteFile(src)) return {};
    const std::wstring lower = asciiLowerWide(src);
    if (lower.rfind(L"file:///", 0) != 0) return std::wstring(src);
    std::string raw = core::toUtf8(src.substr(8));
    std::string decoded;
    decoded.reserve(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '%' && i + 2 < raw.size() && std::isxdigit(static_cast<unsigned char>(raw[i + 1])) &&
            std::isxdigit(static_cast<unsigned char>(raw[i + 2]))) {
            const int byteVal = std::stoi(raw.substr(i + 1, 2), nullptr, 16);
            if (byteVal == 0) return {};
            decoded.push_back(static_cast<char>(byteVal));
            i += 2;
        } else {
            decoded.push_back(raw[i] == '/' ? '\\' : raw[i]);
        }
    }
    std::wstring path = core::toWide(decoded);
    if (path.find(L'\0') != std::wstring::npos || hasUnsafePathPrefix(path)) return {};
    return path;
}

struct ComInitGuard {
    bool didInit = false;
    ComInitGuard() {
        const HRESULT hr = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        didInit = (hr == S_OK || hr == S_FALSE);
    }
    ~ComInitGuard() {
        if (didInit) ::CoUninitialize();
    }
};

std::shared_ptr<DecodedCover> decodeWicBytes(const std::vector<uint8_t>& bytes, int targetPx,
                                             const std::wstring& cacheKey) {
    if (bytes.empty() || bytes.size() > (std::numeric_limits<DWORD>::max)()) return nullptr;
    ComInitGuard com;

    ComPtr<IWICImagingFactory> wic;
    if (FAILED(::CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))))
        return nullptr;

    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(wic->CreateStream(&stream)) ||
        FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(bytes.data()), static_cast<DWORD>(bytes.size()))) ||
        FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame))) {
        return nullptr;
    }

    UINT srcW = 0, srcH = 0;
    if (FAILED(frame->GetSize(&srcW, &srcH)) || srcW == 0 || srcH == 0 ||
        static_cast<uint64_t>(srcW) * srcH > kMaxPixels) {
        return nullptr;
    }

    UINT dstW = srcW, dstH = srcH;
    const UINT maxSide = static_cast<UINT>((std::max)(1, targetPx));
    if (srcW > maxSide || srcH > maxSide) {
        if (srcW >= srcH) {
            dstW = maxSide;
            dstH = (std::max)(1u, static_cast<UINT>(static_cast<uint64_t>(srcH) * maxSide / srcW));
        } else {
            dstH = maxSide;
            dstW = (std::max)(1u, static_cast<UINT>(static_cast<uint64_t>(srcW) * maxSide / srcH));
        }
    }

    ComPtr<IWICBitmapSource> scaledSource = frame;
    if (dstW != srcW || dstH != srcH) {
        ComPtr<IWICBitmapScaler> scaler;
        if (FAILED(wic->CreateBitmapScaler(&scaler)) ||
            FAILED(scaler->Initialize(frame.Get(), dstW, dstH, WICBitmapInterpolationModeHighQualityCubic))) {
            return nullptr;
        }
        scaledSource = scaler;
    }

    ComPtr<IWICFormatConverter> converter;
    if (FAILED(wic->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(scaledSource.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr,
                                     0.0, WICBitmapPaletteTypeCustom))) {
        return nullptr;
    }

    const UINT stride = dstW * 4;
    std::vector<uint8_t> pixels(static_cast<size_t>(stride) * dstH);
    if (FAILED(converter->CopyPixels(nullptr, stride, static_cast<UINT>(pixels.size()), pixels.data()))) return nullptr;

    auto cover = std::make_shared<DecodedCover>();
    cover->cacheKey = cacheKey;
    cover->width = static_cast<int>(dstW);
    cover->height = static_cast<int>(dstH);
    cover->stride = static_cast<int>(stride);
    cover->accent = extractAccent(pixels.data(), cover->width, cover->height, cover->stride);
    cover->pbgra = std::move(pixels);
    return cover;
}

void pruneDiskCache(const fs::path& cacheDir, size_t maxBytes) {
    static std::mutex pruneMu;
    static std::chrono::steady_clock::time_point lastPrune{};
    static std::atomic<uint32_t> writeCount{0};
    const uint32_t wc = writeCount.fetch_add(1, std::memory_order_relaxed) + 1;
    std::unique_lock lock(pruneMu, std::try_to_lock);
    if (!lock.owns_lock()) return;
    const auto now = std::chrono::steady_clock::now();
    if (lastPrune.time_since_epoch().count() != 0 && (now - lastPrune) < std::chrono::seconds(30) && wc < 32) {
        return;
    }
    writeCount.store(0, std::memory_order_relaxed);
    lastPrune = now;

    std::error_code ec;
    if (!fs::exists(cacheDir, ec)) return;
    struct DiskItem {
        fs::path path;
        uint64_t size = 0;
        fs::file_time_type mtime{};
    };
    std::vector<DiskItem> items;
    uint64_t total = 0;
    for (const auto& entry : fs::directory_iterator(cacheDir, ec)) {
        std::error_code itemEc;
        if (!entry.is_regular_file(itemEc) || itemEc) continue;
        if (lowerExt(entry.path()) != L".img") continue;
        const uint64_t sz = entry.file_size(itemEc);
        if (itemEc) continue;
        const auto mtime = entry.last_write_time(itemEc);
        if (itemEc) continue;
        total += sz;
        items.push_back({entry.path(), sz, mtime});
    }
    if (total <= maxBytes) return;
    const uint64_t target = (static_cast<uint64_t>(maxBytes) * 80u) / 100u;
    std::sort(items.begin(), items.end(), [](const DiskItem& a, const DiskItem& b) { return a.mtime < b.mtime; });
    for (const auto& item : items) {
        if (total <= target) break;
        std::error_code removeEc;
        if (fs::remove(item.path, removeEc) && !removeEc) total -= item.size;
    }
}

} // namespace

std::optional<Color> extractAccent(const uint8_t* pbgra, int w, int h, int stride) {
    if (!pbgra || w <= 0 || h <= 0 || stride < w * 4) return std::nullopt;
    struct Bin {
        uint32_t n = 0;
        uint32_t r = 0, g = 0, b = 0;
    };
    std::vector<Bin> bins(4096);
    const int step = (std::max)(1, (std::min)(w, h) / 48);
    for (int y = 0; y < h; y += step) {
        const uint8_t* row = pbgra + static_cast<size_t>(y) * static_cast<size_t>(stride);
        for (int x = 0; x < w; x += step) {
            const uint8_t a = row[x * 4 + 3];
            if (a < 16) continue;
            uint32_t b = row[x * 4];
            uint32_t g = row[x * 4 + 1];
            uint32_t r = row[x * 4 + 2];
            if (a < 255) {
                b = (std::min)(255u, b * 255u / a);
                g = (std::min)(255u, g * 255u / a);
                r = (std::min)(255u, r * 255u / a);
            }
            auto& bin = bins[((r >> 4) << 8) | ((g >> 4) << 4) | (b >> 4)];
            ++bin.n;
            bin.r += r;
            bin.g += g;
            bin.b += b;
        }
    }
    float bestScore = 0.0f;
    Color best{};
    for (const auto& bin : bins) {
        if (bin.n == 0) continue;
        const Color c{static_cast<float>(bin.r) / (255.0f * bin.n), static_cast<float>(bin.g) / (255.0f * bin.n),
                      static_cast<float>(bin.b) / (255.0f * bin.n), 1.0f};
        const UnitHsl hsl = rgbToHsl(c);
        if (hsl.l < 0.12f || hsl.l > 0.92f) continue;
        const float score = static_cast<float>(bin.n) * hsl.s * hsl.s;
        if (score > bestScore) {
            bestScore = score;
            best = c;
        }
    }
    if (bestScore <= 0.0f) return std::nullopt;
    UnitHsl hsl = rgbToHsl(best);
    if (hsl.s < 0.12f) return std::nullopt;
    hsl.s = (std::max)(hsl.s, 0.55f);
    hsl.l = std::clamp(hsl.l, 0.55f, 0.80f);
    return hslToRgb(hsl);
}

std::vector<uint8_t> readLocalArtworkBytes(const fs::path& file) {
    if (file.empty()) return {};
    std::error_code ec;
    if (fs::is_directory(file, ec)) {
        if (const auto art = ot::core::findExtendedFolderArt(file)) {
            auto bytes = readWholeBounded(*art, kMaxDownloadBytes);
            if (!bytes.empty()) return bytes;
        }
        return {};
    }

    if (!fs::exists(file, ec)) return {};
    const std::wstring ext = lowerExt(file);
    if (isImageExtension(ext)) return readWholeBounded(file, kMaxDownloadBytes);

    if (ext == L".mp3") {
        const auto fsize = fs::file_size(file, ec);
        if (ec || fsize == 0) return {};
        std::ifstream in(file, std::ios::binary);
        if (!in) return {};
        std::vector<uint8_t> head((std::min<size_t>)(static_cast<size_t>(fsize), 4u * 1024 * 1024));
        if (head.empty()) return {};
        in.read(reinterpret_cast<char*>(head.data()), static_cast<std::streamsize>(head.size()));
        if (auto art = extractId3Cover(head); !art.empty()) return art;
    } else if (ext == L".m4a" || ext == L".mp4") {
        auto bytes = readWholeBounded(file, kMaxLocalFileBytes);
        if (auto art = extractMp4Cover(bytes); !art.empty()) return art;
    } else if (ext == L".flac") {
        if (auto art = extractFlacCover(file); !art.empty()) return art;
    } else if (ext == L".ogg" || ext == L".oga" || ext == L".opus") {
        auto bytes = readWholeBounded(file, kMaxLocalFileBytes);
        if (auto meta = ot::core::parseOggVorbisOpusTags(bytes); meta && !meta->embeddedPicture.empty()) {
            return std::move(meta->embeddedPicture);
        }
    }

    if (file.has_parent_path()) {
        if (const auto art = ot::core::findExtendedFolderArt(file.parent_path())) {
            auto bytes = readWholeBounded(*art, kMaxDownloadBytes);
            if (!bytes.empty()) return bytes;
        }
    }
    return {};
}

struct CoverImageCache::Impl {
    mutable std::mutex mutex;
    std::condition_variable cv;
    bool stopping = false;
    static constexpr size_t kWorkerCount = 4;
    std::vector<std::thread> workers;
    std::deque<std::pair<std::wstring, int>> queue;
    std::unordered_set<std::wstring> pendingKeys;

    struct FailedEntry {
        int count = 0;
        double retryAtMs = 0.0;
        bool permanent = false;
    };
    std::unordered_map<std::wstring, FailedEntry> failedMap;

    struct LruEntry {
        std::wstring key;
        std::shared_ptr<const DecodedCover> cover;
        uint64_t paintedFrame = 0;
        double paintedAtMs = 0.0;
        uint64_t scope = 0;
    };
    std::list<LruEntry> lru;
    std::unordered_map<std::wstring, std::list<LruEntry>::iterator> lruMap;
    std::unordered_map<std::wstring, Color> accents;
    size_t lruBytes = 0;
    size_t budgetBytes = kDefaultBudgetBytes;
    uint64_t frameSeq = 1;
    uint64_t scope = 1;
    uint64_t clearEpoch = 1;
    std::atomic<uint64_t> tmpSeq{1};

    std::function<void()> onLoaded;
    FetchFn testFetcher;
    fs::path cacheDirOverride;
    std::function<double()> nowFn;
    HANDLE netNotifyHandle = nullptr;

    Impl() {
        registerConnectivityHook();
        workers.reserve(kWorkerCount);
        for (size_t i = 0; i < kWorkerCount; ++i) {
            workers.emplace_back([this] { workerLoop(); });
        }
    }

    ~Impl() {
        unregisterConnectivityHook();
        stopWorker();
    }

    double nowMs() const {
        if (nowFn) return nowFn();
        return FrameClock::nowMs();
    }

    struct NetConnectivityHint {
        int connectivityLevel = 0;
        int connectivityCost = 0;
    };

    static void __stdcall connectivityChanged(PVOID ctx, NetConnectivityHint hint) {
        if (hint.connectivityLevel == 0) return;
        auto* self = static_cast<Impl*>(ctx);
        std::function<void()> cb;
        {
            std::lock_guard lock(self->mutex);
            bool cleared = false;
            for (auto it = self->failedMap.begin(); it != self->failedMap.end();) {
                if (!it->second.permanent) {
                    it = self->failedMap.erase(it);
                    cleared = true;
                } else {
                    ++it;
                }
            }
            if (cleared) cb = self->onLoaded;
        }
        if (cb) cb();
    }

    void registerConnectivityHook() {
        using NetHintCallback = void(__stdcall*)(PVOID, NetConnectivityHint);
        using NotifyFn = LONG(__stdcall*)(NetHintCallback, PVOID, BOOLEAN, PHANDLE);
        if (HMODULE mod = ::GetModuleHandleW(L"iphlpapi.dll")) {
            if (auto fn = reinterpret_cast<NotifyFn>(::GetProcAddress(mod, "NotifyNetworkConnectivityHintChange"))) {
                fn(&Impl::connectivityChanged, this, FALSE, &netNotifyHandle);
            }
        }
    }

    void unregisterConnectivityHook() {
        if (!netNotifyHandle) return;
        using CancelFn = LONG(__stdcall*)(HANDLE);
        if (HMODULE mod = ::GetModuleHandleW(L"iphlpapi.dll")) {
            if (auto fn = reinterpret_cast<CancelFn>(::GetProcAddress(mod, "CancelMibChangeNotify2"))) {
                fn(netNotifyHandle);
            }
        }
        netNotifyHandle = nullptr;
    }

    void stopWorker() {
        {
            std::lock_guard lock(mutex);
            if (stopping) return;
            stopping = true;
            queue.clear();
        }
        cv.notify_all();
        for (auto& w : workers) {
            if (w.joinable()) w.join();
        }
        workers.clear();
    }

    fs::path resolvedCacheDir() const {
        std::lock_guard lock(mutex);
        if (!cacheDirOverride.empty()) return cacheDirOverride;
        return core::AppPaths::get().imageCache;
    }

    struct FetchOutcome {
        std::vector<uint8_t> bytes;
        fs::path diskCachePath;
        bool permanentFailure = false;
    };

    FetchOutcome fetchBytes(std::wstring_view source, int targetPx = 256) {
        if (isHttpUrl(source)) {
            const fs::path cacheDir = resolvedCacheDir();
            const std::string keyHex = sha256Hex(source);
            const fs::path diskPath = keyHex.empty() ? fs::path{} : (cacheDir / (keyHex + ".img"));
            if (!diskPath.empty()) {
                if (auto cached = readWholeBounded(diskPath, kMaxDownloadBytes);
                    !cached.empty() && hasImageSignature(cached.data(), cached.size())) {
                    return {cached, diskPath, false};
                }
                if (!cachedPathExistsAndRemoveIfCorrupt(diskPath)) {
                    // Corrupt disk entries are cleaned below when decode fails as well.
                }
            }

            FetchFn fetcher;
            {
                std::lock_guard lock(mutex);
                fetcher = testFetcher;
            }
            const std::string rawUrlUtf8 = core::toUtf8(source);
            const std::string urlUtf8 = fetcher ? rawUrlUtf8 : upgradeThumbUrlImpl(rawUrlUtf8, targetPx);
            core::HttpResponse resp =
                fetcher ? fetcher(urlUtf8) : core::HttpClient::get().request("GET", urlUtf8, {}, {});
            if (!fetcher && urlUtf8 != rawUrlUtf8 && (!resp.ok() || resp.body.empty())) {
                resp = core::HttpClient::get().request("GET", rawUrlUtf8, {}, {});
            }
            const bool validSig =
                !resp.body.empty() &&
                hasImageSignature(reinterpret_cast<const uint8_t*>(resp.body.data()), resp.body.size());
            if (!resp.ok() || resp.body.empty() || resp.body.size() > kMaxDownloadBytes ||
                (!resp.contentType.empty() && !imageContentTypeOk(resp.contentType)) || !validSig) {
                const bool perm =
                    isPermanentHttpStatus(resp.status) ||
                    (resp.ok() && ((!resp.contentType.empty() && !imageContentTypeOk(resp.contentType)) || !validSig));
                return {{}, {}, perm};
            }
            if (!diskPath.empty()) {
                std::error_code ec;
                fs::create_directories(cacheDir, ec);
                const uint64_t seq = tmpSeq.fetch_add(1, std::memory_order_relaxed);
                const fs::path tmp = diskPath.wstring() + L"." + std::to_wstring(::GetCurrentThreadId()) + L"." +
                                     std::to_wstring(seq) + L".tmp";
                bool wroteOk = false;
                {
                    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
                    if (out) {
                        out.write(resp.body.data(), static_cast<std::streamsize>(resp.body.size()));
                        out.flush();
                        wroteOk = out.good();
                    }
                }
                if (wroteOk && ::MoveFileExW(tmp.c_str(), diskPath.c_str(),
                                             MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                    pruneDiskCache(cacheDir, kMaxDiskBytes);
                } else {
                    fs::remove(tmp, ec);
                }
            }
            return {std::vector<uint8_t>(resp.body.begin(), resp.body.end()), diskPath, false};
        }
        const std::wstring localPath = parseFileUriOrPath(source);
        if (localPath.empty()) return {{}, {}, true};
        auto local = readLocalArtworkBytes(fs::path(localPath));
        return {std::move(local), {}, false};
    }

    static bool cachedPathExistsAndRemoveIfCorrupt(const fs::path& diskPath) {
        std::error_code ec;
        if (!fs::exists(diskPath, ec)) return true;
        auto existing = readWholeBounded(diskPath, kMaxDownloadBytes);
        if (!existing.empty() && hasImageSignature(existing.data(), existing.size())) return true;
        fs::remove(diskPath, ec);
        return false;
    }

    void evictLocked(size_t targetBytes, bool keepVisible) {
        auto rit = lru.rbegin();
        while ((lru.size() > kLruMaxEntries || lruBytes > targetBytes) && rit != lru.rend()) {
            if (keepVisible && rit->paintedFrame <= frameSeq && frameSeq - rit->paintedFrame <= 2) {
                ++rit;
                continue; // skip textures painted in the last 2 frames and keep scanning older entries
            }
            auto fwd = std::next(rit).base();
            const size_t entryBytes = fwd->cover ? fwd->cover->pbgra.size() : 0;
            lruBytes = lruBytes >= entryBytes ? lruBytes - entryBytes : 0;
            lruMap.erase(fwd->key);
            rit = std::make_reverse_iterator(lru.erase(fwd));
        }
    }

    void putLru(const std::wstring& key, std::wstring_view source, std::shared_ptr<const DecodedCover> cover) {
        std::lock_guard lock(mutex);
        if (cover && cover->accent) {
            if (accents.size() >= 1024) accents.clear();
            accents[std::wstring(source)] = *cover->accent;
        }
        if (auto it = lruMap.find(key); it != lruMap.end()) {
            lruBytes -= it->second->cover->pbgra.size();
            lru.erase(it->second);
            lruMap.erase(it);
        }
        if (!cover) return;
        lruBytes += cover->pbgra.size();
        lru.push_front({key, cover, frameSeq, nowMs(), scope});
        lruMap[key] = lru.begin();
        evictLocked(budgetBytes, true);
    }

    void noteFailure(const std::wstring& key, bool permanent) {
        std::lock_guard lock(mutex);
        if (failedMap.size() >= 512 && failedMap.find(key) == failedMap.end()) {
            failedMap.erase(failedMap.begin());
        }
        auto& f = failedMap[key];
        f.count += 1;
        f.permanent = f.permanent || permanent;
        const int shift = (std::min)(f.count - 1, 5);
        const double delay = f.permanent
                                 ? (std::min)(static_cast<double>(kPermanentRetryCapMs),
                                              static_cast<double>(kPermanentRetryBaseMs) * (1 << shift))
                                 : (std::min)(static_cast<double>(kRetryCapMs),
                                              static_cast<double>(kRetryBaseMs) * (1 << shift));
        f.retryAtMs = nowMs() + delay;
    }

    void workerLoop() {
        for (;;) {
            std::pair<std::wstring, int> job;
            std::wstring key;
            uint64_t jobEpoch = 0;
            {
                std::unique_lock lock(mutex);
                cv.wait(lock, [this] { return stopping || !queue.empty(); });
                if (stopping) return;
                job = std::move(queue.front());
                queue.pop_front();
                key = job.first + L"#" + std::to_wstring(job.second);
                jobEpoch = clearEpoch;
            }

            const FetchOutcome fetched = fetchBytes(job.first, job.second);
            auto decoded = decodeWicBytes(fetched.bytes, job.second, key);
            if (!decoded && !fetched.diskCachePath.empty()) {
                std::error_code ec;
                fs::remove(fetched.diskCachePath, ec);
            }

            std::function<void()> cb;
            bool failed = false;
            bool perm = fetched.permanentFailure || (!fetched.bytes.empty() && !decoded);
            {
                std::lock_guard lock(mutex);
                pendingKeys.erase(key);
                if (clearEpoch != jobEpoch) continue;
                if (!decoded) {
                    failed = true;
                } else {
                    failedMap.erase(key);
                    cb = onLoaded;
                }
            }
            if (failed) noteFailure(key, perm);
            if (decoded) putLru(key, job.first, decoded);
            if (cb) cb();
        }
    }
};

CoverImageCache::CoverImageCache() : _impl(std::make_unique<Impl>()) {}
CoverImageCache::~CoverImageCache() = default;

CoverImageCache& CoverImageCache::get() {
    static CoverImageCache cache;
    return cache;
}

int CoverImageCache::normalizeBucket(int px) {
    static constexpr int kBuckets[] = {64, 128, 192, 256, 384, 512, 768, 1024};
    for (int b : kBuckets) {
        if (px <= b) return b;
    }
    return 1280;
}

std::string CoverImageCache::upgradeThumbUrlForTarget(std::string_view url, int targetPx) {
    return upgradeThumbUrlImpl(url, targetPx);
}

void CoverImageCache::beginFrame() {
    std::lock_guard lock(_impl->mutex);
    ++_impl->frameSeq;
}

void CoverImageCache::beginScope() {
    std::lock_guard lock(_impl->mutex);
    ++_impl->scope;
}

void CoverImageCache::expire(uint64_t idleMs) {
    std::lock_guard lock(_impl->mutex);
    const double now = _impl->nowMs();
    for (auto it = _impl->lru.begin(); it != _impl->lru.end();) {
        const bool recentScope = it->scope + 1 >= _impl->scope;
        const bool recentlyPainted = (it->paintedAtMs + static_cast<double>(idleMs)) > now;
        if (!recentScope && !recentlyPainted) {
            _impl->lruBytes -= it->cover->pbgra.size();
            _impl->lruMap.erase(it->key);
            it = _impl->lru.erase(it);
        } else {
            ++it;
        }
    }
}

void CoverImageCache::trim(size_t targetBytes, bool keepVisible) {
    std::lock_guard lock(_impl->mutex);
    _impl->evictLocked(targetBytes, keepVisible);
}

void CoverImageCache::setBudgetBytes(size_t budgetBytes) {
    std::lock_guard lock(_impl->mutex);
    _impl->budgetBytes = (std::max<size_t>)(1u, budgetBytes);
    _impl->evictLocked(_impl->budgetBytes, true);
}

size_t CoverImageCache::budgetBytes() const {
    std::lock_guard lock(_impl->mutex);
    return _impl->budgetBytes;
}

size_t CoverImageCache::memoryBytes() const {
    std::lock_guard lock(_impl->mutex);
    return _impl->lruBytes;
}

size_t CoverImageCache::entryCount() const {
    std::lock_guard lock(_impl->mutex);
    return _impl->lru.size();
}

std::shared_ptr<const DecodedCover> CoverImageCache::request(std::wstring_view source, int targetPx) {
    if (source.empty()) return nullptr;
    const int bucket = normalizeBucket(targetPx);
    const std::wstring key = std::wstring(source) + L"#" + std::to_wstring(bucket);

    std::lock_guard lock(_impl->mutex);
    if (auto it = _impl->lruMap.find(key); it != _impl->lruMap.end()) {
        it->second->paintedFrame = _impl->frameSeq;
        it->second->paintedAtMs = _impl->nowMs();
        it->second->scope = _impl->scope;
        _impl->lru.splice(_impl->lru.begin(), _impl->lru, it->second);
        return it->second->cover;
    }
    if (_impl->stopping || _impl->pendingKeys.contains(key)) return nullptr;
    if (const auto fit = _impl->failedMap.find(key); fit != _impl->failedMap.end()) {
        if (_impl->nowMs() < fit->second.retryAtMs) return nullptr;
    }
    _impl->pendingKeys.insert(key);
    _impl->queue.emplace_back(std::wstring(source), bucket);
    _impl->cv.notify_one();
    return nullptr;
}

std::shared_ptr<const DecodedCover> CoverImageCache::decodeNow(std::wstring_view source, int targetPx) {
    if (source.empty()) return nullptr;
    const int bucket = normalizeBucket(targetPx);
    const std::wstring key = std::wstring(source) + L"#" + std::to_wstring(bucket);
    {
        std::lock_guard lock(_impl->mutex);
        if (auto it = _impl->lruMap.find(key); it != _impl->lruMap.end()) {
            it->second->paintedFrame = _impl->frameSeq;
            it->second->paintedAtMs = _impl->nowMs();
            it->second->scope = _impl->scope;
            _impl->lru.splice(_impl->lru.begin(), _impl->lru, it->second);
            return it->second->cover;
        }
    }
    const auto fetched = _impl->fetchBytes(source, bucket);
    auto decoded = decodeWicBytes(fetched.bytes, bucket, key);
    if (!decoded && !fetched.diskCachePath.empty()) {
        std::error_code ec;
        fs::remove(fetched.diskCachePath, ec);
    }
    if (decoded) {
        {
            std::lock_guard lock(_impl->mutex);
            _impl->failedMap.erase(key);
        }
        _impl->putLru(key, source, decoded);
    } else if (fetched.permanentFailure || !fetched.bytes.empty()) {
        _impl->noteFailure(key, true);
    } else {
        _impl->noteFailure(key, false);
    }
    return decoded;
}

std::optional<Color> CoverImageCache::accentOf(std::wstring_view source) const {
    if (source.empty()) return std::nullopt;
    std::lock_guard lock(_impl->mutex);
    if (const auto it = _impl->accents.find(std::wstring(source)); it != _impl->accents.end()) return it->second;
    return std::nullopt;
}

void CoverImageCache::setOnLoaded(std::function<void()> callback) {
    std::lock_guard lock(_impl->mutex);
    _impl->onLoaded = std::move(callback);
}

void CoverImageCache::setHttpFetcherForTests(FetchFn fn) {
    std::lock_guard lock(_impl->mutex);
    _impl->testFetcher = std::move(fn);
}

void CoverImageCache::setDiskCacheDirForTests(const fs::path& dir) {
    std::lock_guard lock(_impl->mutex);
    _impl->cacheDirOverride = dir;
}

void CoverImageCache::setNowMsForTests(std::function<double()> nowFn) {
    std::lock_guard lock(_impl->mutex);
    _impl->nowFn = std::move(nowFn);
}

void CoverImageCache::invalidate(std::wstring_view source) {
    if (source.empty()) return;
    std::lock_guard lock(_impl->mutex);
    const std::wstring needle(source);
    auto matchesKey = [&](const std::wstring& key) {
        return key == needle ||
               (key.size() > needle.size() && key.compare(0, needle.size(), needle) == 0 && key[needle.size()] == L'#');
    };
    for (auto it = _impl->lru.begin(); it != _impl->lru.end();) {
        if (matchesKey(it->key)) {
            const size_t entryBytes = it->cover ? it->cover->pbgra.size() : 0;
            if (_impl->lruBytes >= entryBytes) _impl->lruBytes -= entryBytes;
            else _impl->lruBytes = 0;
            _impl->lruMap.erase(it->key);
            it = _impl->lru.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = _impl->failedMap.begin(); it != _impl->failedMap.end();) {
        if (matchesKey(it->first)) it = _impl->failedMap.erase(it);
        else ++it;
    }
    for (auto it = _impl->accents.begin(); it != _impl->accents.end();) {
        if (matchesKey(it->first)) it = _impl->accents.erase(it);
        else ++it;
    }
}

void CoverImageCache::clear() {
    std::lock_guard lock(_impl->mutex);
    ++_impl->clearEpoch;
    _impl->queue.clear();
    _impl->lru.clear();
    _impl->lruMap.clear();
    _impl->lruBytes = 0;
    _impl->pendingKeys.clear();
    _impl->failedMap.clear();
    _impl->accents.clear();
}

void CoverImageCache::shutdown() { _impl->stopWorker(); }

} // namespace ot::gfx
