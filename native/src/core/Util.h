// Small shared helpers: UTF-8 <-> UTF-16, whole-file IO, atomic replace, clock. Everything on the data path is
// UTF-8 with an optional BOM on read (v0.2.1 writes a BOM) and always a BOM on write.
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace ot::core {

namespace fs = std::filesystem;

std::string toUtf8(std::wstring_view text);
std::wstring toWide(std::string_view text);
// Case-, Turkish dotless-i, and diacritic-folded UTF-8 string with collapsed ASCII spaces for search and artist matching.
std::string foldForSearch(std::string_view text);
std::string urlEncode(std::string_view text);

// Reads a whole file. Strips a leading UTF-8 BOM. Empty optional on failure.
std::optional<std::string> readFileUtf8(const fs::path& path);

// Writes atomically: "<path>.tmp.<pid>" then rename over the target. Emits a UTF-8 BOM like v0.2.1.
bool writeFileUtf8(const fs::path& path, std::string_view content, bool withBom = true);

// Copies a damaged file aside as "<path>.corrupt.<unixSeconds>"; returns the backup path when it worked.
std::optional<fs::path> backupCorrupt(const fs::path& path);

int64_t nowUnixSeconds();
int64_t nowUnixMs();
std::wstring isoLocalTimestamp();   // yyyyMMdd-HHmmss-fff

} // namespace ot::core
