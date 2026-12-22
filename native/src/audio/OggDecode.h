// Ogg decoding for local files and radio: Ogg Opus through libopusfile, Ogg Vorbis through libvorbisfile. Both hand
// back interleaved float PCM, so the engine treats a local .ogg the same way as a WebM/Opus stream.
#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

struct OggOpusFile;
struct OggVorbis_File;

namespace ot::audio {

struct OggDecodeResult {
    bool ok = false;
    size_t frames = 0;
    uint32_t sampleRate = 0;
    uint32_t channels = 0;
    double rms = 0.0;
    float peak = 0.0f;
    bool isOpus = false;
    std::string error;
};

// Unicode-safe Windows _wfopen wrappers for libopusfile and libvorbisfile.
OggOpusFile* openOggOpusWide(const std::filesystem::path& file);
int openOggVorbisWide(const std::filesystem::path& file, OggVorbis_File* vorbis);

// Decodes at most maxFrames frames (0 = the whole file). pcmOut, when given, receives the samples.
OggDecodeResult decodeOggFile(const std::filesystem::path& file, size_t maxFrames = 0,
                              std::vector<float>* pcmOut = nullptr);

// True when the file starts with the OggS capture pattern (a cheap container sniff for the download path).
bool looksLikeOgg(const std::filesystem::path& file);

} // namespace ot::audio
