#include "audio/OggDecode.h"

#include <opusfile.h>
#include <vorbis/vorbisfile.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace ot::audio {

namespace {

} // namespace

bool looksLikeOgg(const std::filesystem::path& file) {
    std::FILE* handle = _wfopen(file.c_str(), L"rb");
    if (!handle) return false;
    char magic[4]{};
    const size_t read = std::fread(magic, 1, 4, handle);
    std::fclose(handle);
    return read == 4 && std::memcmp(magic, "OggS", 4) == 0;
}

OggDecodeResult decodeOggFile(const std::filesystem::path& file, size_t maxFrames, std::vector<float>* pcmOut) {
    OggDecodeResult result;
    double sumSquares = 0.0;
    size_t counted = 0;

    const std::string narrow = file.string();

    // ---- Ogg Opus ----------------------------------------------------------------------------------
    if (OggOpusFile* opus = op_open_file(narrow.c_str(), nullptr)) {
        result.isOpus = true;
        const OpusHead* head = op_head(opus, 0);
        if (!head || head->channel_count <= 0 || head->channel_count > 8) {
            op_free(opus);
            result.error = "unsupported Ogg Opus channel count";
            return result;
        }
        result.channels = static_cast<uint32_t>(head->channel_count);
        result.sampleRate = 48000;

        const int chunk = 5760;
        std::vector<float> buffer(static_cast<size_t>(chunk) * result.channels);
        int link = 0;
        while (maxFrames == 0 || result.frames < maxFrames) {
            const int read = op_read_float(opus, buffer.data(),
                                           static_cast<int>(buffer.size()), &link);
            if (read <= 0) break;
            const size_t samples = static_cast<size_t>(read) * result.channels;
            for (size_t i = 0; i < samples; ++i) {
                sumSquares += static_cast<double>(buffer[i]) * buffer[i];
                result.peak = std::max(result.peak, std::fabs(buffer[i]));
            }
            counted += samples;
            if (pcmOut) pcmOut->insert(pcmOut->end(), buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(samples));
            result.frames += static_cast<size_t>(read);
        }
        op_free(opus);
        result.ok = result.frames > 0;
        result.rms = counted ? std::sqrt(sumSquares / static_cast<double>(counted)) : 0.0;
        if (!result.ok) result.error = "no Opus frames";
        return result;
    }

    // ---- Ogg Vorbis --------------------------------------------------------------------------------
    OggVorbis_File vorbis;
    if (ov_fopen(narrow.c_str(), &vorbis) == 0) {
        vorbis_info* info = ov_info(&vorbis, -1);
        if (!info || info->channels <= 0 || info->channels > 8 || info->rate <= 0) {
            ov_clear(&vorbis);
            result.error = "unsupported Ogg Vorbis format";
            return result;
        }
        result.channels = static_cast<uint32_t>(info->channels);
        result.sampleRate = static_cast<uint32_t>(info->rate);

        float** pcm = nullptr;
        int section = 0;
        while (maxFrames == 0 || result.frames < maxFrames) {
            const long read = ov_read_float(&vorbis, &pcm, 4096, &section);
            if (read == OV_HOLE) continue;
            if (read <= 0) break;
            const vorbis_info* curInfo = ov_info(&vorbis, section);
            if (!curInfo || curInfo->channels <= 0 || curInfo->rate <= 0 ||
                static_cast<uint32_t>(curInfo->channels) != result.channels ||
                static_cast<uint32_t>(curInfo->rate) != result.sampleRate) {
                break;
            }
            const size_t channels = result.channels;
            for (long i = 0; i < read; ++i) {
                for (size_t c = 0; c < channels; ++c) {
                    const float sample = pcm[c][i];
                    sumSquares += static_cast<double>(sample) * sample;
                    result.peak = std::max(result.peak, std::fabs(sample));
                    if (pcmOut) pcmOut->push_back(sample);
                }
                counted += channels;
            }
            result.frames += static_cast<size_t>(read);
        }
        ov_clear(&vorbis);
        result.ok = result.frames > 0;
        result.rms = counted ? std::sqrt(sumSquares / static_cast<double>(counted)) : 0.0;
        if (!result.ok) result.error = "no Vorbis frames";
        return result;
    }

    result.error = "not an Ogg Opus or Vorbis file";
    return result;
}

} // namespace ot::audio
