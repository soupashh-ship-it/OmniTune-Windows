#include "social/BlendService.h"

#include "core/Http.h"
#include "core/Log.h"
#include "core/Secret.h"
#include "core/Util.h"
#include "social/EnvelopeCrypto.h"
#include "social/ListenTogether.h"
#include "social/MqttLite.h"

#include <nlohmann/json.hpp>

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

namespace ot::social {

using nlohmann::json;

namespace {

constexpr const char* kTag = "Blend";

std::string trimLower(std::string_view text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.remove_prefix(1);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.remove_suffix(1);
    std::string out;
    out.reserve(text.size());
    for (unsigned char c : text) {
        out.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : static_cast<char>(c));
    }
    return out;
}

std::string firstCsvArtist(std::string_view artists) {
    const std::size_t comma = artists.find(',');
    std::string_view part = comma == std::string_view::npos ? artists : artists.substr(0, comma);
    while (!part.empty() && std::isspace(static_cast<unsigned char>(part.front()))) part.remove_prefix(1);
    while (!part.empty() && std::isspace(static_cast<unsigned char>(part.back()))) part.remove_suffix(1);
    return std::string(part);
}

json profileToJson(const BlendProfile& p) {
    json tracks = json::array();
    for (const auto& t : p.tracks) {
        json arts = json::array();
        for (const auto& a : t.artists) arts.push_back({{"id", a.id}, {"name", a.name}});
        tracks.push_back({
            {"key", t.key}, {"id", t.id}, {"title", t.title}, {"artists", std::move(arts)},
            {"album", t.album}, {"albumId", t.albumId}, {"cover", t.cover},
            {"durationMs", t.durationMs}, {"weight", t.weight},
        });
    }
    json artists = json::array();
    for (const auto& a : p.artists) {
        artists.push_back({{"key", a.key}, {"id", a.id}, {"name", a.name}, {"weight", a.weight}});
    }
    return {
        {"version", p.version}, {"memberId", p.memberId}, {"name", p.name},
        {"atUnix", p.atUnix}, {"windowDays", p.windowDays},
        {"tracks", std::move(tracks)}, {"artists", std::move(artists)},
    };
}

BlendProfile profileFromJson(const json& j) {
    BlendProfile p;
    if (!j.is_object()) return p;
    p.version = j.value("version", 1);
    p.memberId = j.value("memberId", std::string{});
    p.name = j.value("name", std::string{});
    p.atUnix = j.value("atUnix", int64_t{0});
    p.windowDays = j.value("windowDays", 180);
    if (const auto ts = j.find("tracks"); ts != j.end() && ts->is_array()) {
        for (const auto& t : *ts) {
            if (!t.is_object()) continue;
            BlendTasteTrack bt;
            bt.key = t.value("key", std::string{});
            bt.id = t.value("id", std::string{});
            bt.title = t.value("title", std::string{});
            bt.album = t.value("album", std::string{});
            bt.albumId = t.value("albumId", std::string{});
            bt.cover = t.value("cover", std::string{});
            bt.durationMs = t.value("durationMs", 0);
            bt.weight = t.value("weight", 1);
            if (const auto as = t.find("artists"); as != t.end() && as->is_array()) {
                for (const auto& a : *as) {
                    if (a.is_object()) bt.artists.push_back({a.value("id", std::string{}), a.value("name", std::string{})});
                }
            }
            p.tracks.push_back(std::move(bt));
        }
    }
    if (const auto as = j.find("artists"); as != j.end() && as->is_array()) {
        for (const auto& a : *as) {
            if (!a.is_object()) continue;
            p.artists.push_back({a.value("key", std::string{}), a.value("id", std::string{}),
                                a.value("name", std::string{}), a.value("weight", 1)});
        }
    }
    return p;
}

json recordToJson(const BlendRecord& r) {
    json others = json::array();
    for (const auto& o : r.others) others.push_back(profileToJson(o));
    return {
        {"id", r.id}, {"link", r.link}, {"myMemberId", r.myMemberId},
        {"mine", r.mine ? profileToJson(*r.mine) : json(nullptr)},
        {"others", std::move(others)}, {"leftMembers", r.leftMembers},
        {"creator", r.creator}, {"createdAt", r.createdAt}, {"syncedAt", r.syncedAt},
    };
}

BlendRecord recordFromJson(const json& j) {
    BlendRecord r;
    if (!j.is_object()) return r;
    r.id = j.value("id", std::string{});
    r.link = j.value("link", std::string{});
    r.myMemberId = j.value("myMemberId", std::string{});
    if (j.contains("mine") && j["mine"].is_object()) r.mine = profileFromJson(j["mine"]);
    if (const auto os = j.find("others"); os != j.end() && os->is_array()) {
        for (const auto& o : *os) {
            if (o.is_object()) r.others.push_back(profileFromJson(o));
        }
    }
    if (const auto lm = j.find("leftMembers"); lm != j.end() && lm->is_array()) {
        for (const auto& id : *lm) {
            if (id.is_string()) r.leftMembers.push_back(id.get<std::string>());
        }
    }
    r.creator = j.value("creator", false);
    r.createdAt = j.value("createdAt", int64_t{0});
    r.syncedAt = j.value("syncedAt", int64_t{0});
    return r;
}

double weightedOverlap(const std::unordered_map<std::string, double>& a,
                       const std::unordered_map<std::string, double>& b) {
    if (a.empty() || b.empty()) return 0.0;
    double minSum = 0.0;
    double maxSum = 0.0;
    std::unordered_set<std::string> keys;
    keys.reserve(a.size() + b.size());
    for (const auto& [k, _] : a) keys.insert(k);
    for (const auto& [k, _] : b) keys.insert(k);
    for (const auto& k : keys) {
        const auto ita = a.find(k);
        const auto itb = b.find(k);
        const double va = ita != a.end() ? ita->second : 0.0;
        const double vb = itb != b.end() ? itb->second : 0.0;
        minSum += (std::min)(va, vb);
        maxSum += (std::max)(va, vb);
    }
    return maxSum <= 0.0 ? 0.0 : (minSum / maxSum);
}

ot::catalog::Track toCatalogTrack(const BlendTasteTrack& t) {
    ot::catalog::Track out;
    out.id = t.id.empty() ? ("blend:" + t.key) : t.id;
    out.name = t.title;
    out.artists = t.artists.empty() ? std::vector<ot::catalog::ArtistRef>{{"", "Unknown"}} : t.artists;
    out.album.id = t.albumId;
    out.album.name = t.album;
    if (!t.cover.empty()) out.album.images.push_back({t.cover, 300, 300});
    out.durationMs = t.durationMs;
    out.playable = true;
    return out;
}

bool isPrivateOrReservedV6(const IN6_ADDR& address) {
    if (IN6_IS_ADDR_V4MAPPED(&address)) {
        uint32_t mapped = 0;
        std::memcpy(&mapped, &address.u.Byte[12], sizeof(mapped));
        return ot::core::PublicHostGuard::isPrivateOrReservedIp(ntohl(mapped));
    }
    if (IN6_IS_ADDR_UNSPECIFIED(&address) || IN6_IS_ADDR_LOOPBACK(&address) ||
        IN6_IS_ADDR_LINKLOCAL(&address) || IN6_IS_ADDR_SITELOCAL(&address) || IN6_IS_ADDR_MULTICAST(&address) ||
        (address.u.Byte[0] & 0xFE) == 0xFC)
        return true;
    return address.u.Byte[0] == 0x20 && address.u.Byte[1] == 0x01 &&
           address.u.Byte[2] == 0x0D && address.u.Byte[3] == 0xB8;
}

std::string resolvePinnedPublicBroker(std::string_view broker, std::string& originalHostOut, bool& useTlsOut) {
    originalHostOut.clear();
    useTlsOut = true;
    const auto spec = MqttClient::parseBrokerSpec(broker);
    if (spec.rejected || spec.host.empty()) return {};
    int port = 8883;
    const auto [end, ec] = std::from_chars(spec.port.data(), spec.port.data() + spec.port.size(), port);
    if (ec != std::errc{} || end != spec.port.data() + spec.port.size() || port <= 0 || port > 65535) return {};
    const std::string& host = spec.host;
    originalHostOut = host;
    useTlsOut = spec.tls;
    const std::string authority = (host.find(':') != std::string::npos ? ("[" + host + "]") : host) + ":" +
                                  std::to_string(port);
    if (!ot::core::PublicHostGuard::validateUrl("http://" + authority + "/").allowed) return {};

    WSADATA wsa{};
    const bool wsaOk = ::WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
    if (!wsaOk) return {};
    ADDRINFOW hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    ADDRINFOW* result = nullptr;
    const std::wstring wHost = ot::core::toWide(host);
    const std::wstring wPort = std::to_wstring(port);
    if (::GetAddrInfoW(wHost.c_str(), wPort.c_str(), &hints, &result) != 0 || !result) {
        ::WSACleanup();
        return {};
    }
    std::string pinnedIp;
    bool safe = true;
    for (auto* entry = result; entry; entry = entry->ai_next) {
        char buf[INET6_ADDRSTRLEN]{};
        if (entry->ai_family == AF_INET && entry->ai_addrlen >= sizeof(sockaddr_in)) {
            const auto* sa = reinterpret_cast<const sockaddr_in*>(entry->ai_addr);
            if (ot::core::PublicHostGuard::isPrivateOrReservedIp(ntohl(sa->sin_addr.S_un.S_addr))) {
                safe = false;
                break;
            }
            if (pinnedIp.empty() && ::InetNtopA(AF_INET, const_cast<IN_ADDR*>(&sa->sin_addr), buf, sizeof(buf))) {
                pinnedIp = buf;
            }
        } else if (entry->ai_family == AF_INET6 && entry->ai_addrlen >= sizeof(sockaddr_in6)) {
            const auto* sa = reinterpret_cast<const sockaddr_in6*>(entry->ai_addr);
            if (isPrivateOrReservedV6(sa->sin6_addr)) {
                safe = false;
                break;
            }
            if (pinnedIp.empty() && ::InetNtopA(AF_INET6, const_cast<IN6_ADDR*>(&sa->sin6_addr), buf, sizeof(buf))) {
                pinnedIp = std::string("[") + buf + "]";
            }
        } else {
            safe = false;
            break;
        }
    }
    ::FreeAddrInfoW(result);
    ::WSACleanup();
    if (!safe || pinnedIp.empty()) return {};
    return pinnedIp + ":" + std::to_string(port);
}

std::string sanitizeBrokerForLog(std::string_view broker) {
    if (const std::size_t at = broker.rfind('@'); at != std::string_view::npos) {
        broker.remove_prefix(at + 1);
    }
    std::string out;
    out.reserve((std::min<std::size_t>)(broker.size(), 128));
    for (unsigned char c : broker) {
        if (out.size() >= 128) break;
        out.push_back((c >= 0x20u && c != 0x7Fu) ? static_cast<char>(c) : '?');
    }
    return out;
}

std::string replaceFirst(std::string s, std::string_view from, std::string_view to) {
    if (const std::size_t pos = s.find(from); pos != std::string::npos) {
        s.replace(pos, from.size(), to);
    }
    return s;
}

} // namespace

std::vector<BlendProfile> BlendRecord::activeProfiles() const {
    std::vector<BlendProfile> out;
    auto isLeft = [&](const std::string& m) {
        return std::find(leftMembers.begin(), leftMembers.end(), m) != leftMembers.end();
    };
    if (mine && !isLeft(mine->memberId)) out.push_back(*mine);
    for (const auto& o : others) {
        if (!isLeft(o.memberId)) out.push_back(o);
    }
    return out;
}

struct BlendService::Impl {
    std::filesystem::path blendsPath;
    mutable std::mutex mu;
    std::vector<BlendRecord> blends;
    std::string defaultBroker = "broker.emqx.io";
    BlendService* owner = nullptr;

    explicit Impl(BlendService* o, std::filesystem::path p) : blendsPath(std::move(p)), owner(o) {}

    void saveLocked() const {
        if (blendsPath.empty()) return;
        json arr = json::array();
        for (const auto& b : blends) arr.push_back(recordToJson(b));
        (void)ot::core::Secret::write(blendsPath, arr.dump(-1, ' ', false, json::error_handler_t::replace));
    }

    void syncWithBroker(BlendRecord& recCopy, const std::vector<uint8_t>& blendKey, const std::string& broker,
                        int syncWaitMs, bool enforcePublicHost) {
        if (blendKey.size() != 32) return;
        const std::string baseTopic = "omnitune/blend/v1/" + recCopy.id;
        MqttClient client;
        std::mutex rxMu;
        std::vector<BlendProfile> received;

        client.setOnMessage([&](std::string_view topic, const uint8_t* wire, std::size_t size) {
            const auto plain = openBlendPayload(blendKey.data(), topic, wire, size);
            if (!plain) return;
            const json pj = json::parse(*plain, nullptr, false);
            if (!pj.is_object()) return;
            BlendProfile prof = profileFromJson(pj);
            if (!prof.memberId.empty() && prof.memberId != recCopy.myMemberId && prof.usable()) {
                std::scoped_lock lk(rxMu);
                if (received.size() < 64) received.push_back(std::move(prof));
            }
        });

        std::string connectTarget = broker;
        std::string tlsServerName;
        std::optional<bool> useTls;
        if (enforcePublicHost) {
            bool pinnedTls = true;
            connectTarget = resolvePinnedPublicBroker(broker, tlsServerName, pinnedTls);
            if (connectTarget.empty()) {
                ot::core::Log::warn(kTag, "Blend broker rejected by PublicHostGuard (" + sanitizeBrokerForLog(broker) + ")");
                return;
            }
            useTls = pinnedTls;
        }
        MqttClient::ConnectOptions opt;
        opt.broker = connectTarget;
        opt.tlsServerName = std::move(tlsServerName);
        opt.useTls = useTls;
        opt.clientId =
            "ot_bl_" + recCopy.myMemberId.substr(0, (std::min<std::size_t>)(8, recCopy.myMemberId.size()));
        opt.timeoutMs = 4000;
        std::string err;
        if (!client.connect(opt, &err)) {
            ot::core::Log::warn(kTag, "Blend broker connect failed (" + sanitizeBrokerForLog(broker) + "): " + err);
            return;
        }
        (void)client.subscribe(baseTopic + "/p/+");
        if (recCopy.mine) {
            const std::string pTopic = baseTopic + "/p/" + recCopy.myMemberId;
            const auto sealed =
                sealBlendPayload(blendKey.data(), pTopic,
                                 profileToJson(*recCopy.mine).dump(-1, ' ', false, json::error_handler_t::replace));
            if (!sealed.empty() && client.publish(pTopic, sealed.data(), sealed.size(), true)) {
                recCopy.syncedAt = ot::core::nowUnixSeconds();
            }
        }
        if (syncWaitMs > 0) ::Sleep(static_cast<DWORD>(syncWaitMs));
        client.disconnect();

        std::scoped_lock lock(mu);
        for (auto& b : blends) {
            if (b.id != recCopy.id) continue;
            if (recCopy.syncedAt > b.syncedAt) b.syncedAt = recCopy.syncedAt;
            std::scoped_lock lk(rxMu);
            for (const auto& prof : received) {
                b.others.erase(
                    std::remove_if(b.others.begin(), b.others.end(),
                                   [&](const BlendProfile& ex) { return ex.memberId == prof.memberId; }),
                    b.others.end());
                b.others.push_back(prof);
                if (b.others.size() > 32) {
                    b.others.erase(b.others.begin(), b.others.begin() + static_cast<std::ptrdiff_t>(b.others.size() - 32));
                }
                b.syncedAt = ot::core::nowUnixSeconds();
            }
            recCopy = b;
            break;
        }
        saveLocked();
    }
};

BlendService::BlendService(std::filesystem::path blendsDatPath)
    : _impl(std::make_unique<Impl>(this, std::move(blendsDatPath))) { load(); }

BlendService::~BlendService() = default;

void BlendService::load() {
    std::scoped_lock lock(_impl->mu);
    _impl->blends.clear();
    if (_impl->blendsPath.empty()) return;
    if (const auto raw = ot::core::Secret::read(_impl->blendsPath)) {
        const json arr = json::parse(*raw, nullptr, false);
        if (arr.is_array()) {
            for (const auto& item : arr) {
                if (_impl->blends.size() >= 64) break;
                _impl->blends.push_back(recordFromJson(item));
            }
        }
    }
}

std::vector<BlendRecord> BlendService::blends() const {
    std::scoped_lock lock(_impl->mu);
    return _impl->blends;
}

void BlendService::setDefaultBroker(std::string broker) {
    if (broker.empty()) return;
    std::scoped_lock lock(_impl->mu);
    _impl->defaultBroker = std::move(broker);
}

std::string BlendService::fnvKey(std::string_view text) {
    const std::string s = trimLower(text);
    uint64_t hash = 14695981039346656037ULL;
    for (unsigned char b : s) {
        hash ^= b;
        hash *= 1099511628211ULL;
    }
    char buf[17];
    std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(hash));
    return buf;
}

BlendProfile BlendService::makeProfile(const std::vector<ot::core::HistoryEntry>& history,
                                       const std::vector<ot::catalog::Track>& libraryFallback, int64_t nowUnix,
                                       std::string memberId, std::string name) {
    const int64_t cutoff = nowUnix - static_cast<int64_t>(kWindowDays) * 86400;
    std::vector<const ot::core::HistoryEntry*> windowPlays;
    std::unordered_set<std::string> distinctWindow;
    for (const auto& e : history) {
        if (e.startedAtUnix >= cutoff && e.playedMs >= 30'000) {
            windowPlays.push_back(&e);
            distinctWindow.insert(fnvKey(e.trackName + "|" + e.artistName));
        }
    }
    int usedWindow = kWindowDays;
    if (distinctWindow.size() < 15) {
        windowPlays.clear();
        for (const auto& e : history) {
            if (e.playedMs >= 30'000) windowPlays.push_back(&e);
        }
        usedWindow = 0;
    }

    struct TrackAcc {
        BlendTasteTrack track;
        double score = 0.0;
    };
    struct ArtistAcc {
        BlendTasteArtist artist;
        double score = 0.0;
    };
    std::unordered_map<std::string, TrackAcc> trackAcc;
    std::unordered_map<std::string, ArtistAcc> artistAcc;

    const double decayFactor = usedWindow == 0 ? 365.0 : static_cast<double>(kHalfLifeDays);
    for (const auto* ev : windowPlays) {
        const double ageDays = (std::max)(0.0, static_cast<double>(nowUnix - ev->startedAtUnix) / 86400.0);
        const double w = std::pow(0.5, ageDays / decayFactor);
        const std::string firstArtist = firstCsvArtist(ev->artistName);
        const std::string tKey = fnvKey(ev->trackName + "|" + firstArtist);
        auto itT = trackAcc.find(tKey);
        if (itT != trackAcc.end()) {
            itT->second.score += w;
        } else {
            BlendTasteTrack bt;
            bt.key = tKey;
            bt.id = ev->trackId;
            bt.title = ev->trackName;
            bt.artists.push_back({ev->artistId, ev->artistName});
            bt.album = ev->albumName;
            bt.albumId = ev->albumId;
            bt.cover = ev->coverUrl;
            bt.durationMs = static_cast<int>(ev->durationMs);
            trackAcc.emplace(tKey, TrackAcc{std::move(bt), w});
        }
        if (!firstArtist.empty()) {
            const std::string aKey = fnvKey(firstArtist);
            auto itA = artistAcc.find(aKey);
            if (itA != artistAcc.end()) itA->second.score += w;
            else artistAcc.emplace(aKey, ArtistAcc{BlendTasteArtist{aKey, ev->artistId, firstArtist, 1}, w});
        }
    }

    if (trackAcc.size() < 5) {
        const std::size_t take = (std::min<std::size_t>)(35, libraryFallback.size());
        for (std::size_t i = 0; i < take; ++i) {
            const auto& tr = libraryFallback[i];
            const std::string firstArtist = tr.artists.empty() ? std::string{} : tr.artists.front().name;
            const std::string tKey = fnvKey(tr.name + "|" + firstArtist);
            if (trackAcc.find(tKey) == trackAcc.end()) {
                BlendTasteTrack bt;
                bt.key = tKey;
                bt.id = tr.id;
                bt.title = tr.name;
                bt.artists = tr.artists;
                bt.album = tr.album.name;
                bt.albumId = tr.album.id;
                if (!tr.album.images.empty()) bt.cover = tr.album.images.front().url;
                bt.durationMs = tr.durationMs;
                trackAcc.emplace(tKey, TrackAcc{std::move(bt), 1.0});
            }
            if (!firstArtist.empty()) {
                const std::string aKey = fnvKey(firstArtist);
                if (artistAcc.find(aKey) == artistAcc.end()) {
                    artistAcc.emplace(aKey, ArtistAcc{BlendTasteArtist{aKey, "", firstArtist, 1}, 1.0});
                }
            }
        }
    }

    double maxT = 1.0;
    for (const auto& [_, v] : trackAcc) maxT = (std::max)(maxT, v.score);
    double maxA = 1.0;
    for (const auto& [_, v] : artistAcc) maxA = (std::max)(maxA, v.score);

    std::vector<TrackAcc> rankedTracks;
    rankedTracks.reserve(trackAcc.size());
    for (auto& [_, v] : trackAcc) rankedTracks.push_back(std::move(v));
    std::sort(rankedTracks.begin(), rankedTracks.end(), [](const TrackAcc& a, const TrackAcc& b) {
        if (a.score != b.score) return a.score > b.score;
        return a.track.key < b.track.key;
    });
    if (rankedTracks.size() > kMaxProfileTracks) rankedTracks.resize(kMaxProfileTracks);

    std::vector<ArtistAcc> rankedArtists;
    rankedArtists.reserve(artistAcc.size());
    for (auto& [_, v] : artistAcc) rankedArtists.push_back(std::move(v));
    std::sort(rankedArtists.begin(), rankedArtists.end(), [](const ArtistAcc& a, const ArtistAcc& b) {
        if (a.score != b.score) return a.score > b.score;
        return a.artist.key < b.artist.key;
    });
    if (rankedArtists.size() > kMaxProfileArtists) rankedArtists.resize(kMaxProfileArtists);

    BlendProfile prof;
    prof.memberId = std::move(memberId);
    prof.name = std::move(name);
    prof.atUnix = nowUnix - (nowUnix % 3600);
    prof.windowDays = usedWindow;
    prof.tracks.reserve(rankedTracks.size());
    for (auto& t : rankedTracks) {
        t.track.weight = std::clamp(static_cast<int>(std::llround(100.0 * t.score / maxT)), 1, 100);
        prof.tracks.push_back(std::move(t.track));
    }
    prof.artists.reserve(rankedArtists.size());
    for (auto& a : rankedArtists) {
        a.artist.weight = std::clamp(static_cast<int>(std::llround(100.0 * a.score / maxA)), 1, 100);
        prof.artists.push_back(std::move(a.artist));
    }
    return prof;
}

int BlendService::computeTasteMatch(const std::vector<BlendProfile>& profiles) {
    if (profiles.size() < 2) return -1;
    double pairSum = 0.0;
    int pairs = 0;
    for (std::size_t i = 0; i < profiles.size(); ++i) {
        std::unordered_map<std::string, double> aI, tI;
        for (const auto& a : profiles[i].artists) aI[a.key] = static_cast<double>(a.weight);
        for (const auto& t : profiles[i].tracks) tI[t.key] = static_cast<double>(t.weight);
        for (std::size_t j = i + 1; j < profiles.size(); ++j) {
            std::unordered_map<std::string, double> aJ, tJ;
            for (const auto& a : profiles[j].artists) aJ[a.key] = static_cast<double>(a.weight);
            for (const auto& t : profiles[j].tracks) tJ[t.key] = static_cast<double>(t.weight);
            const double ao = weightedOverlap(aI, aJ);
            const double to = weightedOverlap(tI, tJ);
            const double combined = std::clamp(0.70 * ao + 0.30 * to, 0.0, 1.0);
            const double curved = 1.0 - std::pow(1.0 - combined, 3.0);
            pairSum += curved;
            ++pairs;
        }
    }
    return static_cast<int>(std::llround(100.0 * (pairSum / static_cast<double>((std::max)(1, pairs)))));
}

BlendService::PrivacyPreview BlendService::buildPrivacyPreview(const BlendProfile& profile, std::size_t maxItems) {
    PrivacyPreview preview;
    preview.displayName = profile.name.empty() ? "You" : profile.name;
    preview.windowDays = profile.windowDays > 0 ? profile.windowDays : kWindowDays;
    preview.trackCount = profile.tracks.size();
    preview.artistCount = profile.artists.size();
    preview.consentRequired = true;
    for (std::size_t i = 0; i < profile.tracks.size() && i < maxItems; ++i) {
        const auto& t = profile.tracks[i];
        std::string line = t.title;
        if (!t.artists.empty() && !t.artists.front().name.empty()) {
            line += " — " + t.artists.front().name;
        }
        preview.topTrackSummaries.push_back(std::move(line));
    }
    for (std::size_t i = 0; i < profile.artists.size() && i < maxItems; ++i) {
        if (!profile.artists[i].name.empty()) preview.topArtistNames.push_back(profile.artists[i].name);
    }
    preview.privacyNote =
        "Encrypted end-to-end with AES-256-GCM. Only your top " + std::to_string(preview.trackCount) +
        " songs and " + std::to_string(preview.artistCount) + " artists from the last " +
        std::to_string(preview.windowDays) + " days are shared—never your full history, email, or local paths.";
    return preview;
}

BlendMix BlendService::buildMix(const std::vector<BlendProfile>& inputProfiles) {
    std::unordered_map<std::string, BlendProfile> latest;
    for (const auto& p : inputProfiles) {
        auto it = latest.find(p.memberId);
        if (it == latest.end() || p.atUnix > it->second.atUnix) latest[p.memberId] = p;
    }
    std::vector<BlendProfile> profiles;
    profiles.reserve(latest.size());
    for (auto& [_, p] : latest) profiles.push_back(std::move(p));
    std::sort(profiles.begin(), profiles.end(),
              [](const BlendProfile& a, const BlendProfile& b) { return a.memberId < b.memberId; });
    if (profiles.size() > 10) profiles.resize(10);

    BlendMix mix;
    for (const auto& p : profiles) {
        mix.members.push_back(p.memberId);
        mix.names.push_back(p.name);
    }
    mix.matchPercent = computeTasteMatch(profiles);
    if (profiles.empty()) return mix;

    struct Entry {
        std::string key;
        BlendTasteTrack sample;
        std::vector<int> who;
        int combinedWeight = 0;
    };
    std::unordered_map<std::string, Entry> bySong;
    for (int mi = 0; mi < static_cast<int>(profiles.size()); ++mi) {
        for (const auto& tr : profiles[static_cast<std::size_t>(mi)].tracks) {
            auto it = bySong.find(tr.key);
            if (it == bySong.end()) {
                bySong.emplace(tr.key, Entry{tr.key, tr, {mi}, tr.weight});
            } else {
                if (std::find(it->second.who.begin(), it->second.who.end(), mi) == it->second.who.end()) {
                    it->second.who.push_back(mi);
                }
                it->second.combinedWeight += tr.weight;
            }
        }
    }

    std::vector<const Entry*> shared;
    for (const auto& [_, e] : bySong) {
        if (e.who.size() >= 2) shared.push_back(&e);
    }
    std::sort(shared.begin(), shared.end(), [](const Entry* a, const Entry* b) {
        if (a->who.size() != b->who.size()) return a->who.size() > b->who.size();
        if (a->combinedWeight != b->combinedWeight) return a->combinedWeight > b->combinedWeight;
        return a->key < b->key;
    });

    std::unordered_set<std::string> chosen;
    for (const Entry* e : shared) {
        if (mix.rows.size() >= kMaxMixRows) break;
        chosen.insert(e->key);
        mix.rows.push_back({toCatalogTrack(e->sample), e->who});
        ++mix.sharedCount;
    }

    std::vector<std::size_t> cursors(profiles.size(), 0);
    bool progressed = true;
    while (mix.rows.size() < kMaxMixRows && progressed) {
        progressed = false;
        for (std::size_t mi = 0; mi < profiles.size() && mix.rows.size() < kMaxMixRows; ++mi) {
            while (cursors[mi] < profiles[mi].tracks.size()) {
                const auto& tr = profiles[mi].tracks[cursors[mi]++];
                if (chosen.insert(tr.key).second) {
                    mix.rows.push_back({toCatalogTrack(tr), bySong.at(tr.key).who});
                    progressed = true;
                    break;
                }
            }
        }
    }
    return mix;
}

BlendRecord BlendService::createBlend(BlendProfile myProfile, int syncWaitMs) {
    const auto blendId = randomBytes(12);
    const auto blendKey = randomBytes(32);
    if (blendId.size() != 12 || blendKey.size() != 32) return {};
    std::string broker;
    {
        std::scoped_lock lock(_impl->mu);
        broker = _impl->defaultBroker;
    }
    const std::string link = replaceFirst(ListenTogetherService::formatInvite(blendId, blendKey, broker), "://jam/", "://blend/");
    const auto idHash = sha256Bytes(blendId.data(), blendId.size());
    if (idHash.size() != 32) return {};
    const std::string topicId = hexLower(idHash.data(), idHash.size()).substr(0, 24);

    BlendRecord rec;
    rec.id = topicId;
    rec.link = link;
    rec.myMemberId = myProfile.memberId;
    rec.mine = std::move(myProfile);
    rec.creator = true;
    rec.createdAt = ot::core::nowUnixSeconds();
    {
        std::scoped_lock lock(_impl->mu);
        _impl->blends.insert(_impl->blends.begin(), rec);
        _impl->saveLocked();
    }
    _impl->syncWithBroker(rec, blendKey, broker, syncWaitMs, false);
    if (onChanged) onChanged();
    return rec;
}

std::optional<BlendRecord> BlendService::joinOrSyncInvite(std::string_view inviteLink, BlendProfile myProfile,
                                                          int syncWaitMs) {
    const std::string clean = replaceFirst(std::string(inviteLink), "://blend/", "://jam/");
    std::vector<uint8_t> idBytes, keyBytes;
    std::string broker;
    if (!ListenTogetherService::tryParseInvite(clean, idBytes, keyBytes, broker)) return std::nullopt;
    const auto idHash = sha256Bytes(idBytes.data(), idBytes.size());
    if (idHash.size() != 32) return std::nullopt;
    const std::string topicId = hexLower(idHash.data(), idHash.size()).substr(0, 24);

    BlendRecord recCopy;
    bool enforcePublicHost = true;
    {
        std::scoped_lock lock(_impl->mu);
        if (broker.empty()) {
            broker = _impl->defaultBroker;
            enforcePublicHost = false;
        } else if (broker == _impl->defaultBroker) {
            enforcePublicHost = false;
        }
        auto it = std::find_if(_impl->blends.begin(), _impl->blends.end(),
                               [&](const BlendRecord& b) { return b.id == topicId; });
        if (it == _impl->blends.end()) {
            BlendRecord created;
            created.id = topicId;
            created.link = std::string(inviteLink);
            created.myMemberId = myProfile.memberId;
            created.mine = std::move(myProfile);
            created.creator = false;
            created.createdAt = ot::core::nowUnixSeconds();
            _impl->blends.insert(_impl->blends.begin(), std::move(created));
            recCopy = _impl->blends.front();
        } else {
            it->mine = std::move(myProfile);
            recCopy = *it;
        }
        _impl->saveLocked();
    }
    _impl->syncWithBroker(recCopy, keyBytes, broker, syncWaitMs, enforcePublicHost);
    if (onChanged) onChanged();
    return recCopy;
}

bool BlendService::refreshBlend(std::string_view blendId, BlendProfile updatedProfile, int syncWaitMs) {
    BlendRecord recCopy;
    std::vector<uint8_t> idBytes, keyBytes;
    std::string broker;
    std::string configuredDefault;
    {
        std::scoped_lock lock(_impl->mu);
        auto it = std::find_if(_impl->blends.begin(), _impl->blends.end(),
                               [&](const BlendRecord& b) { return b.id == blendId; });
        if (it == _impl->blends.end()) return false;
        updatedProfile.memberId = it->myMemberId;
        it->mine = std::move(updatedProfile);
        recCopy = *it;
        _impl->saveLocked();
        configuredDefault = _impl->defaultBroker;
    }
    const std::string clean = replaceFirst(recCopy.link, "://blend/", "://jam/");
    if (ListenTogetherService::tryParseInvite(clean, idBytes, keyBytes, broker)) {
        const bool enforcePublicHost = !broker.empty() && broker != configuredDefault;
        if (broker.empty()) broker = configuredDefault;
        _impl->syncWithBroker(recCopy, keyBytes, broker, syncWaitMs, enforcePublicHost);
    }
    if (onChanged) onChanged();
    return true;
}

bool BlendService::leaveBlend(std::string_view blendId) {
    bool erased = false;
    {
        std::scoped_lock lock(_impl->mu);
        const std::size_t before = _impl->blends.size();
        _impl->blends.erase(
            std::remove_if(_impl->blends.begin(), _impl->blends.end(),
                           [&](const BlendRecord& b) { return b.id == blendId; }),
            _impl->blends.end());
        erased = _impl->blends.size() != before;
        if (erased) _impl->saveLocked();
    }
    if (erased && onChanged) onChanged();
    return erased;
}

} // namespace ot::social
