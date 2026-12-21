#pragma once
// Offscreen PNG Share Card generator (D4-21) & Lyrics Share Card (D5-11):
// 1080px short edge (kExportScale=3, kShortEdgeUnits=360), 4 styles (Gradient/Blurred/Dark/Light),
// 3 ratios (Square/Story/Wide), fixed dark/light/onColor inks, WIC PNG encoding, atomic save,
// and Win32 clipboard copy (CF_DIB + "PNG").

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace ot::core {

enum class ShareCardRatio : uint8_t {
    Square = 0, // 1:1 (1080 x 1080)
    Story = 1,  // 9:16 (1080 x 1920)
    Wide = 2,   // 16:9 (1920 x 1080)
};

enum class ShareCardStyle : uint8_t {
    Gradient = 0,
    Blurred = 1,
    Dark = 2,
    Light = 3,
};

struct ShareCardInk {
    uint32_t bgRgb = 0x0D0D10;
    uint32_t cardRgb = 0x14151A;
    uint32_t primaryTextRgb = 0xF2F3F6;
    uint32_t secondaryTextRgb = 0xA7ABB6;
    uint32_t accentRgb = 0xE8E8EB;
};

struct ShareCardSpec {
    ShareCardRatio ratio = ShareCardRatio::Square;
    ShareCardStyle style = ShareCardStyle::Gradient;
    bool centered = false;
    std::wstring title;
    std::wstring artist;
    std::wstring album;
    std::vector<std::wstring> lyricLines; // 0 lines -> Track Share Card; 1..6 lines -> Lyrics Share Card
    uint32_t accentRgb = 0xE8E8EB;        // Chrome default (from app icon)
    std::filesystem::path coverPath;
};

inline constexpr float kShareCardExportScale = 3.0f;
inline constexpr float kShareCardShortEdgeUnits = 360.0f;
inline constexpr std::size_t kMaxShareLyricLines = 6;

std::pair<int, int> shareCardPixelSize(ShareCardRatio ratio);
ShareCardInk resolveShareCardInk(ShareCardStyle style, uint32_t accentRgb);
std::vector<std::wstring> clampShareLyricLines(std::span<const std::wstring> allLines,
                                               std::size_t startIndex,
                                               std::size_t count);

// Renders a 32-bit BGRA bitmap at 1080px short edge using Direct2D/DirectWrite + WIC.
bool renderShareCardBgra(const ShareCardSpec& spec,
                         std::vector<uint8_t>& outBgra,
                         int& outWidth,
                         int& outHeight,
                         std::string* error = nullptr);

// Encodes the rendered card to PNG bytes in memory (WIC CLSID_WICPngEncoder).
bool encodeShareCardPng(const ShareCardSpec& spec,
                        std::vector<uint8_t>& outPngBytes,
                        int* outWidth = nullptr,
                        int* outHeight = nullptr,
                        std::string* error = nullptr);

// Atomically saves the 1080px PNG share card to disk via MoveFileExW.
bool saveShareCardPng(const ShareCardSpec& spec,
                      const std::filesystem::path& outputPath,
                      std::string* error = nullptr);

// Copies the 1080px share card to the Win32 clipboard in both CF_DIB and "PNG" formats.
bool copyShareCardToClipboard(const ShareCardSpec& spec, std::string* error = nullptr);

} // namespace ot::core
