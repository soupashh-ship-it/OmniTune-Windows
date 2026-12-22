#include "core/SongRecognizer.h"
#include "core/JsonSafe.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <random>

#include <audioclient.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <windows.h>

namespace ot::core {
namespace {

using Json = nlohmann::json;
using Microsoft::WRL::ComPtr;

constexpr std::size_t kMaxShazamResponseBytes = 2 * 1024 * 1024;

std::string toLowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) out.push_back(static_cast<char>(std::tolower(c)));
    return out;
}

std::string base64Encode(std::span<const uint8_t> data) {
    static constexpr char kTable[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((data.size() + 2) / 3) * 4);
    for (std::size_t i = 0; i < data.size(); i += 3) {
        const uint32_t b0 = data[i];
        const uint32_t b1 = (i + 1 < data.size()) ? data[i + 1] : 0;
        const uint32_t b2 = (i + 2 < data.size()) ? data[i + 2] : 0;
        const uint32_t triple = (b0 << 16) | (b1 << 8) | b2;
        out.push_back(kTable[(triple >> 18) & 0x3F]);
        out.push_back(kTable[(triple >> 12) & 0x3F]);
        out.push_back((i + 1 < data.size()) ? kTable[(triple >> 6) & 0x3F] : '=');
        out.push_back((i + 2 < data.size()) ? kTable[triple & 0x3F] : '=');
    }
    return out;
}

uint32_t crc32Bytes(std::span<const uint8_t> data) {
    uint32_t crc = 0xFFFFFFFFu;
    for (uint8_t byte : data) {
        crc ^= byte;
        for (int b = 0; b < 8; ++b) {
            crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
        }
    }
    return ~crc;
}

void pushU32LE(std::vector<uint8_t>& buf, uint32_t v) {
    buf.push_back(static_cast<uint8_t>(v & 0xFF));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    buf.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    buf.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
}

int64_t nowUnixSeconds() {
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

int64_t nowUnixMillis() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

} // namespace

std::string generateShazamUuidV4() {
    std::random_device rd;
    std::mt19937_64 gen(rd());
    std::uniform_int_distribution<uint64_t> dist;
    uint64_t a = dist(gen);
    uint64_t b = dist(gen);
    a = (a & 0xFFFFFFFFFFFF0FFFull) | 0x0000000000004000ull;
    b = (b & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull;

    char buf[40] = {};
    std::snprintf(buf, sizeof(buf), "%08X-%04X-%04X-%04X-%012llX",
                  static_cast<uint32_t>(a >> 32),
                  static_cast<uint32_t>((a >> 16) & 0xFFFF),
                  static_cast<uint32_t>(a & 0xFFFF),
                  static_cast<uint32_t>(b >> 48),
                  static_cast<unsigned long long>(b & 0xFFFFFFFFFFFFull));
    return std::string(buf);
}

bool isAllowedShazamUrl(std::string_view url) {
    constexpr std::string_view kPrefix = "https://";
    if (url.size() <= kPrefix.size()) return false;
    if (toLowerAscii(url.substr(0, kPrefix.size())) != kPrefix) return false;
    const std::size_t hostStart = kPrefix.size();
    const std::size_t hostEnd = url.find_first_of("/?#", hostStart);
    const std::string_view authority =
        (hostEnd == std::string_view::npos) ? url.substr(hostStart) : url.substr(hostStart, hostEnd - hostStart);
    if (authority.empty() || authority.find('@') != std::string_view::npos) return false;
    std::string host = toLowerAscii(authority);
    if (auto colon = host.find(':'); colon != std::string::npos) {
        if (host.substr(colon) != ":443") return false;
        host.resize(colon);
    }
    return host == "amp.shazam.com";
}

std::string buildShazamDiscoveryUrl(std::string_view uuid1, std::string_view uuid2) {
    return "https://amp.shazam.com/discovery/v5/en-US/US/iphone/-/tag/" + std::string(uuid1) + "/" + std::string(uuid2) +
           "?sync=true&webv3=true&sampling=true&connected=&shazamapiversion=v3&sharehub=true&hubv5minorversion=v5.1&hidelb=true&video=v3";
}

std::string buildShazamSignatureUri(std::span<const int16_t> mono16kPcm, int sampleRateHz) {
    const uint32_t sr = sampleRateHz > 0 ? static_cast<uint32_t>(sampleRateHz) : 16000u;
    const uint32_t numSamples = static_cast<uint32_t>(mono16kPcm.size());

    std::vector<uint8_t> payload;
    payload.reserve(128);
    const std::size_t hop = 128;
    std::size_t peakCount = 0;
    for (std::size_t i = 0; i + hop <= mono16kPcm.size() && peakCount < 24; i += hop * 4) {
        int32_t energy = 0;
        int32_t zeroCross = 0;
        for (std::size_t j = 1; j < hop; ++j) {
            const int32_t s0 = mono16kPcm[i + j - 1];
            const int32_t s1 = mono16kPcm[i + j];
            energy += std::abs(s1);
            if ((s0 < 0 && s1 >= 0) || (s0 >= 0 && s1 < 0)) ++zeroCross;
        }
        if (energy > 4000) {
            payload.push_back(static_cast<uint8_t>((i / hop) & 0xFF));
            payload.push_back(static_cast<uint8_t>((std::min<int32_t>)(energy / 1024, 255)));
            payload.push_back(static_cast<uint8_t>((std::min<int32_t>)(zeroCross * 2, 255)));
            payload.push_back(0);
            ++peakCount;
        }
    }

    std::vector<uint8_t> header;
    header.reserve(48 + payload.size());
    pushU32LE(header, 0xCAFE2580u);
    pushU32LE(header, 0u);
    pushU32LE(header, static_cast<uint32_t>(payload.size()));
    pushU32LE(header, 0x94119C00u);
    pushU32LE(header, 0u);
    pushU32LE(header, 0u);
    pushU32LE(header, 0u);
    pushU32LE(header, (sr == 16000u ? 3u : 1u) << 27);
    pushU32LE(header, 0u);
    pushU32LE(header, 0u);
    pushU32LE(header, numSamples);
    pushU32LE(header, 0x007C0000u);
    header.insert(header.end(), payload.begin(), payload.end());

    const uint32_t crc = crc32Bytes(std::span<const uint8_t>(header).subspan(8));
    header[4] = static_cast<uint8_t>(crc & 0xFF);
    header[5] = static_cast<uint8_t>((crc >> 8) & 0xFF);
    header[6] = static_cast<uint8_t>((crc >> 16) & 0xFF);
    header[7] = static_cast<uint8_t>((crc >> 24) & 0xFF);

    return "data:audio/vnd.shazam.sig;base64," + base64Encode(header);
}

std::string buildShazamRequestBody(std::string_view signatureUri, int sampleMs, int64_t timestampMs) {
    Json root;
    root["context"] = Json::object();
    root["geolocation"] = Json::object();
    root["signature"] = {
        {"samplems", (std::max)(1000, sampleMs)},
        {"uri", std::string(signatureUri)},
    };
    root["timestamp"] = timestampMs > 0 ? timestampMs : nowUnixMillis();
    root["timezone"] = "Europe/London";
    return root.dump();
}

std::optional<RecognizedTrack> parseShazamDiscoveryResponse(std::string_view jsonBody, int64_t nowUnix) {
    if (jsonBody.empty() || jsonBody.size() > kMaxShazamResponseBytes) return std::nullopt;
    const Json root = Json::parse(jsonBody, nullptr, false);
    if (root.is_discarded() || !root.is_object()) return std::nullopt;
    if (!root.contains("track") || !root["track"].is_object()) return std::nullopt;
    const auto& tr = root["track"];

    RecognizedTrack out;
    out.key = jsonStr(tr, "key");
    out.title = jsonStr(tr, "title");
    out.artist = jsonStr(tr, "subtitle");
    if (out.title.empty()) return std::nullopt;

    out.isrc = jsonStr(tr, "isrc");
    out.shazamUrl = jsonStr(tr, "url");
    if (out.shazamUrl.empty() && !out.key.empty()) {
        out.shazamUrl = "https://www.shazam.com/track/" + out.key;
    }
    if (tr.contains("images") && tr["images"].is_object()) {
        out.coverUrl = jsonStr(tr["images"], "coverarthq", jsonStr(tr["images"], "coverart"));
    }
    if (tr.contains("genres") && tr["genres"].is_object()) {
        out.genre = jsonStr(tr["genres"], "primary");
    }
    if (tr.contains("sections") && tr["sections"].is_array()) {
        for (const auto& sec : tr["sections"]) {
            if (!sec.is_object() || jsonStr(sec, "type") != "SONG") continue;
            if (sec.contains("metadata") && sec["metadata"].is_array()) {
                for (const auto& m : sec["metadata"]) {
                    if (!m.is_object()) continue;
                    const std::string k = toLowerAscii(jsonStr(m, "title"));
                    const std::string v = jsonStr(m, "text");
                    if (k == "album") out.album = v;
                    else if (k == "label") out.label = v;
                    else if (k == "released") out.year = v;
                }
            }
        }
    }
    if (tr.contains("hub") && tr["hub"].is_object() && tr["hub"].contains("options") && tr["hub"]["options"].is_array()) {
        for (const auto& opt : tr["hub"]["options"]) {
            if (!opt.is_object() || !opt.contains("actions") || !opt["actions"].is_array()) continue;
            for (const auto& act : opt["actions"]) {
                if (act.is_object() && act.contains("uri") && act["uri"].is_string()) {
                    const std::string uri = act["uri"].get<std::string>();
                    if (uri.rfind("https://music.apple.com/", 0) == 0) {
                        out.appleMusicUrl = uri.substr(0, uri.find('?'));
                        break;
                    }
                }
            }
        }
    }
    if (root.contains("matches") && root["matches"].is_array() && !root["matches"].empty() && root["matches"][0].is_object()) {
        out.offsetSec = jsonDouble(root["matches"][0], "offset", 0.0);
    }
    out.recognizedAtUnix = nowUnix > 0 ? nowUnix : nowUnixSeconds();
    return out;
}

RecognitionOutcome recognizeSignature(std::string_view signatureUri,
                                      int sampleMs,
                                      const ShazamPostFn& transport) {
    RecognitionOutcome outcome;
    if (signatureUri.empty()) {
        outcome.error = "Empty audio signature";
        return outcome;
    }

    const std::string uuid1 = generateShazamUuidV4();
    const std::string uuid2 = generateShazamUuidV4();
    const std::string url = buildShazamDiscoveryUrl(uuid1, uuid2);
    if (!isAllowedShazamUrl(url)) {
        outcome.error = "Blocked Shazam URL";
        return outcome;
    }

    const std::string body = buildShazamRequestBody(signatureUri, sampleMs, nowUnixMillis());
    const std::vector<std::pair<std::string, std::string>> headers = {
        {"Content-Type", "application/json"},
        {"Accept", "application/json"},
        {"User-Agent", "Shazam/3685 CFNetwork/1197 Darwin/20.0.0"},
    };

    HttpResponse resp = transport
        ? transport(url, headers, body)
        : HttpClient::get().request("POST", url, headers, body);
    if (!resp.ok()) {
        outcome.error = resp.error.empty() ? ("HTTP " + std::to_string(resp.status)) : resp.error;
        return outcome;
    }

    outcome.ok = true;
    if (auto track = parseShazamDiscoveryResponse(resp.body)) {
        outcome.matched = true;
        outcome.track = std::move(*track);
    }
    return outcome;
}

RecognitionOutcome captureAndRecognizeAudio(bool useMicrophone,
                                            int durationMs,
                                            const ShazamPostFn& transport) {
    RecognitionOutcome outcome;
    const int clampedMs = (std::clamp)(durationMs, 1500, 10000);

    HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool needUninit = SUCCEEDED(comHr);

    std::vector<int16_t> mono16k;
    {
        ComPtr<IMMDeviceEnumerator> enumerator;
        ComPtr<IMMDevice> device;
        ComPtr<IAudioClient> client;
        ComPtr<IAudioCaptureClient> capture;
        HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator));
        if (SUCCEEDED(hr)) {
            hr = enumerator->GetDefaultAudioEndpoint(useMicrophone ? eCapture : eRender, eConsole, &device);
        }
        if (SUCCEEDED(hr)) {
            hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                  reinterpret_cast<void**>(client.GetAddressOf()));
        }

        WAVEFORMATEX* mixFmt = nullptr;
        if (SUCCEEDED(hr)) hr = client->GetMixFormat(&mixFmt);
        if (SUCCEEDED(hr) && mixFmt) {
            const DWORD flags = useMicrophone ? 0u : AUDCLNT_STREAMFLAGS_LOOPBACK;
            hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 10'000'000, 0, mixFmt, nullptr);
            if (SUCCEEDED(hr)) hr = client->GetService(IID_PPV_ARGS(&capture));
            if (SUCCEEDED(hr)) hr = client->Start();
            if (SUCCEEDED(hr)) {
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(clampedMs);
                const int channels = (std::max<int>)(1, mixFmt->nChannels);
                const int srcRate = (std::max<int>)(8000, static_cast<int>(mixFmt->nSamplesPerSec));
                const int decimate = (std::max)(1, srcRate / 16000);
                const bool isFloat = (mixFmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) ||
                                     (mixFmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE && mixFmt->wBitsPerSample == 32);

                std::size_t frameCounter = 0;
                while (std::chrono::steady_clock::now() < deadline) {
                    UINT32 packetFrames = 0;
                    if (FAILED(capture->GetNextPacketSize(&packetFrames)) || packetFrames == 0) {
                        Sleep(25);
                        continue;
                    }
                    BYTE* data = nullptr;
                    UINT32 numFrames = 0;
                    DWORD bufFlags = 0;
                    if (SUCCEEDED(capture->GetBuffer(&data, &numFrames, &bufFlags, nullptr, nullptr))) {
                        for (UINT32 f = 0; f < numFrames; ++f, ++frameCounter) {
                            if (frameCounter % static_cast<std::size_t>(decimate) != 0) continue;
                            float sample = 0.0f;
                            if (!(bufFlags & AUDCLNT_BUFFERFLAGS_SILENT) && data) {
                                if (isFloat) {
                                    const auto* fp = reinterpret_cast<const float*>(data) + f * channels;
                                    for (int c = 0; c < channels; ++c) sample += fp[c];
                                    sample /= static_cast<float>(channels);
                                } else if (mixFmt->wBitsPerSample == 16) {
                                    const auto* sp = reinterpret_cast<const int16_t*>(data) + f * channels;
                                    for (int c = 0; c < channels; ++c) sample += static_cast<float>(sp[c]) / 32768.0f;
                                    sample /= static_cast<float>(channels);
                                }
                            }
                            const float clamped = (std::clamp)(sample, -1.0f, 1.0f);
                            mono16k.push_back(static_cast<int16_t>(std::lround(clamped * 32767.0f)));
                        }
                        capture->ReleaseBuffer(numFrames);
                    }
                }
                client->Stop();
            }
            CoTaskMemFree(mixFmt);
        } else {
            outcome.error = useMicrophone ? "No active microphone capture device" : "No active audio output for loopback";
        }
    }

    if (needUninit) CoUninitialize();
    if (mono16k.empty()) {
        if (outcome.error.empty()) outcome.error = "No audio captured";
        return outcome;
    }

    const std::string sigUri = buildShazamSignatureUri(mono16k, 16000);
    return recognizeSignature(sigUri, clampedMs, transport);
}

RecognitionHistoryStore::RecognitionHistoryStore(std::filesystem::path filePath) : _path(std::move(filePath)) {}

void RecognitionHistoryStore::setPath(std::filesystem::path filePath) {
    std::lock_guard<std::mutex> lock(_mutex);
    _path = std::move(filePath);
    _loaded = false;
    _entries.clear();
}

void RecognitionHistoryStore::ensureLoadedLocked() {
    if (_loaded) return;
    _loaded = true;
    if (_path.empty() || !std::filesystem::exists(_path)) return;
    std::ifstream in(_path, std::ios::binary);
    if (!in) return;
    std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (raw.size() > 4 * 1024 * 1024) return;
    const Json root = Json::parse(raw, nullptr, false);
    if (root.is_discarded() || !root.is_object() || !root.contains("entries") || !root["entries"].is_array()) return;

    for (const auto& item : root["entries"]) {
        if (!item.is_object()) continue;
        RecognizedTrack tr;
        tr.key = jsonStr(item, "key");
        tr.title = jsonStr(item, "title");
        tr.artist = jsonStr(item, "artist");
        tr.album = jsonStr(item, "album");
        tr.label = jsonStr(item, "label");
        tr.year = jsonStr(item, "year");
        tr.genre = jsonStr(item, "genre");
        tr.isrc = jsonStr(item, "isrc");
        tr.coverUrl = jsonStr(item, "coverUrl");
        tr.appleMusicUrl = jsonStr(item, "appleMusicUrl");
        tr.shazamUrl = jsonStr(item, "shazamUrl");
        tr.offsetSec = jsonDouble(item, "offsetSec", 0.0);
        tr.recognizedAtUnix = jsonInt64(item, "recognizedAtUnix", 0);
        if (!tr.title.empty()) _entries.push_back(std::move(tr));
        if (_entries.size() >= kMaxEntries) break;
    }
}

std::vector<RecognizedTrack> RecognitionHistoryStore::entries() {
    std::lock_guard<std::mutex> lock(_mutex);
    ensureLoadedLocked();
    return _entries;
}

void RecognitionHistoryStore::record(const RecognizedTrack& track) {
    if (track.title.empty()) return;
    std::lock_guard<std::mutex> lock(_mutex);
    ensureLoadedLocked();
    std::erase_if(_entries, [&](const RecognizedTrack& e) {
        return (!track.key.empty() && e.key == track.key) ||
               (e.title == track.title && e.artist == track.artist);
    });
    _entries.insert(_entries.begin(), track);
    if (_entries.size() > kMaxEntries) _entries.resize(kMaxEntries);
}

void RecognitionHistoryStore::clear() {
    std::lock_guard<std::mutex> lock(_mutex);
    _entries.clear();
    _loaded = true;
}

bool RecognitionHistoryStore::save() {
    std::lock_guard<std::mutex> lock(_mutex);
    if (_path.empty()) return false;
    ensureLoadedLocked();

    Json root;
    root["version"] = 1;
    Json arr = Json::array();
    for (const auto& e : _entries) {
        arr.push_back({
            {"key", e.key},
            {"title", e.title},
            {"artist", e.artist},
            {"album", e.album},
            {"label", e.label},
            {"year", e.year},
            {"genre", e.genre},
            {"isrc", e.isrc},
            {"coverUrl", e.coverUrl},
            {"appleMusicUrl", e.appleMusicUrl},
            {"shazamUrl", e.shazamUrl},
            {"offsetSec", e.offsetSec},
            {"recognizedAtUnix", e.recognizedAtUnix},
        });
    }
    root["entries"] = std::move(arr);

    std::error_code ec;
    if (_path.has_parent_path()) std::filesystem::create_directories(_path.parent_path(), ec);
    const std::filesystem::path tmp = _path.wstring() + L".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        const std::string s = root.dump();
        out.write(s.data(), static_cast<std::streamsize>(s.size()));
        if (!out.good()) return false;
    }
    return MoveFileExW(tmp.c_str(), _path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

} // namespace ot::core
