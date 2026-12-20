// Binary audio tag & embedded cover art reader/writer (Wave 1C D7-27).
// Supports MP3 (ID3v2.3 / ID3v2.4), FLAC (Vorbis Comment + METADATA_BLOCK_PICTURE),
// and M4A/MP4 (moov/udta/meta/ilst + covr with stco/co64 chunk offset shifting).
// Atomic crash-safe write: sibling temp file -> flush -> audio payload SHA-256 & tag readback verification
// -> MoveFileExW(MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH).
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ot::audio::tags {

namespace fs = std::filesystem;

inline constexpr size_t kMaxCoverImageBytes = 10ull * 1024 * 1024; // 10 MiB hard cap

enum class Format { Unknown, Mp3, Flac, Mp4 };

const char* formatName(Format format);
bool writableExtension(const fs::path& file);

struct Picture {
    std::vector<uint8_t> data;
    std::string mime; // "image/jpeg" or "image/png"
    int type = 3;     // 3 = Front cover
    bool operator==(const Picture&) const = default;
};

struct Tags {
    std::string title;
    std::string artist;
    std::string album;
    std::string albumArtist;
    std::string genre;
    std::string comment;
    int track = 0;
    int disc = 0;
    int year = 0;
    std::optional<Picture> cover;
    bool operator==(const Tags&) const = default;
};

struct Edit {
    std::optional<std::string> title;
    std::optional<std::string> artist;
    std::optional<std::string> album;
    std::optional<std::string> albumArtist;
    std::optional<std::string> genre;
    std::optional<std::string> comment;
    std::optional<int> track;
    std::optional<int> disc;
    std::optional<int> year;
    enum class CoverMode { Keep, Set, Remove };
    CoverMode cover = CoverMode::Keep;
    Picture picture;

    bool empty() const;
};

struct ReadResult {
    bool ok = false;
    Format format = Format::Unknown;
    Tags tags;
    std::string error;
};

enum class WriteStatus {
    Ok,
    Unsupported,
    NotFound,
    InvalidImage,
    ReadOnly,
    InUse,
    Corrupt,
    VerifyFailed,
    IoError,
};

struct WriteResult {
    WriteStatus status = WriteStatus::IoError;
    std::string error;
    bool ok() const { return status == WriteStatus::Ok; }
};

// Validates image bytes: non-empty, <= kMaxCoverImageBytes, JPEG or PNG magic header.
// Populates outMime with "image/jpeg" or "image/png".
bool validateCoverImage(const std::vector<uint8_t>& bytes, std::string& outMime);

// Reads tags & embedded front cover from MP3, FLAC, or M4A/MP4.
ReadResult read(const fs::path& file);

// Applies an Edit to Tags (mirrors what write() verifies on readback).
Tags applyEdit(Tags base, const Edit& edit);

// Atomically writes single-track or batch edits with audio payload SHA-256 verification.
WriteResult write(const fs::path& file, const Edit& edit);

// Computes SHA-256 hex digest of the raw audio payload bytes only (exposed for tests).
std::string audioPayloadSha256(const fs::path& file);

} // namespace ot::audio::tags
