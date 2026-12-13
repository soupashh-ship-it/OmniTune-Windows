#include "video/FrameScheduler.h"
#include "video/OfficialVideo.h"
#include "video/VideoByteStream.h"
#include "video/VideoPlayer.h"
#include "video/VideoStreams.h"
#include "gfx/Window.h"
#include "TestHarness.h"

#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;

class TempDir {
public:
    explicit TempDir(const char* tag) {
        std::error_code ec;
        path_ = fs::temp_directory_path(ec) /
                (std::string("ot_") + tag + "_" + std::to_string(::GetCurrentProcessId()) + "_" +
                 std::to_string(::GetTickCount64()));
        fs::create_directories(path_, ec);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path_, ec);
    }
    const fs::path& path() const { return path_; }

private:
    fs::path path_;
};

// Synthesizes a valid local H.264/MP4 test clip (320x180, 30 fps, ~1 s) with Media Foundation SinkWriter.
bool writeSampleH264Mp4(const fs::path& file, int width, int height, int frameCount) {
    const HRESULT co = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const HRESULT mf = ::MFStartup(MF_VERSION, MFSTARTUP_LITE);
    bool ok = false;
    if (SUCCEEDED(mf)) {
        ComPtr<IMFSinkWriter> writer;
        DWORD streamIndex = 0;
        HRESULT hr = ::MFCreateSinkWriterFromURL(file.c_str(), nullptr, nullptr, &writer);
        if (SUCCEEDED(hr)) {
            ComPtr<IMFMediaType> outType;
            ::MFCreateMediaType(&outType);
            outType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            outType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
            outType->SetUINT32(MF_MT_AVG_BITRATE, 450'000);
            outType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
            ::MFSetAttributeSize(outType.Get(), MF_MT_FRAME_SIZE, static_cast<UINT32>(width),
                                 static_cast<UINT32>(height));
            ::MFSetAttributeRatio(outType.Get(), MF_MT_FRAME_RATE, 30, 1);
            ::MFSetAttributeRatio(outType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
            hr = writer->AddStream(outType.Get(), &streamIndex);
        }
        if (SUCCEEDED(hr)) {
            ComPtr<IMFMediaType> inType;
            ::MFCreateMediaType(&inType);
            inType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            inType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
            inType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
            ::MFSetAttributeSize(inType.Get(), MF_MT_FRAME_SIZE, static_cast<UINT32>(width),
                                 static_cast<UINT32>(height));
            ::MFSetAttributeRatio(inType.Get(), MF_MT_FRAME_RATE, 30, 1);
            ::MFSetAttributeRatio(inType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
            hr = writer->SetInputMediaType(streamIndex, inType.Get(), nullptr);
        }
        if (SUCCEEDED(hr)) hr = writer->BeginWriting();
        const LONGLONG frameDur = 10'000'000LL / 30;
        const std::size_t stride = static_cast<std::size_t>(width) * 4;
        std::vector<uint8_t> pixels(stride * static_cast<std::size_t>(height), 0);
        for (int f = 0; SUCCEEDED(hr) && f < frameCount; ++f) {
            for (int y = 0; y < height; ++y) {
                uint8_t* row = pixels.data() + stride * static_cast<std::size_t>(y);
                for (int x = 0; x < width; ++x) {
                    const uint8_t b = static_cast<uint8_t>((x * 2 + f * 7) & 0xFF);
                    const uint8_t g = static_cast<uint8_t>((y * 2 + f * 3) & 0xFF);
                    const uint8_t r = static_cast<uint8_t>(((x + y + f * 5) & 0xFF));
                    row[x * 4 + 0] = b;
                    row[x * 4 + 1] = g;
                    row[x * 4 + 2] = r;
                    row[x * 4 + 3] = 255;
                }
            }
            ComPtr<IMFMediaBuffer> buf;
            ComPtr<IMFSample> sample;
            if (SUCCEEDED(::MFCreateMemoryBuffer(static_cast<DWORD>(pixels.size()), &buf))) {
                BYTE* dst = nullptr;
                if (SUCCEEDED(buf->Lock(&dst, nullptr, nullptr))) {
                    std::memcpy(dst, pixels.data(), pixels.size());
                    buf->Unlock();
                    buf->SetCurrentLength(static_cast<DWORD>(pixels.size()));
                }
                if (SUCCEEDED(::MFCreateSample(&sample))) {
                    sample->AddBuffer(buf.Get());
                    sample->SetSampleTime(static_cast<LONGLONG>(f) * frameDur);
                    sample->SetSampleDuration(frameDur);
                    hr = writer->WriteSample(streamIndex, sample.Get());
                }
            }
        }
        if (SUCCEEDED(hr)) ok = SUCCEEDED(writer->Finalize());
        ::MFShutdown();
    }
    if (SUCCEEDED(co)) ::CoUninitialize();
    return ok && fs::exists(file) && fs::file_size(file) > 1024;
}

void testStreamSelectionAndStaticHeuristic() {
    using ot::video::VideoCandidate;
    using ot::video::VideoDecoders;

    EXPECT(ot::video::codecOf("avc1.4d401f") == ot::video::VideoCodec::H264);
    EXPECT(ot::video::codecOf("vp09.00.41.08") == ot::video::VideoCodec::Vp9);
    EXPECT(ot::video::codecOf("av01.0.05M.08") == ot::video::VideoCodec::Av1);

    std::vector<VideoCandidate> cands;
    // Upscaled 60fps 720p vs non-upscaled 30fps 720p H.264
    cands.push_back({398, "", "mp4", "avc1.4d4020", "video/mp4", 1280, 720, 60, 1'800'000, 18'000'000, false, true});
    cands.push_back({136, "", "mp4", "avc1.4d401f", "video/mp4", 1280, 720, 30, 1'400'000, 14'000'000, false, false});
    cands.push_back({248, "", "webm", "vp9", "video/webm", 1920, 1080, 30, 2'400'000, 24'000'000, false, false});
    // Still Art Track (30 kbps at 720p)
    cands.push_back({999, "", "mp4", "avc1.4d401f", "video/mp4", 1280, 720, 30, 150'000, 750'000, false, false});

    VideoDecoders hwDec{true, true, true};
    const auto p720 = ot::video::pickVideoStream(cands, 720, hwDec);
    EXPECT(p720.has_value());
    EXPECT_EQ(p720->itag, 136); // 30fps non-upscaled H.264 beats 60fps upscaled

    // When H.264 stops at 360p and VP9 reaches 1080p under a 1080p cap, VP9 wins if decoder is available.
    std::vector<VideoCandidate> lowH264;
    lowH264.push_back({134, "", "mp4", "avc1.4d401e", "video/mp4", 640, 360, 30, 500'000, 4'000'000, false, false});
    lowH264.push_back({248, "", "webm", "vp9", "video/webm", 1920, 1080, 30, 2'400'000, 24'000'000, false, false});
    const auto pVp9 = ot::video::pickVideoStream(lowH264, 1080, hwDec);
    EXPECT(pVp9.has_value());
    EXPECT_EQ(pVp9->itag, 248);

    const VideoCandidate static720{136, "", "mp4", "avc1.4d401f", "video/mp4", 1280, 720, 30, 100'000, 900'000, false,
                                   false};
    EXPECT(ot::video::looksStatic(static720, 240.0)); // 30 kbps over 240 s -> static picture
    const VideoCandidate motion720{136, "", "mp4", "avc1.4d401f", "video/mp4", 1280, 720, 30, 1'200'000, 24'000'000,
                                   false, false};
    EXPECT(!ot::video::looksStatic(motion720, 240.0)); // 800 kbps -> full motion
}

void testFrameSchedulerAndJumpResync() {
    ot::video::FrameScheduler sched;
    sched.restart(1'000'000);
    std::vector<ot::video::FrameTime> q{{500'000, 33'333}, {1'000'000, 33'333}, {1'033'333, 33'333}, {1'066'666, 33'333}};

    // Initial pick consumes pre-target frame and shows 1'033'333 which is due at clock=1'040'000.
    const auto p0 = sched.pick(q, 1'040'000, 1.0, 1000.0, false);
    EXPECT(!p0.resync);
    EXPECT_EQ(p0.show, 2);
    EXPECT_EQ(p0.consume, 3);
    EXPECT_EQ(sched.shownPts(), static_cast<int64_t>(1'033'333));

    // Clock jumps +1.5 s instantaneously -> triggers resync seek.
    const auto pJump = sched.pick({{1'066'666, 33'333}}, 2'540'000, 1.0, 1016.0, false);
    EXPECT(pJump.resync);
    EXPECT(pJump.resyncUs >= 2'540'000);
    EXPECT(sched.waitingForFirst());
    EXPECT(sched.stats().resyncs == 1);
}

void testVideoByteStreamAndViewRemap() {
    TempDir tmp("vbstream");
    const fs::path binPath = tmp.path() / "sample.bin";
    {
        std::ofstream out(binPath, std::ios::binary);
        for (int i = 0; i < 4096; ++i) out.put(static_cast<char>(i & 0xFF));
    }
    ot::video::VideoSource src;
    src.localPath = binPath.wstring();
    src.mimeType = "video/mp4";
    auto buf = std::make_shared<ot::video::VideoRangeBuffer>(src);
    buf->start();
    EXPECT_EQ(buf->waitForLength(), static_cast<int64_t>(4096));

    auto view = std::make_shared<ot::video::ByteStreamView>();
    view->head = {0xAA, 0xBB, 0xCC, 0xDD};
    view->bodyOffset = 100;

    ComPtr<IMFByteStream> bs;
    EXPECT(SUCCEEDED(ot::video::createVideoByteStream(buf, "video/mp4", &bs, view)));
    QWORD len = 0;
    EXPECT(SUCCEEDED(bs->GetLength(&len)));
    EXPECT_EQ(len, static_cast<QWORD>(4 + (4096 - 100)));

    std::array<BYTE, 8> readBuf{};
    ULONG got = 0;
    EXPECT(SUCCEEDED(bs->Read(readBuf.data(), static_cast<ULONG>(readBuf.size()), &got)));
    EXPECT_EQ(got, static_cast<ULONG>(8));
    EXPECT_EQ(readBuf[0], 0xAA);
    EXPECT_EQ(readBuf[3], 0xDD);
    EXPECT_EQ(readBuf[4], static_cast<BYTE>(100 & 0xFF));
    EXPECT_EQ(readBuf[7], static_cast<BYTE>(103 & 0xFF));
    bs->Close();
}

void testOfficialVideoCachePersistence() {
    TempDir tmp("ovcache");
    const fs::path cacheFile = tmp.path() / "official-video.json";
    {
        ot::video::OfficialVideoCache cache(cacheFile);
        ot::video::OfficialDecision d;
        d.audioVideoId = "abc12345678";
        d.videoId = "xyz98765432";
        d.title = "Official Music Video";
        d.offsetMs = 420;
        d.confidence = 0.87f;
        d.anchors = {{0, 420}, {100'000, 100'420}};
        d.verdict = "aligned";
        d.decidedAt = 1'700'000'000;
        cache.put("track-1", d);
        EXPECT(cache.flush());
    }
    {
        ot::video::OfficialVideoCache reloaded(cacheFile);
        const auto found = reloaded.find("track-1", "abc12345678", 1'700'001'000);
        EXPECT(found.has_value());
        EXPECT_EQ(found->videoId, std::string("xyz98765432"));
        EXPECT_EQ(found->timeMap().toTarget(50'000), static_cast<int64_t>(50'420));
        reloaded.rejectVideo("track-1", "abc12345678", "xyz98765432");
        EXPECT(reloaded.flush());
        const auto afterRej = reloaded.raw("track-1");
        EXPECT(afterRej != nullptr);
        EXPECT(afterRej->videoId.empty());
        EXPECT_EQ(afterRej->rejected.size(), static_cast<std::size_t>(1));
    }
}

void testHardwareOrSoftwareVideoPlayerDecode() {
    TempDir tmp("vdecode");
    const fs::path mp4File = tmp.path() / "clip.mp4";
    EXPECT(writeSampleH264Mp4(mp4File, 320, 180, 30));

    ot::gfx::Window host;
    ot::gfx::WindowOptions opts;
    opts.postQuitOnDestroy = false;
    opts.resizable = false;
    EXPECT(host.create(L"VideoDecodeTest", 360, 220, opts));

    ot::video::VideoSource src;
    src.localPath = mp4File.wstring();
    src.mimeType = "video/mp4";
    auto player = std::make_unique<ot::video::VideoPlayer>(src, host.renderer(), 0, false);

    ot::video::VideoPicture pic{};
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    double nowMs = 1000.0;
    while (std::chrono::steady_clock::now() < deadline) {
        if (host.renderer().beginFrame()) {
            pic = player->frame(host.renderer(), 100, 1.0, nowMs);
            if (player->lost()) {
                player = std::make_unique<ot::video::VideoPlayer>(src, host.renderer(), 0, true);
            }
            host.renderer().endFrame(false);
        }
        if (pic.bitmap != nullptr || player->state() == ot::video::DecoderState::Failed) break;
        nowMs += 16.0;
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    EXPECT(player->state() != ot::video::DecoderState::Failed);
    EXPECT(pic.bitmap != nullptr);
    EXPECT_EQ(player->width(), 320);
    EXPECT_EQ(player->height(), 180);
    EXPECT(pic.sourceRect.width() == 320.0f);
    EXPECT(pic.sourceRect.height() == 180.0f);
    if (player->hardware()) {
        EXPECT(player->gpuConverted());
    }
    std::printf("video_decode path: %s\n", player->hardware() ? "DXVA2+VideoProcessor (GPU zero-copy)" : "Software RGB32");
    player.reset();
    host.closeNow();
}

} // namespace

int main() {
    const HRESULT co = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    testStreamSelectionAndStaticHeuristic();
    testFrameSchedulerAndJumpResync();
    testVideoByteStreamAndViewRemap();
    testOfficialVideoCachePersistence();
    testHardwareOrSoftwareVideoPlayerDecode();
    if (SUCCEEDED(co)) ::CoUninitialize();
    return ottest::report("video_decode_test");
}
