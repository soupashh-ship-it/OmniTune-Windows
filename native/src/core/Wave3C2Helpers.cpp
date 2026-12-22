#include "core/Wave3C2Helpers.h"

#include "core/JsonSafe.h"
#include "core/Util.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cwctype>

namespace ot::core {

namespace {

std::string toLowerAscii(std::string_view s) {
    std::string out(s.size(), '\0');
    for (std::size_t i = 0; i < s.size(); ++i)
        out[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(s[i])));
    return out;
}

std::wstring toLowerWide(std::wstring_view s) {
    std::wstring out(s.size(), L'\0');
    for (std::size_t i = 0; i < s.size(); ++i) out[i] = static_cast<wchar_t>(std::towlower(s[i]));
    return out;
}

uint32_t readLe32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

uint32_t readBe32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

std::vector<uint8_t> decodeBase64(std::string_view in) {
    static constexpr std::array<int8_t, 128> kMap = [] {
        std::array<int8_t, 128> m{};
        m.fill(-1);
        for (int i = 0; i < 26; ++i) {
            m[static_cast<std::size_t>('A' + i)] = static_cast<int8_t>(i);
            m[static_cast<std::size_t>('a' + i)] = static_cast<int8_t>(26 + i);
        }
        for (int i = 0; i < 10; ++i) m[static_cast<std::size_t>('0' + i)] = static_cast<int8_t>(52 + i);
        m[static_cast<std::size_t>('+')] = 62;
        m[static_cast<std::size_t>('/')] = 63;
        return m;
    }();
    std::vector<uint8_t> out;
    out.reserve((in.size() * 3) / 4);
    uint32_t val = 0;
    int valb = -8;
    for (const unsigned char c : in) {
        if (c == '=') break;
        if (c >= 128 || kMap[c] < 0) continue;
        val = (val << 6) | static_cast<uint32_t>(kMap[c]);
        valb += 6;
        if (valb >= 0) {
            out.push_back(static_cast<uint8_t>((val >> valb) & 0xFF));
            valb -= 8;
        }
    }
    return out;
}

std::vector<uint8_t> extractFlacPicturePayload(const std::vector<uint8_t>& block) {
    if (block.size() < 32) return {};
    std::size_t off = 4; // skip picture type
    if (off + 4 > block.size()) return {};
    const uint32_t mimeLen = readBe32(block.data() + off);
    off += 4 + mimeLen;
    if (off + 4 > block.size()) return {};
    const uint32_t descLen = readBe32(block.data() + off);
    off += 4 + descLen + 16; // width, height, depth, colors
    if (off + 4 > block.size()) return {};
    const uint32_t dataLen = readBe32(block.data() + off);
    off += 4;
    if (dataLen == 0 || off + dataLen > block.size()) return {};
    return std::vector<uint8_t>(block.begin() + static_cast<std::ptrdiff_t>(off),
                                block.begin() + static_cast<std::ptrdiff_t>(off + dataLen));
}

bool isImageExtWide(std::wstring_view extLower) {
    return extLower == L".jpg" || extLower == L".jpeg" || extLower == L".png" || extLower == L".webp";
}

} // namespace

// ---------------------------------------------------------------------------
// D7-13: Dynamic radio-browser.info tag directory
// ---------------------------------------------------------------------------
std::vector<RadioTagEntry> parseRadioTagsJson(std::string_view json) {
    std::vector<RadioTagEntry> out;
    const auto parsed = nlohmann::json::parse(json, nullptr, false);
    if (!parsed.is_array()) return out;
    out.reserve(parsed.size());
    for (const auto& item : parsed) {
        if (!item.is_object()) continue;
        std::string name = jsonStr(item, "name");
        const int count = jsonInt(item, "stationcount", 0);
        if (name.empty() || count <= 0) continue;
        out.push_back({std::move(name), count});
    }
    std::sort(out.begin(), out.end(), [](const RadioTagEntry& a, const RadioTagEntry& b) {
        if (a.stationCount != b.stationCount) return a.stationCount > b.stationCount;
        return a.name < b.name;
    });
    return out;
}

std::vector<RadioTagEntry> filterRadioTags(const std::vector<RadioTagEntry>& tags, std::string_view query,
                                           std::size_t maxResults) {
    const std::string q = toLowerAscii(query);
    std::vector<RadioTagEntry> out;
    for (const auto& t : tags) {
        if (q.empty() || toLowerAscii(t.name).find(q) != std::string::npos) {
            out.push_back(t);
            if (out.size() >= maxResults) break;
        }
    }
    return out;
}

// ---------------------------------------------------------------------------
// D7-21: Original stream quality preservation
// ---------------------------------------------------------------------------
std::wstring resolveOriginalStreamExtension(std::string_view mimeOrCodec) {
    const std::string low = toLowerAscii(mimeOrCodec);
    if (low.find("opus") != std::string::npos || low.find("webm") != std::string::npos) return L".webm";
    if (low.find("mp4") != std::string::npos || low.find("aac") != std::string::npos ||
        low.find("m4a") != std::string::npos)
        return L".m4a";
    if (low.find("ogg") != std::string::npos || low.find("vorbis") != std::string::npos) return L".ogg";
    if (low.find("flac") != std::string::npos) return L".flac";
    return L".m4a";
}

// ---------------------------------------------------------------------------
// D7-26: Full local audio formats (.oga), Vorbis/Opus tags & folder art
// ---------------------------------------------------------------------------
bool isSupportedLocalAudioExtension(std::wstring_view extLower) {
    static constexpr std::array<std::wstring_view, 11> kExts{
        L".mp3", L".flac", L".m4a", L".alac", L".aac", L".wav", L".wma", L".ogg", L".oga", L".opus", L".mp4"};
    return std::find(kExts.begin(), kExts.end(), extLower) != kExts.end();
}

std::optional<VorbisTagMetadata> parseOggVorbisOpusTags(const std::vector<uint8_t>& bytes) {
    if (bytes.size() < 16) return std::nullopt;
    // Locate either "OpusTags" (8 bytes) or "\x03vorbis" (7 bytes) header.
    std::size_t off = std::string::npos;
    for (std::size_t i = 0; i + 8 <= bytes.size(); ++i) {
        if (std::memcmp(bytes.data() + i, "OpusTags", 8) == 0) {
            off = i + 8;
            break;
        }
        if (bytes[i] == 0x03 && i + 7 <= bytes.size() && std::memcmp(bytes.data() + i + 1, "vorbis", 6) == 0) {
            off = i + 7;
            break;
        }
    }
    if (off == std::string::npos || off + 4 > bytes.size()) return std::nullopt;

    const uint32_t vendorLen = readLe32(bytes.data() + off);
    off += 4;
    if (vendorLen > bytes.size() - off) return std::nullopt;
    off += vendorLen;
    if (off + 4 > bytes.size()) return std::nullopt;
    const uint32_t commentCount = readLe32(bytes.data() + off);
    off += 4;

    VorbisTagMetadata meta{};
    for (uint32_t i = 0; i < commentCount && off + 4 <= bytes.size(); ++i) {
        const uint32_t len = readLe32(bytes.data() + off);
        off += 4;
        if (len > bytes.size() - off) break;
        const std::string_view entry(reinterpret_cast<const char*>(bytes.data() + off), len);
        off += len;
        const std::size_t eq = entry.find('=');
        if (eq == std::string_view::npos) continue;
        const std::string key = toLowerAscii(entry.substr(0, eq));
        const std::string_view val = entry.substr(eq + 1);
        if (key == "title") meta.title = std::string(val);
        else if (key == "artist") meta.artist = std::string(val);
        else if (key == "album") meta.album = std::string(val);
        else if (key == "genre") meta.genre = std::string(val);
        else if (key == "date" || key == "year") meta.date = std::string(val);
        else if (key == "tracknumber") meta.trackNumber = std::string(val);
        else if (key == "metadata_block_picture" && meta.embeddedPicture.empty()) {
            const auto decoded = decodeBase64(val);
            meta.embeddedPicture = extractFlacPicturePayload(decoded);
        }
    }
    return meta;
}

std::optional<fs::path> findExtendedFolderArt(const fs::path& dir) {
    std::error_code ec;
    if (dir.empty() || !fs::is_directory(dir, ec)) return std::nullopt;

    static constexpr std::array<const wchar_t*, 18> kPreferredNames{{
        L"cover.jpg", L"cover.png", L"cover.webp",
        L"folder.jpg", L"folder.png", L"folder.webp",
        L"front.jpg", L"front.png", L"front.webp",
        L"album.jpg", L"album.png", L"album.webp",
        L"portada.jpg", L"portada.png", L"portada.webp",
        L"car\u00E1tula.jpg", L"car\u00E1tula.png", L"car\u00E1tula.webp",
    }};
    for (const wchar_t* name : kPreferredNames) {
        const fs::path cand = dir / name;
        if (fs::is_regular_file(cand, ec)) return cand;
    }

    // Check AlbumArt_* prefix or collect sole image file in directory.
    std::vector<fs::path> allImages;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        const std::wstring ext = toLowerWide(entry.path().extension().wstring());
        if (!isImageExtWide(ext)) continue;
        const std::wstring stemLow = toLowerWide(entry.path().stem().wstring());
        if (stemLow.rfind(L"albumart_", 0) == 0) return entry.path();
        allImages.push_back(entry.path());
    }
    if (allImages.size() == 1) return allImages.front();
    return std::nullopt;
}

// ---------------------------------------------------------------------------
// D8-03: Shared queue guest attribution & strict monotonic add-order
// ---------------------------------------------------------------------------
SharedQueueItem SharedQueueOrder::append(std::string trackId, std::string title, std::string addedBy) {
    SharedQueueItem item{std::move(trackId), std::move(title),
                         addedBy.empty() ? std::string("Host") : std::move(addedBy), ++nextSeq_};
    items_.push_back(item);
    return item;
}

void SharedQueueOrder::mergeRemote(const std::vector<SharedQueueItem>& incoming) {
    for (const auto& in : incoming) {
        if (in.addSeq > nextSeq_) nextSeq_ = in.addSeq;
        const auto it = std::find_if(items_.begin(), items_.end(), [&](const SharedQueueItem& cur) {
            return cur.trackId == in.trackId && cur.addSeq == in.addSeq;
        });
        if (it == items_.end()) items_.push_back(in);
    }
    std::stable_sort(items_.begin(), items_.end(), [](const SharedQueueItem& a, const SharedQueueItem& b) {
        return a.addSeq < b.addSeq;
    });
}

std::wstring SharedQueueOrder::formatGuestAttributionBadge(std::string_view addedBy) {
    if (addedBy.empty()) return {};
    return L"Added by " + toWide(addedBy);
}

} // namespace ot::core
