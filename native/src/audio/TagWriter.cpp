#include "audio/TagWriter.h"

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <random>

namespace ot::audio::tags {

namespace {

constexpr size_t kMaxAudioFileBytes = 512ull * 1024 * 1024;

std::string lowerAscii(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::string upperAscii(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return out;
}

std::string trim(std::string_view s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return std::string(s.substr(a, b - a));
}

int parseLeadingInt(std::string_view s) {
    const std::string t = trim(s);
    if (t.empty()) return 0;
    const size_t slash = t.find('/');
    const std::string_view num = slash == std::string::npos ? std::string_view(t) : std::string_view(t).substr(0, slash);
    int v = 0;
    if (std::from_chars(num.data(), num.data() + num.size(), v).ec == std::errc{} && v >= 0) return v;
    return 0;
}

uint32_t readBe32(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}
uint32_t readBe24(const uint8_t* p) {
    return (uint32_t(p[0]) << 16) | (uint32_t(p[1]) << 8) | uint32_t(p[2]);
}
uint16_t readBe16(const uint8_t* p) {
    return static_cast<uint16_t>((uint16_t(p[0]) << 8) | uint16_t(p[1]));
}
uint64_t readBe64(const uint8_t* p) {
    return (uint64_t(readBe32(p)) << 32) | uint64_t(readBe32(p + 4));
}
uint32_t readLe32(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
uint32_t readSyncSafe(const uint8_t* p) {
    return ((uint32_t(p[0]) & 0x7F) << 21) | ((uint32_t(p[1]) & 0x7F) << 14) |
           ((uint32_t(p[2]) & 0x7F) << 7) | (uint32_t(p[3]) & 0x7F);
}

void appendBe16(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>(v & 0xFF));
}
void appendBe24(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>(v & 0xFF));
}
void appendBe32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>(v & 0xFF));
}
void appendBe64(std::vector<uint8_t>& out, uint64_t v) {
    appendBe32(out, static_cast<uint32_t>(v >> 32));
    appendBe32(out, static_cast<uint32_t>(v & 0xFFFFFFFFu));
}
void appendLe32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
}
void appendSyncSafe(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>((v >> 21) & 0x7F));
    out.push_back(static_cast<uint8_t>((v >> 14) & 0x7F));
    out.push_back(static_cast<uint8_t>((v >> 7) & 0x7F));
    out.push_back(static_cast<uint8_t>(v & 0x7F));
}
void writeBe32At(std::vector<uint8_t>& buf, size_t off, uint32_t v) {
    buf[off + 0] = static_cast<uint8_t>((v >> 24) & 0xFF);
    buf[off + 1] = static_cast<uint8_t>((v >> 16) & 0xFF);
    buf[off + 2] = static_cast<uint8_t>((v >> 8) & 0xFF);
    buf[off + 3] = static_cast<uint8_t>(v & 0xFF);
}
void writeBe64At(std::vector<uint8_t>& buf, size_t off, uint64_t v) {
    writeBe32At(buf, off, static_cast<uint32_t>(v >> 32));
    writeBe32At(buf, off + 4, static_cast<uint32_t>(v & 0xFFFFFFFFu));
}

std::string sha256Hex(const uint8_t* data, size_t size) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    if (::BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) return {};
    DWORD hashLen = 0, cbData = 0;
    ::BCryptGetProperty(alg, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&hashLen), sizeof(hashLen), &cbData, 0);
    std::vector<uint8_t> hash(hashLen);
    const NTSTATUS status = ::BCryptHash(alg, nullptr, 0, const_cast<PUCHAR>(data),
                                         static_cast<ULONG>(size), hash.data(), hashLen);
    ::BCryptCloseAlgorithmProvider(alg, 0);
    if (status != 0) return {};
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(hash.size() * 2);
    for (uint8_t b : hash) {
        out.push_back(kHex[b >> 4]);
        out.push_back(kHex[b & 0x0F]);
    }
    return out;
}

bool readFileBytes(const fs::path& file, std::vector<uint8_t>& out, std::string& error) {
    std::error_code ec;
    if (!fs::exists(file, ec)) {
        error = "file not found";
        return false;
    }
    const auto sz = fs::file_size(file, ec);
    if (ec || sz > kMaxAudioFileBytes) {
        error = "file too large or unreadable";
        return false;
    }
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        error = "could not open file";
        return false;
    }
    out.resize(static_cast<size_t>(sz));
    if (sz > 0) in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(sz));
    if (static_cast<uint64_t>(in.gcount()) != sz) {
        error = "short read";
        return false;
    }
    return true;
}

Format detectFormat(const fs::path& file, const std::vector<uint8_t>& bytes) {
    if (bytes.size() >= 4 && std::memcmp(bytes.data(), "fLaC", 4) == 0) return Format::Flac;
    if (bytes.size() >= 8 && std::memcmp(bytes.data() + 4, "ftyp", 4) == 0) return Format::Mp4;
    if (bytes.size() >= 3 && std::memcmp(bytes.data(), "ID3", 3) == 0) return Format::Mp3;
    const std::string ext = lowerAscii(file.extension().string());
    if (ext == ".mp3") return Format::Mp3;
    if (ext == ".flac") return Format::Flac;
    if (ext == ".m4a" || ext == ".mp4" || ext == ".m4b") return Format::Mp4;
    return Format::Unknown;
}

std::string utf16ToUtf8(const uint8_t* data, size_t len, bool bigEndian) {
    if (len < 2) return {};
    std::wstring wide;
    wide.reserve(len / 2);
    for (size_t i = 0; i + 1 < len; i += 2) {
        const uint16_t ch = bigEndian ? readBe16(data + i) : static_cast<uint16_t>(data[i] | (uint16_t(data[i + 1]) << 8));
        if (ch == 0) break;
        wide.push_back(static_cast<wchar_t>(ch));
    }
    if (wide.empty()) return {};
    const int need = ::WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (need <= 0) return {};
    std::string out(static_cast<size_t>(need), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), need, nullptr, nullptr);
    return out;
}

std::string decodeId3Text(const uint8_t* data, size_t len) {
    if (len == 0) return {};
    const uint8_t enc = data[0];
    if (enc == 0 || enc == 3) { // ISO-8859-1 or UTF-8
        size_t end = 1;
        while (end < len && data[end] != 0) ++end;
        return std::string(reinterpret_cast<const char*>(data + 1), end - 1);
    }
    if (enc == 1) { // UTF-16 with BOM
        if (len < 3) return {};
        const bool be = (data[1] == 0xFE && data[2] == 0xFF);
        return utf16ToUtf8(data + 3, len - 3, be);
    }
    if (enc == 2) return utf16ToUtf8(data + 1, len - 1, true);
    return {};
}

std::vector<uint8_t> encodeId3TextPayload(std::string_view utf8, int version) {
    std::vector<uint8_t> out;
    if (version >= 4) {
        out.push_back(3); // UTF-8
        out.insert(out.end(), utf8.begin(), utf8.end());
        return out;
    }
    // ID3v2.3 UTF-16LE with BOM
    out.push_back(1);
    out.push_back(0xFF);
    out.push_back(0xFE);
    if (!utf8.empty()) {
        const int need = ::MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
        if (need > 0) {
            std::wstring wide(static_cast<size_t>(need), L'\0');
            ::MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), need);
            for (wchar_t ch : wide) {
                out.push_back(static_cast<uint8_t>(ch & 0xFF));
                out.push_back(static_cast<uint8_t>((ch >> 8) & 0xFF));
            }
        }
    }
    return out;
}

std::vector<uint8_t> encodeId3CommPayload(std::string_view utf8, int version) {
    std::vector<uint8_t> out;
    if (version >= 4) {
        out.push_back(3);
        out.insert(out.end(), {'e', 'n', 'g', 0});
        out.insert(out.end(), utf8.begin(), utf8.end());
        return out;
    }
    out.push_back(1);
    out.insert(out.end(), {'e', 'n', 'g', 0xFF, 0xFE, 0, 0, 0xFF, 0xFE});
    if (!utf8.empty()) {
        const int need = ::MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
        if (need > 0) {
            std::wstring wide(static_cast<size_t>(need), L'\0');
            ::MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), need);
            for (wchar_t ch : wide) {
                out.push_back(static_cast<uint8_t>(ch & 0xFF));
                out.push_back(static_cast<uint8_t>((ch >> 8) & 0xFF));
            }
        }
    }
    return out;
}

std::vector<uint8_t> encodeId3ApicPayload(const Picture& pic) {
    std::vector<uint8_t> out;
    out.push_back(0); // ISO-8859-1 MIME/desc
    out.insert(out.end(), pic.mime.begin(), pic.mime.end());
    out.push_back(0);
    out.push_back(static_cast<uint8_t>(pic.type));
    out.push_back(0); // empty description
    out.insert(out.end(), pic.data.begin(), pic.data.end());
    return out;
}

void appendId3Frame(std::vector<uint8_t>& body, const char id[4], const std::vector<uint8_t>& payload, int version) {
    body.insert(body.end(), id, id + 4);
    if (version >= 4) appendSyncSafe(body, static_cast<uint32_t>(payload.size()));
    else appendBe32(body, static_cast<uint32_t>(payload.size()));
    body.push_back(0);
    body.push_back(0);
    body.insert(body.end(), payload.begin(), payload.end());
}

// ---- MP3 (ID3v2.3 / v2.4) ----

struct Mp3Split {
    int version = 3;
    size_t audioStart = 0;
    size_t audioEnd = 0;
    bool hasId3v1 = false;
    std::vector<std::pair<std::string, std::vector<uint8_t>>> frames;
};

bool parseMp3(const std::vector<uint8_t>& bytes, Mp3Split& split) {
    split = {};
    split.audioEnd = bytes.size();
    if (bytes.size() >= 128 && std::memcmp(bytes.data() + bytes.size() - 128, "TAG", 3) == 0) {
        split.hasId3v1 = true;
        split.audioEnd = bytes.size() - 128;
    }
    if (bytes.size() < 10 || std::memcmp(bytes.data(), "ID3", 3) != 0) {
        return true; // raw MP3 without ID3v2
    }
    const int ver = bytes[3];
    if (ver < 2 || ver > 4) return false;
    split.version = (ver == 4) ? 4 : 3;
    const uint32_t tagSize = readSyncSafe(bytes.data() + 6);
    if (10ull + tagSize > bytes.size()) return false;
    split.audioStart = 10 + tagSize;
    if (split.audioStart > split.audioEnd) split.audioEnd = split.audioStart;

    size_t pos = 10;
    const size_t limit = 10 + tagSize;
    while (pos + 10 <= limit && ver >= 3) {
        if (bytes[pos] == 0) break; // padding
        const std::string fid(reinterpret_cast<const char*>(bytes.data() + pos), 4);
        const uint32_t fsz = (ver == 4) ? readSyncSafe(bytes.data() + pos + 4) : readBe32(bytes.data() + pos + 4);
        if (fsz == 0 || pos + 10 + fsz > limit) break;
        std::vector<uint8_t> payload(bytes.begin() + pos + 10, bytes.begin() + pos + 10 + fsz);
        split.frames.emplace_back(fid, std::move(payload));
        pos += 10 + fsz;
    }
    return true;
}

Tags tagsFromMp3(const Mp3Split& split) {
    Tags t;
    for (const auto& [id, p] : split.frames) {
        if (id == "TIT2") t.title = trim(decodeId3Text(p.data(), p.size()));
        else if (id == "TPE1") t.artist = trim(decodeId3Text(p.data(), p.size()));
        else if (id == "TALB") t.album = trim(decodeId3Text(p.data(), p.size()));
        else if (id == "TPE2") t.albumArtist = trim(decodeId3Text(p.data(), p.size()));
        else if (id == "TCON") t.genre = trim(decodeId3Text(p.data(), p.size()));
        else if (id == "TRCK") t.track = parseLeadingInt(decodeId3Text(p.data(), p.size()));
        else if (id == "TPOS") t.disc = parseLeadingInt(decodeId3Text(p.data(), p.size()));
        else if (id == "TYER" || id == "TDRC") t.year = parseLeadingInt(decodeId3Text(p.data(), p.size()));
        else if (id == "COMM" && p.size() > 4) {
            const uint8_t enc = p[0];
            size_t dStart = 4;
            if (enc == 1 || enc == 2) {
                while (dStart + 1 < p.size() && !(p[dStart] == 0 && p[dStart + 1] == 0)) dStart += 2;
                dStart = (std::min)(dStart + 2, p.size());
                bool be = (enc == 2);
                if (enc == 1 && dStart + 1 < p.size()) {
                    if (p[dStart] == 0xFF && p[dStart + 1] == 0xFE) { be = false; dStart += 2; }
                    else if (p[dStart] == 0xFE && p[dStart + 1] == 0xFF) { be = true; dStart += 2; }
                }
                t.comment = trim(utf16ToUtf8(p.data() + dStart, p.size() - dStart, be));
            } else {
                while (dStart < p.size() && p[dStart] != 0) ++dStart;
                dStart = (std::min)(dStart + 1, p.size());
                t.comment = trim(std::string(reinterpret_cast<const char*>(p.data() + dStart), p.size() - dStart));
            }
        } else if (id == "APIC" && p.size() > 4 && !t.cover.has_value()) {
            const uint8_t enc = p[0];
            size_t mimeEnd = 1;
            while (mimeEnd < p.size() && p[mimeEnd] != 0) ++mimeEnd;
            if (mimeEnd + 2 >= p.size()) continue;
            std::string mime(reinterpret_cast<const char*>(p.data() + 1), mimeEnd - 1);
            const int pType = p[mimeEnd + 1];
            size_t imgStart = mimeEnd + 2;
            if (enc == 1 || enc == 2) {
                while (imgStart + 1 < p.size() && !(p[imgStart] == 0 && p[imgStart + 1] == 0)) imgStart += 2;
                imgStart += 2;
            } else {
                while (imgStart < p.size() && p[imgStart] != 0) ++imgStart;
                ++imgStart;
            }
            if (imgStart < p.size()) {
                Picture pic;
                pic.mime = lowerAscii(mime);
                pic.type = pType;
                pic.data.assign(p.begin() + imgStart, p.end());
                std::string detMime;
                if (validateCoverImage(pic.data, detMime)) pic.mime = detMime;
                t.cover = std::move(pic);
            }
        }
    }
    return t;
}

std::vector<uint8_t> buildMp3(const std::vector<uint8_t>& orig, const Mp3Split& split, const Tags& next) {
    const int ver = split.version;
    auto isEdited = [](std::string_view id) {
        return id == "TIT2" || id == "TPE1" || id == "TALB" || id == "TPE2" ||
               id == "TRCK" || id == "TPOS" || id == "TYER" || id == "TDRC" ||
               id == "TCON" || id == "COMM" || id == "APIC";
    };
    std::vector<uint8_t> body;
    for (const auto& [id, p] : split.frames) {
        if (!isEdited(id)) appendId3Frame(body, id.c_str(), p, ver);
    }
    if (!next.title.empty()) appendId3Frame(body, "TIT2", encodeId3TextPayload(next.title, ver), ver);
    if (!next.artist.empty()) appendId3Frame(body, "TPE1", encodeId3TextPayload(next.artist, ver), ver);
    if (!next.album.empty()) appendId3Frame(body, "TALB", encodeId3TextPayload(next.album, ver), ver);
    if (!next.albumArtist.empty()) appendId3Frame(body, "TPE2", encodeId3TextPayload(next.albumArtist, ver), ver);
    if (!next.genre.empty()) appendId3Frame(body, "TCON", encodeId3TextPayload(next.genre, ver), ver);
    if (next.track > 0) appendId3Frame(body, "TRCK", encodeId3TextPayload(std::to_string(next.track), ver), ver);
    if (next.disc > 0) appendId3Frame(body, "TPOS", encodeId3TextPayload(std::to_string(next.disc), ver), ver);
    if (next.year > 0) appendId3Frame(body, ver >= 4 ? "TDRC" : "TYER", encodeId3TextPayload(std::to_string(next.year), ver), ver);
    if (!next.comment.empty()) appendId3Frame(body, "COMM", encodeId3CommPayload(next.comment, ver), ver);
    if (next.cover.has_value()) appendId3Frame(body, "APIC", encodeId3ApicPayload(*next.cover), ver);

    std::vector<uint8_t> out;
    out.reserve(10 + body.size() + (orig.size() - split.audioStart));
    out.insert(out.end(), {'I', 'D', '3', static_cast<uint8_t>(ver), 0, 0});
    appendSyncSafe(out, static_cast<uint32_t>(body.size()));
    out.insert(out.end(), body.begin(), body.end());
    out.insert(out.end(), orig.begin() + split.audioStart, orig.end());
    return out;
}

// ---- FLAC (Vorbis Comment + METADATA_BLOCK_PICTURE) ----

struct FlacBlock {
    uint8_t type = 0;
    std::vector<uint8_t> data;
};

struct FlacSplit {
    std::vector<FlacBlock> blocks;
    size_t audioStart = 0;
};

bool parseFlac(const std::vector<uint8_t>& bytes, FlacSplit& split) {
    if (bytes.size() < 4 || std::memcmp(bytes.data(), "fLaC", 4) != 0) return false;
    size_t pos = 4;
    bool last = false;
    while (!last && pos + 4 <= bytes.size()) {
        const uint8_t hdr = bytes[pos];
        last = (hdr & 0x80) != 0;
        const uint8_t type = hdr & 0x7F;
        const uint32_t len = readBe24(bytes.data() + pos + 1);
        pos += 4;
        if (pos + len > bytes.size()) return false;
        FlacBlock blk;
        blk.type = type;
        blk.data.assign(bytes.begin() + pos, bytes.begin() + pos + len);
        split.blocks.push_back(std::move(blk));
        pos += len;
    }
    split.audioStart = pos;
    return last && !split.blocks.empty();
}

Tags tagsFromFlac(const FlacSplit& split) {
    Tags t;
    for (const auto& blk : split.blocks) {
        if (blk.type == 4 && blk.data.size() >= 8) { // VORBIS_COMMENT
            const uint32_t vLen = readLe32(blk.data.data());
            size_t pos = 4 + vLen;
            if (pos + 4 > blk.data.size()) continue;
            const uint32_t count = readLe32(blk.data.data() + pos);
            pos += 4;
            for (uint32_t i = 0; i < count && pos + 4 <= blk.data.size(); ++i) {
                const uint32_t l = readLe32(blk.data.data() + pos);
                pos += 4;
                if (pos + l > blk.data.size()) break;
                const std::string entry(reinterpret_cast<const char*>(blk.data.data() + pos), l);
                pos += l;
                const size_t eq = entry.find('=');
                if (eq == std::string::npos) continue;
                const std::string k = upperAscii(entry.substr(0, eq));
                const std::string v = trim(entry.substr(eq + 1));
                if (k == "TITLE") t.title = v;
                else if (k == "ARTIST") t.artist = v;
                else if (k == "ALBUM") t.album = v;
                else if (k == "ALBUMARTIST") t.albumArtist = v;
                else if (k == "GENRE") t.genre = v;
                else if (k == "COMMENT" || k == "DESCRIPTION") t.comment = v;
                else if (k == "TRACKNUMBER") t.track = parseLeadingInt(v);
                else if (k == "DISCNUMBER") t.disc = parseLeadingInt(v);
                else if (k == "DATE" || k == "YEAR") t.year = parseLeadingInt(v);
            }
        } else if (blk.type == 6 && blk.data.size() >= 32 && !t.cover.has_value()) { // PICTURE
            const uint8_t* p = blk.data.data();
            const size_t sz = blk.data.size();
            const uint32_t pType = readBe32(p);
            const uint32_t mimeLen = readBe32(p + 4);
            size_t pos = 8;
            if (pos + mimeLen + 4 > sz) continue;
            std::string mime(reinterpret_cast<const char*>(p + pos), mimeLen);
            pos += mimeLen;
            const uint32_t descLen = readBe32(p + pos);
            pos += 4;
            if (pos + descLen + 20 > sz) continue;
            pos += descLen + 16; // skip width/height/depth/colors
            const uint32_t dataLen = readBe32(p + pos);
            pos += 4;
            if (pos + dataLen > sz) continue;
            Picture pic;
            pic.type = static_cast<int>(pType);
            pic.mime = lowerAscii(mime);
            pic.data.assign(p + pos, p + pos + dataLen);
            std::string detMime;
            if (validateCoverImage(pic.data, detMime)) pic.mime = detMime;
            t.cover = std::move(pic);
        }
    }
    return t;
}

std::vector<uint8_t> buildFlac(const std::vector<uint8_t>& orig, const FlacSplit& split, const Tags& next) {
    // Keep non-edited Vorbis comments + vendor string.
    std::string vendor = "OmniTune TagWriter";
    std::vector<std::string> keptComments;
    for (const auto& blk : split.blocks) {
        if (blk.type != 4 || blk.data.size() < 8) continue;
        const uint32_t vLen = readLe32(blk.data.data());
        if (4 + vLen + 4 <= blk.data.size()) {
            vendor.assign(reinterpret_cast<const char*>(blk.data.data() + 4), vLen);
            size_t pos = 4 + vLen;
            const uint32_t count = readLe32(blk.data.data() + pos);
            pos += 4;
            for (uint32_t i = 0; i < count && pos + 4 <= blk.data.size(); ++i) {
                const uint32_t l = readLe32(blk.data.data() + pos);
                pos += 4;
                if (pos + l > blk.data.size()) break;
                const std::string entry(reinterpret_cast<const char*>(blk.data.data() + pos), l);
                pos += l;
                const size_t eq = entry.find('=');
                if (eq == std::string::npos) continue;
                const std::string k = upperAscii(entry.substr(0, eq));
                if (k == "TITLE" || k == "ARTIST" || k == "ALBUM" || k == "ALBUMARTIST" ||
                    k == "GENRE" || k == "COMMENT" || k == "DESCRIPTION" ||
                    k == "TRACKNUMBER" || k == "DISCNUMBER" || k == "DATE" || k == "YEAR") continue;
                keptComments.push_back(entry);
            }
        }
    }
    auto pushField = [&](const char* k, const std::string& v) {
        if (!v.empty()) keptComments.push_back(std::string(k) + "=" + v);
    };
    pushField("TITLE", next.title);
    pushField("ARTIST", next.artist);
    pushField("ALBUM", next.album);
    pushField("ALBUMARTIST", next.albumArtist);
    pushField("GENRE", next.genre);
    pushField("COMMENT", next.comment);
    if (next.track > 0) pushField("TRACKNUMBER", std::to_string(next.track));
    if (next.disc > 0) pushField("DISCNUMBER", std::to_string(next.disc));
    if (next.year > 0) pushField("DATE", std::to_string(next.year));

    std::vector<FlacBlock> outBlocks;
    for (const auto& blk : split.blocks) {
        if (blk.type == 1 || blk.type == 4 || blk.type == 6) continue; // rebuild padding, comment, picture
        outBlocks.push_back(blk);
    }

    // Build Vorbis Comment block (type 4)
    {
        std::vector<uint8_t> vc;
        appendLe32(vc, static_cast<uint32_t>(vendor.size()));
        vc.insert(vc.end(), vendor.begin(), vendor.end());
        appendLe32(vc, static_cast<uint32_t>(keptComments.size()));
        for (const auto& c : keptComments) {
            appendLe32(vc, static_cast<uint32_t>(c.size()));
            vc.insert(vc.end(), c.begin(), c.end());
        }
        outBlocks.push_back({4, std::move(vc)});
    }
    // Build Picture block (type 6)
    if (next.cover.has_value()) {
        std::vector<uint8_t> pb;
        appendBe32(pb, static_cast<uint32_t>(next.cover->type));
        appendBe32(pb, static_cast<uint32_t>(next.cover->mime.size()));
        pb.insert(pb.end(), next.cover->mime.begin(), next.cover->mime.end());
        appendBe32(pb, 0); // description length
        appendBe32(pb, 0); // width
        appendBe32(pb, 0); // height
        appendBe32(pb, 0); // depth
        appendBe32(pb, 0); // colors
        appendBe32(pb, static_cast<uint32_t>(next.cover->data.size()));
        pb.insert(pb.end(), next.cover->data.begin(), next.cover->data.end());
        outBlocks.push_back({6, std::move(pb)});
    }
    // Padding block (type 1, 1024 bytes)
    outBlocks.push_back({1, std::vector<uint8_t>(1024, 0)});

    std::vector<uint8_t> out;
    out.insert(out.end(), {'f', 'L', 'a', 'C'});
    for (size_t i = 0; i < outBlocks.size(); ++i) {
        const bool isLast = (i + 1 == outBlocks.size());
        out.push_back(static_cast<uint8_t>((isLast ? 0x80 : 0x00) | (outBlocks[i].type & 0x7F)));
        appendBe24(out, static_cast<uint32_t>(outBlocks[i].data.size()));
        out.insert(out.end(), outBlocks[i].data.begin(), outBlocks[i].data.end());
    }
    out.insert(out.end(), orig.begin() + split.audioStart, orig.end());
    return out;
}

// ---- MP4 / M4A (moov/udta/meta/ilst + covr + stco/co64 shift) ----

struct Mp4Box {
    std::string type;
    size_t offset = 0;
    size_t headerSize = 8;
    uint64_t size = 0;
    size_t payloadOffset() const { return offset + headerSize; }
    size_t payloadSize() const { return static_cast<size_t>(size - headerSize); }
};

std::vector<Mp4Box> parseMp4Boxes(const uint8_t* data, size_t start, size_t end) {
    std::vector<Mp4Box> boxes;
    size_t pos = start;
    while (pos + 8 <= end) {
        uint64_t sz = readBe32(data + pos);
        const std::string type(reinterpret_cast<const char*>(data + pos + 4), 4);
        size_t hdr = 8;
        if (sz == 1) {
            if (pos + 16 > end) break;
            sz = readBe64(data + pos + 8);
            hdr = 16;
        } else if (sz == 0) {
            sz = end - pos;
        }
        if (sz < hdr || pos + sz > end) break;
        boxes.push_back({type, pos, hdr, sz});
        pos += static_cast<size_t>(sz);
    }
    return boxes;
}

std::vector<uint8_t> makeMp4Box(std::string_view type, const std::vector<uint8_t>& payload) {
    std::vector<uint8_t> out;
    out.reserve(8 + payload.size());
    appendBe32(out, static_cast<uint32_t>(8 + payload.size()));
    out.insert(out.end(), type.begin(), type.begin() + 4);
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}

std::vector<uint8_t> makeMp4DataAtom(uint32_t dataType, const uint8_t* data, size_t len) {
    std::vector<uint8_t> payload;
    appendBe32(payload, dataType); // type indicator
    appendBe32(payload, 0);        // locale
    payload.insert(payload.end(), data, data + len);
    return makeMp4Box("data", payload);
}

std::vector<uint8_t> makeMp4TextItem(std::string_view atomType, std::string_view utf8) {
    const auto dataBox = makeMp4DataAtom(1, reinterpret_cast<const uint8_t*>(utf8.data()), utf8.size());
    return makeMp4Box(atomType, dataBox);
}

std::vector<uint8_t> makeMp4PairItem(std::string_view atomType, int num) {
    uint8_t raw[8]{};
    raw[2] = static_cast<uint8_t>((num >> 8) & 0xFF);
    raw[3] = static_cast<uint8_t>(num & 0xFF);
    return makeMp4Box(atomType, makeMp4DataAtom(0, raw, 8));
}

bool shiftMp4ChunkOffsets(std::vector<uint8_t>& moov, int64_t delta, size_t start, size_t end) {
    if (delta == 0) return true;
    const auto boxes = parseMp4Boxes(moov.data(), start, end);
    for (const auto& b : boxes) {
        if (b.type == "moov" || b.type == "trak" || b.type == "mdia" || b.type == "minf" || b.type == "stbl") {
            if (!shiftMp4ChunkOffsets(moov, delta, b.payloadOffset(), b.offset + static_cast<size_t>(b.size)))
                return false;
        } else if (b.type == "stco" && b.payloadSize() >= 8) {
            const uint32_t count = readBe32(moov.data() + b.payloadOffset() + 4);
            if (8ull + uint64_t(count) * 4ull > b.payloadSize()) return false;
            for (uint32_t i = 0; i < count; ++i) {
                const size_t at = b.payloadOffset() + 8 + size_t(i) * 4;
                const int64_t v = static_cast<int64_t>(readBe32(moov.data() + at)) + delta;
                if (v < 0 || v > static_cast<int64_t>(0xFFFFFFFFu)) return false;
                writeBe32At(moov, at, static_cast<uint32_t>(v));
            }
        } else if (b.type == "co64" && b.payloadSize() >= 8) {
            const uint32_t count = readBe32(moov.data() + b.payloadOffset() + 4);
            if (8ull + uint64_t(count) * 8ull > b.payloadSize()) return false;
            for (uint32_t i = 0; i < count; ++i) {
                const size_t at = b.payloadOffset() + 8 + size_t(i) * 8;
                const int64_t v = static_cast<int64_t>(readBe64(moov.data() + at)) + delta;
                if (v < 0) return false;
                writeBe64At(moov, at, static_cast<uint64_t>(v));
            }
        }
    }
    return true;
}

const std::string kAtomTitle = "\xA9" "nam";
const std::string kAtomArtist = "\xA9" "ART";
const std::string kAtomAlbum = "\xA9" "alb";
const std::string kAtomYear = "\xA9" "day";
const std::string kAtomGenre = "\xA9" "gen";
const std::string kAtomComment = "\xA9" "cmt";

Tags readMp4Ilst(const uint8_t* data, size_t start, size_t end) {
    Tags t;
    for (const auto& item : parseMp4Boxes(data, start, end)) {
        for (const auto& sub : parseMp4Boxes(data, item.payloadOffset(), item.offset + static_cast<size_t>(item.size))) {
            if (sub.type != "data" || sub.payloadSize() < 8) continue;
            const uint32_t dType = readBe32(data + sub.payloadOffset());
            const uint8_t* vPtr = data + sub.payloadOffset() + 8;
            const size_t vLen = sub.payloadSize() - 8;
            const std::string text = (dType == 1) ? trim(std::string(reinterpret_cast<const char*>(vPtr), vLen)) : std::string();
            if (item.type == kAtomTitle) t.title = text;
            else if (item.type == kAtomArtist) t.artist = text;
            else if (item.type == kAtomAlbum) t.album = text;
            else if (item.type == "aART") t.albumArtist = text;
            else if (item.type == kAtomGenre) t.genre = text;
            else if (item.type == kAtomComment) t.comment = text;
            else if (item.type == kAtomYear) t.year = parseLeadingInt(text);
            else if (item.type == "trkn" && vLen >= 4) t.track = readBe16(vPtr + 2);
            else if (item.type == "disk" && vLen >= 4) t.disc = readBe16(vPtr + 2);
            else if (item.type == "covr" && !t.cover.has_value() && vLen > 0) {
                Picture pic;
                pic.data.assign(vPtr, vPtr + vLen);
                std::string detMime;
                pic.mime = validateCoverImage(pic.data, detMime) ? detMime : (dType == 14 ? "image/png" : "image/jpeg");
                t.cover = std::move(pic);
            }
        }
    }
    return t;
}

bool readMp4Tags(const std::vector<uint8_t>& bytes, Tags& out) {
    out = {};
    const auto top = parseMp4Boxes(bytes.data(), 0, bytes.size());
    for (const auto& b : top) {
        if (b.type != "moov") continue;
        for (const auto& m : parseMp4Boxes(bytes.data(), b.payloadOffset(), b.offset + static_cast<size_t>(b.size))) {
            if (m.type != "udta") continue;
            for (const auto& u : parseMp4Boxes(bytes.data(), m.payloadOffset(), m.offset + static_cast<size_t>(m.size))) {
                if (u.type != "meta" || u.payloadSize() < 4) continue;
                for (const auto& mt : parseMp4Boxes(bytes.data(), u.payloadOffset() + 4, u.offset + static_cast<size_t>(u.size))) {
                    if (mt.type == "ilst") {
                        out = readMp4Ilst(bytes.data(), mt.payloadOffset(), mt.offset + static_cast<size_t>(mt.size));
                        return true;
                    }
                }
            }
        }
        return true; // valid moov without ilst
    }
    return false;
}

bool buildMp4(const std::vector<uint8_t>& orig, const Tags& next, std::vector<uint8_t>& out, std::string& error) {
    const auto top = parseMp4Boxes(orig.data(), 0, orig.size());
    const Mp4Box* moovBox = nullptr;
    size_t moovIdx = 0;
    size_t mdatOffset = std::numeric_limits<size_t>::max();
    for (size_t i = 0; i < top.size(); ++i) {
        if (top[i].type == "moov") { moovBox = &top[i]; moovIdx = i; }
        if (top[i].type == "mdat" && mdatOffset == std::numeric_limits<size_t>::max()) mdatOffset = top[i].offset;
    }
    if (!moovBox) { error = "MP4 missing moov atom"; return false; }

    // Gather existing untouched ilst atoms & non-udta moov children.
    std::vector<uint8_t> keptIlst;
    std::vector<uint8_t> moovOther;
    std::vector<uint8_t> udtaOther;
    std::vector<uint8_t> metaHdlr;
    auto isEdited = [](std::string_view t) {
        return t == kAtomTitle || t == kAtomArtist || t == kAtomAlbum || t == "aART" ||
               t == kAtomGenre || t == kAtomComment || t == kAtomYear ||
               t == "trkn" || t == "disk" || t == "covr";
    };
    for (const auto& mc : parseMp4Boxes(orig.data(), moovBox->payloadOffset(), moovBox->offset + static_cast<size_t>(moovBox->size))) {
        if (mc.type != "udta") {
            moovOther.insert(moovOther.end(), orig.begin() + mc.offset, orig.begin() + mc.offset + static_cast<size_t>(mc.size));
            continue;
        }
        for (const auto& uc : parseMp4Boxes(orig.data(), mc.payloadOffset(), mc.offset + static_cast<size_t>(mc.size))) {
            if (uc.type != "meta" || uc.payloadSize() < 4) {
                udtaOther.insert(udtaOther.end(), orig.begin() + uc.offset, orig.begin() + uc.offset + static_cast<size_t>(uc.size));
                continue;
            }
            for (const auto& mt : parseMp4Boxes(orig.data(), uc.payloadOffset() + 4, uc.offset + static_cast<size_t>(uc.size))) {
                if (mt.type == "hdlr") {
                    metaHdlr.assign(orig.begin() + mt.offset, orig.begin() + mt.offset + static_cast<size_t>(mt.size));
                } else if (mt.type == "ilst") {
                    for (const auto& it : parseMp4Boxes(orig.data(), mt.payloadOffset(), mt.offset + static_cast<size_t>(mt.size))) {
                        if (!isEdited(it.type)) {
                            keptIlst.insert(keptIlst.end(), orig.begin() + it.offset, orig.begin() + it.offset + static_cast<size_t>(it.size));
                        }
                    }
                }
            }
        }
    }

    auto appendAtom = [&](const std::vector<uint8_t>& atom) { keptIlst.insert(keptIlst.end(), atom.begin(), atom.end()); };
    if (!next.title.empty()) appendAtom(makeMp4TextItem(kAtomTitle, next.title));
    if (!next.artist.empty()) appendAtom(makeMp4TextItem(kAtomArtist, next.artist));
    if (!next.album.empty()) appendAtom(makeMp4TextItem(kAtomAlbum, next.album));
    if (!next.albumArtist.empty()) appendAtom(makeMp4TextItem("aART", next.albumArtist));
    if (!next.genre.empty()) appendAtom(makeMp4TextItem(kAtomGenre, next.genre));
    if (!next.comment.empty()) appendAtom(makeMp4TextItem(kAtomComment, next.comment));
    if (next.year > 0) appendAtom(makeMp4TextItem(kAtomYear, std::to_string(next.year)));
    if (next.track > 0) appendAtom(makeMp4PairItem("trkn", next.track));
    if (next.disc > 0) appendAtom(makeMp4PairItem("disk", next.disc));
    if (next.cover.has_value()) {
        const uint32_t dt = (next.cover->mime == "image/png") ? 14u : 13u;
        appendAtom(makeMp4Box("covr", makeMp4DataAtom(dt, next.cover->data.data(), next.cover->data.size())));
    }

    if (metaHdlr.empty()) {
        std::vector<uint8_t> hp(25, 0);
        std::memcpy(hp.data() + 8, "mdir", 4);
        std::memcpy(hp.data() + 12, "appl", 4);
        metaHdlr = makeMp4Box("hdlr", hp);
    }

    std::vector<uint8_t> metaPayload(4, 0); // fullbox version/flags
    metaPayload.insert(metaPayload.end(), metaHdlr.begin(), metaHdlr.end());
    const auto ilstBox = makeMp4Box("ilst", keptIlst);
    metaPayload.insert(metaPayload.end(), ilstBox.begin(), ilstBox.end());
    const auto metaBox = makeMp4Box("meta", metaPayload);

    udtaOther.insert(udtaOther.end(), metaBox.begin(), metaBox.end());
    const auto udtaBox = makeMp4Box("udta", udtaOther);

    moovOther.insert(moovOther.end(), udtaBox.begin(), udtaBox.end());
    std::vector<uint8_t> newMoov = makeMp4Box("moov", moovOther);

    // If moov precedes mdat, shift chunk offsets (stco / co64) by exact size delta.
    if (moovBox->offset < mdatOffset) {
        const int64_t delta = static_cast<int64_t>(newMoov.size()) - static_cast<int64_t>(moovBox->size);
        if (!shiftMp4ChunkOffsets(newMoov, delta, 8, newMoov.size())) {
            error = "failed to update MP4 stco/co64 chunk offsets";
            return false;
        }
    }

    out.clear();
    out.reserve(orig.size() + newMoov.size());
    for (size_t i = 0; i < top.size(); ++i) {
        if (i == moovIdx) out.insert(out.end(), newMoov.begin(), newMoov.end());
        else out.insert(out.end(), orig.begin() + top[i].offset, orig.begin() + top[i].offset + static_cast<size_t>(top[i].size));
    }
    return true;
}

std::string computePayloadHash(Format fmt, const std::vector<uint8_t>& bytes) {
    if (fmt == Format::Mp3) {
        Mp3Split s;
        if (!parseMp3(bytes, s)) return {};
        return sha256Hex(bytes.data() + s.audioStart, s.audioEnd - s.audioStart);
    }
    if (fmt == Format::Flac) {
        FlacSplit s;
        if (!parseFlac(bytes, s)) return {};
        return sha256Hex(bytes.data() + s.audioStart, bytes.size() - s.audioStart);
    }
    if (fmt == Format::Mp4) {
        std::vector<uint8_t> concat;
        for (const auto& b : parseMp4Boxes(bytes.data(), 0, bytes.size())) {
            if (b.type == "mdat") {
                concat.insert(concat.end(), bytes.begin() + b.payloadOffset(),
                              bytes.begin() + b.offset + static_cast<size_t>(b.size));
            }
        }
        return sha256Hex(concat.data(), concat.size());
    }
    return {};
}

fs::path makeSiblingTempPath(const fs::path& target) {
    std::mt19937_64 rng(std::random_device{}());
    const uint64_t r = rng();
    const DWORD pid = ::GetCurrentProcessId();
    wchar_t suffix[64]{};
    std::swprintf(suffix, 64, L".omnitune-tag-%lu-%08llx.tmp",
                  static_cast<unsigned long>(pid), static_cast<unsigned long long>(r & 0xFFFFFFFFull));
    return target.parent_path() / (target.filename().wstring() + suffix);
}

} // namespace

const char* formatName(Format format) {
    switch (format) {
    case Format::Mp3: return "MP3";
    case Format::Flac: return "FLAC";
    case Format::Mp4: return "MP4";
    default: return "";
    }
}

bool writableExtension(const fs::path& file) {
    const std::string ext = lowerAscii(file.extension().string());
    return ext == ".mp3" || ext == ".flac" || ext == ".m4a" || ext == ".mp4" || ext == ".m4b";
}

bool Edit::empty() const {
    return !title && !artist && !album && !albumArtist && !genre && !comment &&
           !track && !disc && !year && cover == CoverMode::Keep;
}

bool validateCoverImage(const std::vector<uint8_t>& bytes, std::string& outMime) {
    if (bytes.empty() || bytes.size() > kMaxCoverImageBytes) return false;
    if (bytes.size() >= 3 && bytes[0] == 0xFF && bytes[1] == 0xD8 && bytes[2] == 0xFF) {
        outMime = "image/jpeg";
        return true;
    }
    if (bytes.size() >= 8 && bytes[0] == 0x89 && bytes[1] == 0x50 && bytes[2] == 0x4E && bytes[3] == 0x47 &&
        bytes[4] == 0x0D && bytes[5] == 0x0A && bytes[6] == 0x1A && bytes[7] == 0x0A) {
        outMime = "image/png";
        return true;
    }
    return false;
}

Tags applyEdit(Tags base, const Edit& edit) {
    if (edit.title) base.title = trim(*edit.title);
    if (edit.artist) base.artist = trim(*edit.artist);
    if (edit.album) base.album = trim(*edit.album);
    if (edit.albumArtist) base.albumArtist = trim(*edit.albumArtist);
    if (edit.genre) base.genre = trim(*edit.genre);
    if (edit.comment) base.comment = trim(*edit.comment);
    if (edit.track) base.track = (std::max)(0, *edit.track);
    if (edit.disc) base.disc = (std::max)(0, *edit.disc);
    if (edit.year) base.year = (std::max)(0, *edit.year);
    if (edit.cover == Edit::CoverMode::Remove) base.cover.reset();
    else if (edit.cover == Edit::CoverMode::Set) {
        Picture p = edit.picture;
        p.type = 3;
        std::string mime;
        if (validateCoverImage(p.data, mime)) p.mime = mime;
        base.cover = std::move(p);
    }
    return base;
}

ReadResult read(const fs::path& file) {
    ReadResult res;
    std::vector<uint8_t> bytes;
    if (!readFileBytes(file, bytes, res.error)) return res;
    res.format = detectFormat(file, bytes);
    if (res.format == Format::Mp3) {
        Mp3Split s;
        if (!parseMp3(bytes, s)) { res.error = "corrupt MP3 ID3v2 header"; return res; }
        res.tags = tagsFromMp3(s);
        res.ok = true;
    } else if (res.format == Format::Flac) {
        FlacSplit s;
        if (!parseFlac(bytes, s)) { res.error = "corrupt FLAC metadata blocks"; return res; }
        res.tags = tagsFromFlac(s);
        res.ok = true;
    } else if (res.format == Format::Mp4) {
        if (!readMp4Tags(bytes, res.tags)) { res.error = "corrupt MP4 container"; return res; }
        res.ok = true;
    } else {
        res.error = "unsupported audio format";
    }
    return res;
}

std::string audioPayloadSha256(const fs::path& file) {
    std::vector<uint8_t> bytes;
    std::string err;
    if (!readFileBytes(file, bytes, err)) return {};
    return computePayloadHash(detectFormat(file, bytes), bytes);
}

WriteResult write(const fs::path& file, const Edit& edit) {
    WriteResult res;
    std::error_code ec;
    if (!fs::exists(file, ec)) {
        res.status = WriteStatus::NotFound;
        res.error = "audio file not found";
        return res;
    }
    if (edit.cover == Edit::CoverMode::Set) {
        std::string mime;
        if (!validateCoverImage(edit.picture.data, mime)) {
            res.status = WriteStatus::InvalidImage;
            res.error = "cover image must be a valid JPEG or PNG under 10 MB";
            return res;
        }
    }
    const DWORD attrs = ::GetFileAttributesW(file.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_READONLY)) {
        res.status = WriteStatus::ReadOnly;
        res.error = "file is read-only";
        return res;
    }

    std::vector<uint8_t> orig;
    if (!readFileBytes(file, orig, res.error)) {
        res.status = WriteStatus::IoError;
        return res;
    }
    const Format fmt = detectFormat(file, orig);
    if (fmt == Format::Unknown) {
        res.status = WriteStatus::Unsupported;
        res.error = "only MP3, FLAC, and M4A/MP4 files are supported for tag editing";
        return res;
    }

    const std::string origHash = computePayloadHash(fmt, orig);
    std::vector<uint8_t> rebuilt;
    Tags expected;

    if (fmt == Format::Mp3) {
        Mp3Split s;
        if (!parseMp3(orig, s)) { res.status = WriteStatus::Corrupt; res.error = "corrupt MP3 header"; return res; }
        expected = applyEdit(tagsFromMp3(s), edit);
        rebuilt = buildMp3(orig, s, expected);
    } else if (fmt == Format::Flac) {
        FlacSplit s;
        if (!parseFlac(orig, s)) { res.status = WriteStatus::Corrupt; res.error = "corrupt FLAC blocks"; return res; }
        expected = applyEdit(tagsFromFlac(s), edit);
        rebuilt = buildFlac(orig, s, expected);
    } else {
        Tags cur;
        if (!readMp4Tags(orig, cur)) { res.status = WriteStatus::Corrupt; res.error = "corrupt MP4 container"; return res; }
        expected = applyEdit(std::move(cur), edit);
        if (!buildMp4(orig, expected, rebuilt, res.error)) {
            res.status = WriteStatus::Corrupt;
            return res;
        }
    }

    // Write sibling temp file -> flush -> readback integrity check -> atomic MoveFileExW.
    const fs::path tempPath = makeSiblingTempPath(file);
    auto cleanupTemp = [&] {
        std::error_code rmEc;
        fs::remove(tempPath, rmEc);
    };

    {
        std::ofstream out(tempPath, std::ios::binary | std::ios::trunc);
        if (!out) {
            res.status = WriteStatus::IoError;
            res.error = "could not create temporary file";
            return res;
        }
        out.write(reinterpret_cast<const char*>(rebuilt.data()), static_cast<std::streamsize>(rebuilt.size()));
        out.flush();
        out.close();
        if (!out.good()) {
            cleanupTemp();
            res.status = WriteStatus::IoError;
            res.error = "failed writing temporary file";
            return res;
        }
    }

    // Verify exact audio payload preservation & tag round-trip before replacing original.
    const std::string newHash = audioPayloadSha256(tempPath);
    const ReadResult verify = read(tempPath);
    if (origHash.empty() || newHash != origHash || !verify.ok || verify.tags != expected) {
        cleanupTemp();
        res.status = WriteStatus::VerifyFailed;
        res.error = "tag verification or audio payload integrity check failed; original file untouched";
        return res;
    }

    if (!::MoveFileExW(tempPath.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD winErr = ::GetLastError();
        cleanupTemp();
        res.status = (winErr == ERROR_SHARING_VIOLATION || winErr == ERROR_ACCESS_DENIED)
                         ? WriteStatus::InUse : WriteStatus::IoError;
        res.error = res.status == WriteStatus::InUse
                        ? "file is currently in use by another program or playback"
                        : "atomic replace failed";
        return res;
    }

    res.status = WriteStatus::Ok;
    return res;
}

} // namespace ot::audio::tags
