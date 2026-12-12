#pragma once

#include "lyrics/LyricsSync.h"

#include <optional>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ot::lyrics {

struct LrcDocument {
    std::vector<SyncLine> lines;
    std::vector<std::string> metadataLines;
    int64_t offsetMs = 0;
};

// Reads UTF-8 LRC with optional BOM, metadata, [offset:], and multiple timestamps on one lyric line.
// Returns nullopt for invalid UTF-8, malformed numeric fields, or documents over the sync-editor line limit.
std::optional<LrcDocument> parseLrc(std::string_view utf8);

// Writes canonical UTF-8 LRC while preserving non-offset metadata from the source document.
std::string serializeLrc(const LrcDocument& document, std::span<const SyncLine> lines);

// File helpers enforce the parser's 16 MiB bound and use the core atomic replace for saves.
std::optional<LrcDocument> readLrcFile(const std::filesystem::path& path);
bool writeLrcFile(const std::filesystem::path& path, const LrcDocument& document,
                  std::span<const SyncLine> lines);

} // namespace ot::lyrics
