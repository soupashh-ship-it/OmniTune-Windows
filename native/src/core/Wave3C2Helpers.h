#pragma once
// Wave 3C-2 helpers (final 6 items to reach 100.0% vs. ShadeTube 0.18.0):
// - D7-13: Dynamic radio-browser.info parseTags() directory & filter
// - D7-21: Original stream quality preservation policy (no re-encode, app data dir)
// - D7-26: .oga extension, Vorbis/Opus comment & METADATA_BLOCK_PICTURE reader, extended folder art
// - D8-03: Shared queue guest attribution (addedBy) & strict monotonic add-order sequence
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ot::core {

namespace fs = std::filesystem;

// ---------------------------------------------------------------------------
// D7-13: Dynamic radio-browser.info tag directory
// ---------------------------------------------------------------------------
struct RadioTagEntry {
    std::string name;
    int stationCount = 0;
};

std::vector<RadioTagEntry> parseRadioTagsJson(std::string_view json);
std::vector<RadioTagEntry> filterRadioTags(const std::vector<RadioTagEntry>& tags, std::string_view query,
                                           std::size_t maxResults = 32);

// ---------------------------------------------------------------------------
// D7-21: Original stream quality preservation (0.18.0 default model)
// ---------------------------------------------------------------------------
struct DownloadQualityPolicy {
    bool preserveOriginalStream = true; // 0.18.0 default: no forced MP3 re-encode
    bool useAppDataFolder = true;       // 0.18.0 default: managed app-data downloads folder
    int fallbackMp3Kbps = 320;
};

std::wstring resolveOriginalStreamExtension(std::string_view mimeOrCodec);

// ---------------------------------------------------------------------------
// D7-26: Full local audio formats (.oga included), Vorbis/Opus tags & folder art
// ---------------------------------------------------------------------------
bool isSupportedLocalAudioExtension(std::wstring_view extLower);

struct VorbisTagMetadata {
    std::string title;
    std::string artist;
    std::string album;
    std::string genre;
    std::string date;
    std::string trackNumber;
    std::vector<uint8_t> embeddedPicture; // Decoded from FLAC PICTURE block inside METADATA_BLOCK_PICTURE
};

// Parses raw Ogg Vorbis / Opus file bytes (or raw Vorbis comment block) for tags & embedded art.
std::optional<VorbisTagMetadata> parseOggVorbisOpusTags(const std::vector<uint8_t>& fileBytes);

// Discovers folder artwork matching cover/folder/front/album/portada/carátula/AlbumArt_* (.jpg/.png/.webp)
// or sole image file in the directory.
std::optional<fs::path> findExtendedFolderArt(const fs::path& dir);

// ---------------------------------------------------------------------------
// D8-03: Shared queue guest attribution & strict monotonic add-order
// ---------------------------------------------------------------------------
struct SharedQueueItem {
    std::string trackId;
    std::string title;
    std::string addedBy; // Guest or host display name
    uint64_t addSeq = 0; // Strict monotonic add-order sequence
};

class SharedQueueOrder {
public:
    SharedQueueItem append(std::string trackId, std::string title, std::string addedBy);
    void mergeRemote(const std::vector<SharedQueueItem>& incoming);
    const std::vector<SharedQueueItem>& items() const { return items_; }
    static std::wstring formatGuestAttributionBadge(std::string_view addedBy);

private:
    uint64_t nextSeq_ = 0;
    std::vector<SharedQueueItem> items_;
};

} // namespace ot::core
