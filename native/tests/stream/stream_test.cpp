// WebM/Matroska demuxing and the WASAPI output-stage maths, both headless: a hand-built EBML file exercises the track
// and block readers without a network or a codec, and the maths is checked directly.
#include "audio/WasapiMath.h"
#include "audio/WebmOpus.h"
#include "audio/StreamResolver.h"
#include "TestHarness.h"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

using Bytes = std::vector<unsigned char>;

void testYouTubeVideoIdNormalization() {
    EXPECT(ot::audio::StreamResolver::normalizeVideoId("dQw4w9WgXcQ") == "dQw4w9WgXcQ");
    EXPECT(ot::audio::StreamResolver::normalizeVideoId("https://youtu.be/dQw4w9WgXcQ?t=3") == "dQw4w9WgXcQ");
    EXPECT(ot::audio::StreamResolver::normalizeVideoId("https://www.youtube.com/watch?v=dQw4w9WgXcQ&list=RD") ==
           "dQw4w9WgXcQ");
    EXPECT(!ot::audio::StreamResolver::normalizeVideoId("https://example.com/video"));
}

void putId(Bytes& out, unsigned int id, int bytes) {
    for (int i = bytes - 1; i >= 0; --i) {
        out.push_back(static_cast<unsigned char>((id >> (8 * i)) & 0xFF));
    }
}

Bytes sizeVint(uint64_t size) {
    // One-byte vint for sizes < 127, two-byte otherwise: enough for the fixture.
    if (size < 127) return {static_cast<unsigned char>(0x80 | size)};
    return {static_cast<unsigned char>(0x40 | ((size >> 8) & 0x3F)), static_cast<unsigned char>(size & 0xFF)};
}

void element(Bytes& out, unsigned int id, int idBytes, const Bytes& payload) {
    putId(out, id, idBytes);
    const Bytes size = sizeVint(payload.size());
    out.insert(out.end(), size.begin(), size.end());
    out.insert(out.end(), payload.begin(), payload.end());
}

void uintElement(Bytes& out, unsigned int id, int idBytes, uint64_t value) {
    Bytes payload;
    payload.push_back(static_cast<unsigned char>((value >> 8) & 0xFF));
    payload.push_back(static_cast<unsigned char>(value & 0xFF));
    element(out, id, idBytes, payload);
}

Bytes opusHead() {
    Bytes head;
    const char magic[] = "OpusHead";
    head.insert(head.end(), magic, magic + 8);
    head.push_back(1);        // version
    head.push_back(2);        // channels
    head.push_back(0x38);     // pre-skip 312 (LE16)
    head.push_back(0x01);
    head.push_back(0x80);     // input rate 48000 (LE32)
    head.push_back(0xBB);
    head.push_back(0x00);
    head.push_back(0x00);
    head.push_back(0x00);     // output gain
    head.push_back(0);        // mapping family
    return head;
}

Bytes buildWebm() {
    Bytes trackEntry;
    uintElement(trackEntry, 0xD7, 1, 1);                                     // TrackNumber
    element(trackEntry, 0x86, 1, Bytes{'A', '_', 'O', 'P', 'U', 'S'});       // CodecID
    element(trackEntry, 0x63A2, 2, opusHead());                              // CodecPrivate

    Bytes audio;
    uintElement(audio, 0x9F, 1, 2);                                          // Channels
    Bytes rate;
    const float sampling = 48000.0f;
    const auto* raw = reinterpret_cast<const unsigned char*>(&sampling);
    rate.insert(rate.end(), raw, raw + sizeof sampling);
    element(audio, 0xB5, 1, rate);                                           // SamplingFrequency
    element(trackEntry, 0xE1, 1, audio);                                     // Audio

    Bytes tracks;
    element(tracks, 0xAE, 1, trackEntry);

    // Cluster: timestamp 0, one keyframe SimpleBlock with a 3-byte payload.
    Bytes cluster;
    uintElement(cluster, 0xE7, 1, 0);
    Bytes block{0x81, 0x00, 0x00, 0x80, 0xAA, 0xBB, 0xCC};
    element(cluster, 0xA3, 1, block);

    Bytes segment;
    element(segment, 0x1654AE6B, 4, tracks);
    element(segment, 0x1F43B675, 4, cluster);

    Bytes file;
    element(file, 0x18538067, 4, segment);
    return file;
}

void testWebmDemux() {
    const auto path = std::filesystem::temp_directory_path() /
                      ("omnitune-webm-" + std::to_string(::GetCurrentProcessId()) + ".webm");
    const Bytes bytes = buildWebm();
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }

    ot::audio::WebmOpusReader reader;
    std::string error;
    const bool opened = reader.open(path, &error);
    EXPECT(opened);
    if (!opened) {
        std::fprintf(stderr, "open failed: %s\n", error.c_str());
    } else {
        const auto& track = reader.track();
        EXPECT(track.valid);
        EXPECT_EQ(track.channels, static_cast<unsigned char>(2));
        EXPECT_EQ(track.sampleRate, static_cast<uint32_t>(48000));
        EXPECT_EQ(track.preSkip, static_cast<int16_t>(312));

        std::vector<unsigned char> packet;
        int64_t timestamp = -1;
        const bool got = reader.nextPacket(packet, timestamp);
        EXPECT(got);
        EXPECT_EQ(packet.size(), static_cast<size_t>(3));
        EXPECT_EQ(timestamp, static_cast<int64_t>(0));
        EXPECT_EQ(reader.packetCount(), 1);
        EXPECT(!reader.nextPacket(packet, timestamp));   // nothing left
    }

    // A file without an Opus track is reported, not crashed on.
    const auto other = std::filesystem::path(path).replace_filename("omnitune-not-opus.webm");
    {
        std::ofstream out(other, std::ios::binary | std::ios::trunc);
        out.write("not ebml at all", 15);
    }
    ot::audio::WebmOpusReader none;
    EXPECT(!none.open(other, &error));
    EXPECT(!error.empty());

    std::error_code ec;
    std::filesystem::remove(path, ec);
    std::filesystem::remove(other, ec);
}

void testWasapiMath() {
    // Cubic volume: endpoints exact, monotonic, and steep at the bottom.
    EXPECT(std::fabs(ot::audio::cubicVolume(0.0f)) < 1e-6f);
    EXPECT(std::fabs(ot::audio::cubicVolume(1.0f) - 1.0f) < 1e-6f);
    EXPECT(std::fabs(ot::audio::cubicVolume(0.5f) - 0.125f) < 1e-6f);
    float previous = -1.0f;
    for (int i = 0; i <= 20; ++i) {
        const float gain = ot::audio::cubicVolume(static_cast<float>(i) / 20.0f);
        EXPECT(gain >= previous);
        previous = gain;
    }

    // TPDF dither stays within +-1 LSB and is not constant.
    short state = 0x1234;
    const float lsb = 1.0f / 32768.0f;
    float minValue = 1.0f, maxValue = -1.0f;
    bool changed = false;
    float last = ot::audio::tpdfDither(state, lsb);
    for (int i = 0; i < 4096; ++i) {
        const float value = ot::audio::tpdfDither(state, lsb);
        minValue = std::min(minValue, value);
        maxValue = std::max(maxValue, value);
        if (value != last) changed = true;
        last = value;
    }
    EXPECT(minValue >= -lsb - 1e-9f);
    EXPECT(maxValue <= lsb + 1e-9f);
    EXPECT(changed);
    EXPECT(minValue < 0.0f && maxValue > 0.0f);

    // The de-click tail reaches exactly zero at the end and leaves earlier frames alone.
    std::vector<float> block(48000, 1.0f);
    const size_t tail = ot::audio::deClickTail(block.data(), block.size(), 1, 48000, 10.0);
    EXPECT_EQ(tail, static_cast<size_t>(480));
    EXPECT(std::fabs(block.front() - 1.0f) < 1e-6f);
    EXPECT(std::fabs(block.back()) < 1e-6f);
    EXPECT(!ot::audio::deClickTail(nullptr, 10, 1, 48000));

    // Volume slew never jumps: a 100 ms block moves a small fraction of the way at 6 dB/s.
    ot::audio::VolumeSlew slew;
    slew.configure(48000, 6.0);
    slew.reset(0.1f);
    const float afterBlock = slew.next(4800, 1.0f);
    EXPECT(afterBlock > 0.1f);
    EXPECT(afterBlock < 0.5f);
    // Given enough blocks it converges exactly.
    for (int i = 0; i < 400; ++i) slew.next(4800, 1.0f);
    EXPECT(std::fabs(slew.current() - 1.0f) < 1e-4f);
    // ... and it never goes negative.
    slew.reset(0.05f);
    for (int i = 0; i < 400; ++i) slew.next(4800, 0.0f);
    EXPECT(slew.current() >= 0.0f);

    // Failure classification, including the codes a busy device produces.
    EXPECT(ot::audio::classifyExclusiveFailure(S_OK) == ot::audio::ExclusiveFailure::None);
    EXPECT(ot::audio::classifyExclusiveFailure(AUDCLNT_E_DEVICE_IN_USE) ==
           ot::audio::ExclusiveFailure::DeviceInUse);
    EXPECT(ot::audio::classifyExclusiveFailure(AUDCLNT_E_UNSUPPORTED_FORMAT) ==
           ot::audio::ExclusiveFailure::UnsupportedFormat);
    EXPECT(ot::audio::classifyExclusiveFailure(AUDCLNT_E_DEVICE_INVALIDATED) ==
           ot::audio::ExclusiveFailure::DeviceInvalidated);
    EXPECT(ot::audio::classifyExclusiveFailure(E_ACCESSDENIED) == ot::audio::ExclusiveFailure::AccessDenied);
    EXPECT(ot::audio::classifyExclusiveFailure(0x80004005L) == ot::audio::ExclusiveFailure::Unknown);
    EXPECT(std::string(ot::audio::exclusiveFailureHint(ot::audio::ExclusiveFailure::DeviceInUse)).size() > 0);
}

} // namespace

int main() {
    testYouTubeVideoIdNormalization();
    testWebmDemux();
    testWasapiMath();
    return ottest::report("stream_test");
}
