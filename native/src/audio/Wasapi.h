// Direct WASAPI output: shared mode (auto-converted to the endpoint mix format) and exclusive mode (native rate,
// with an explicit conflict error when another app owns the device). Float32 interleaved frames in, like v0.2.1.
//
// The output stage applies the shared maths from WasapiMath: an optional cubic-volume slew, TPDF dither when the
// endpoint is integer PCM, and a 10 ms de-click tail on stop (the last block written is faded, not silence).
//
// A render thread can pull the engine's `read()` from the endpoint's event callback: `startRender(provider)` wakes on
// the device event, asks the provider for the frames the buffer has room for, and releases the whole buffer.
#pragma once

#include "audio/WasapiMath.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace ot::audio {

struct OutputDevice {
    std::wstring id;
    std::wstring name;
    bool isDefault = false;
};

struct WasapiFormat {
    int sampleRate = 0;
    int channels = 0;
    int bitsPerSample = 0;
};

// Requires a COM apartment on the calling thread (CoInitializeEx).
std::vector<OutputDevice> listOutputDevices();
std::optional<WasapiFormat> mixFormatFor(std::wstring_view deviceId);
bool canOpenExclusive(std::wstring_view deviceId, int sampleRate, int channels, int bitsPerSample);

// Per-track exclusive probing: the preferred rate when the endpoint accepts it, else the closest supported rate from
// 44.1 / 48 / 88.2 / 96 / 176.4 / 192 kHz. nullopt when nothing was accepted.
std::optional<WasapiFormat> probeExclusiveFormat(std::wstring_view deviceId, int preferredRate, int channels = 2);

class WasapiOutput {
public:
    // Fills `out` with up to `frames` stereo float frames; returns how many it wrote.
    using RenderProvider = std::function<std::size_t(float* out, std::size_t frames)>;

    WasapiOutput() = default;
    ~WasapiOutput();
    WasapiOutput(const WasapiOutput&) = delete;
    WasapiOutput& operator=(const WasapiOutput&) = delete;

    // Empty deviceId = default render endpoint.
    bool open(std::wstring_view deviceId, int sampleRate, int channels, bool exclusive);

    // Writes as many whole frames as the endpoint has room for; returns frames written (0 when full).
    std::size_t write(std::span<const float> interleavedStereo);

    // Enables the cubic-volume stage with its bounded slew (off by default: the engine already applies the slider).
    void setVolume(float slider01);
    void clearVolume();

    // Ramps the last block written to silence then stops (v0.2.1's de-click tail).
    void drainWithFade(int milliseconds = 10);
    void close();

    // Event-driven render thread: the provider is called from the audio thread. stopRender joins it.
    bool startRender(RenderProvider provider);
    void stopRender();
    bool rendering() const { return _rendering.load(); }

    bool isOpen() const { return _client != nullptr; }
    int sampleRate() const { return _sampleRate; }
    int channels() const { return _channels; }
    int endpointBits() const { return _formatBits; }
    bool endpointFloat() const { return _formatFloat; }
    bool exclusive() const { return _exclusive; }
    ExclusiveFailure failure() const { return _failure; }
    const char* failureHint() const { return exclusiveFailureHint(_failure); }
    const std::wstring& lastError() const { return _error; }
    int64_t framesWritten() const { return _framesWritten; }

private:
    void setError(const wchar_t* message, long hr = 0);
    std::size_t writeInternal(const float* interleavedStereo, std::size_t frames, bool nonBlocking = false);
    void renderLoop();
    void fillSilence(std::size_t frames);

    void* _client = nullptr;          // IAudioClient
    void* _render = nullptr;          // IAudioRenderClient
    void* _device = nullptr;          // IMMDevice
    void* _event = nullptr;           // HANDLE
    int _sampleRate = 0;
    int _channels = 2;
    int _formatChannels = 0;
    int _formatBits = 32;
    bool _formatFloat = true;
    bool _exclusive = false;
    ExclusiveFailure _failure = ExclusiveFailure::None;
    std::wstring _error;
    int64_t _framesWritten = 0;

    // Volume stage (optional).
    VolumeSlew _slew;
    std::atomic<bool> _volumeStage{false};
    std::atomic<float> _volumeTarget{1.0f};

    // Scratch / de-click.
    std::vector<float> _scratch;      // stereo staging for volume + conversion
    std::vector<float> _tail;         // last block written, for the de-click ramp
    short _ditherState = 0x2545;      // TPDF state for integer endpoints
    std::mutex _writeMutex;

    // Render thread.
    std::thread _renderThread;
    std::atomic<bool> _rendering{false};
    std::atomic<bool> _renderStop{false};
    RenderProvider _provider;
    std::vector<float> _renderScratch;
};

} // namespace ot::audio
