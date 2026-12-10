// Direct WASAPI output: shared mode (auto-converted to the endpoint mix format) and exclusive mode (native rate,
// with an explicit conflict error when another app owns the device). Float32 interleaved frames in, like v0.2.1.
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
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

class WasapiOutput {
public:
    WasapiOutput() = default;
    ~WasapiOutput();
    WasapiOutput(const WasapiOutput&) = delete;
    WasapiOutput& operator=(const WasapiOutput&) = delete;

    // Empty deviceId = default render endpoint.
    bool open(std::wstring_view deviceId, int sampleRate, int channels, bool exclusive);

    // Writes as many whole frames as the endpoint has room for; returns frames written (0 when full).
    std::size_t write(std::span<const float> interleavedStereo);

    // Ramps to silence then stops (v0.2.1's de-click tail).
    void drainWithFade(int milliseconds = 10);
    void close();

    bool isOpen() const { return _client != nullptr; }
    int sampleRate() const { return _sampleRate; }
    int channels() const { return _channels; }
    bool exclusive() const { return _exclusive; }
    const std::wstring& lastError() const { return _error; }
    int64_t framesWritten() const { return _framesWritten; }

private:
    void setError(const wchar_t* message, long hr = 0);

    void* _client = nullptr;          // IAudioClient
    void* _render = nullptr;          // IAudioRenderClient
    void* _device = nullptr;          // IMMDevice
    int _sampleRate = 0;
    int _channels = 2;
    int _formatTag = 0;               // endpoint format we must feed
    int _formatChannels = 0;
    bool _exclusive = false;
    std::wstring _error;
    int64_t _framesWritten = 0;
    std::vector<float> _scratch;
};

} // namespace ot::audio
