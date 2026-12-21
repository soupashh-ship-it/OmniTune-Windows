#include "remote/RemoteState.h"

#include "core/I18n.h"

#include <qrcodegen.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace ot::remote {

using nlohmann::json;

namespace {

std::string dumpJson(const json& j) { return j.dump(-1, ' ', false, json::error_handler_t::replace); }

json artistRefs(const std::vector<ot::catalog::ArtistRef>& artists) {
    json arr = json::array();
    for (const auto& r : artists) arr.push_back({{"id", r.id}, {"name", r.name}});
    return arr;
}

std::string artistNames(const std::vector<ot::catalog::ArtistRef>& artists) {
    std::string s;
    for (const auto& r : artists) {
        if (r.name.empty()) continue;
        if (!s.empty()) s += ", ";
        s += r.name;
    }
    return s;
}

} // namespace

std::string coverUrl(const std::vector<ot::catalog::Image>& images, int minWidth, const CoverMapper& covers) {
    const ot::catalog::Image* img = ot::catalog::pickImage(images, minWidth);
    if (!img || img->url.empty()) return {};
    if (img->url.rfind("https://", 0) == 0 || img->url.rfind("http://", 0) == 0) return img->url;
    return covers ? covers(img->url) : std::string{};
}

json trackJson(const ot::catalog::Track& t, const CoverMapper& covers, int coverPx) {
    std::string cover = coverUrl(t.album.images, coverPx, covers);
    if (cover.empty() && !t.localPath.empty() && covers) cover = covers(t.localPath);
    json j = {
        {"id", t.id},
        {"title", t.name},
        {"artists", artistRefs(t.artists)},
        {"artist", artistNames(t.artists)},
        {"album", {{"id", t.album.id}, {"name", t.album.name}}},
        {"cover", cover},
        {"durationMs", t.durationMs},
    };
    if (!t.playable) j["playable"] = false;
    if (t.explicitContent) j["explicit"] = true;
    if (t.recommended) j["rec"] = true;
    return j;
}

json albumJson(const ot::catalog::Album& a, const CoverMapper& covers, int coverPx) {
    return {
        {"id", a.id},
        {"title", a.name},
        {"artist", artistNames(a.artists)},
        {"artists", artistRefs(a.artists)},
        {"year", a.year()},
        {"type", a.primaryType},
        {"cover", coverUrl(a.images, coverPx, covers)},
    };
}

json artistJson(const ot::catalog::Artist& a, const CoverMapper& covers, int coverPx) {
    return {{"id", a.id}, {"name", a.name}, {"cover", coverUrl(a.images, coverPx, covers)}};
}

json playlistJson(const ot::catalog::Playlist& p, const std::string& id, const std::string& count,
                    const CoverMapper& covers, int coverPx) {
    return {
        {"id", id},
        {"title", p.name},
        {"owner", p.ownerName},
        {"count", count},
        {"cover", coverUrl(p.images, coverPx, covers)},
    };
}

std::string stateJson(const NowPlaying& s, const CoverMapper& covers) {
    json j = {
        {"v", 1},
        {"status", s.status},
        {"playing", s.playing},
        {"positionMs", (std::max<int64_t>)(0, s.positionMs)},
        {"durationMs", (std::max<int64_t>)(0, s.durationMs)},
        {"speed", std::round(s.speed * 100.0f) / 100.0f},
        {"shuffle", s.shuffle},
        {"repeat", s.repeat},
        {"volume", std::round(std::clamp(s.volume, 0.0f, 1.0f) * 1000.0f) / 1000.0f},
        {"hasNext", s.hasNext},
        {"context", s.contextName},
    };
    if (!s.castDevice.empty()) j["device"] = s.castDevice;
    j["webPlayer"] = s.webPlayerMode;
    if (s.webPlayerMode && !s.webPlayerStreamUrl.empty()) j["streamUrl"] = s.webPlayerStreamUrl;
    if (!s.accentDark.base.empty() && !s.accentLight.base.empty()) {
        j["accent"] = {
            {"dark", {{"base", s.accentDark.base}, {"on", s.accentDark.on}}},
            {"light", {{"base", s.accentLight.base}, {"on", s.accentLight.on}}},
        };
    }
    if (s.track) {
        json t = trackJson(*s.track, covers, kCoverPx);
        std::string thumb = coverUrl(s.track->album.images, kThumbPx, covers);
        if (thumb.empty() && !s.track->localPath.empty() && covers) thumb = covers(s.track->localPath);
        t["thumb"] = thumb;
        j["track"] = std::move(t);
        j["liked"] = s.liked;
        j["canLike"] = s.canLike;
        j["live"] = s.live;
        j["podcast"] = s.podcast;
        j["canSeek"] = !s.live && s.durationMs > 0;
        if (s.live && !s.liveTitle.empty()) j["liveTitle"] = s.liveTitle;
    } else {
        j["track"] = nullptr;
    }
    return dumpJson(j);
}

std::string queueJson(const QueueView& q, const CoverMapper& covers) {
    json items = json::array();
    for (const auto& [index, track] : q.items) {
        if (!track) continue;
        json t = trackJson(*track, covers, kThumbPx);
        t["i"] = index;
        items.push_back(std::move(t));
    }
    json j = {{"current", q.current}, {"items", std::move(items)}, {"more", (std::max)(0, q.more)}};
    if (q.more > 0 && !q.moreText.empty()) j["moreText"] = q.moreText;
    return dumpJson(j);
}

std::string positionJson(int64_t positionMs, bool playing, std::string_view lyricLine) {
    json j = {{"p", (std::max<int64_t>)(0, positionMs)}, {"playing", playing}};
    if (!lyricLine.empty()) j["line"] = std::string(lyricLine);
    return dumpJson(j);
}

std::string lyricsSyncJson(const LyricsSyncClock& clock) {
    json j = {
        {"p", (std::max<int64_t>)(0, clock.positionMs)},
        {"epochMs", clock.clockEpochMs},
        {"offsetMs", clock.lyricOffsetMs},
        {"lineIndex", clock.activeLineIndex},
        {"playing", clock.playing},
    };
    if (!clock.activeLineText.empty()) j["line"] = clock.activeLineText;
    return dumpJson(j);
}

std::string hexColor(float r, float g, float b) {
    auto clampByte = [](float v) { return static_cast<int>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    char buf[8];
    std::snprintf(buf, sizeof(buf), "#%02X%02X%02X", clampByte(r), clampByte(g), clampByte(b));
    return buf;
}

std::string buildRemoteI18nJson() {
    const auto& i18n = ot::core::I18n::get();
    auto trOr = [&](std::string_view key, std::string_view fallback) -> std::string {
        std::string s = i18n.tr(key);
        return s.empty() ? std::string(fallback) : ot::core::I18n::applyBrand(std::move(s));
    };
    json strings = {
        {"title", trOr("Telefondan kumanda", "Phone remote")},
        {"pairHint", trOr("Bilgisayarındaki OmniTune'da Ayarlar › Telefondan kumanda bölümünü aç ve QR kodu bu telefonun kamerasıyla tara.",
                          "In OmniTune on your computer, open Settings › Phone remote and scan the QR code.")},
        {"codeLabel", trOr("Bağlantı kodu", "Pairing code")},
        {"connect", trOr("Bağlan", "Connect")},
        {"codeHint", trOr("Kodu QR ekranında bulabilirsin.", "Find the code on the QR screen.")},
        {"pairing", trOr("Eşleştiriliyor…", "Pairing…")},
        {"pairFailed", trOr("Bağlantı kodu geçersiz ya da yenilenmiş. QR kodu yeniden tara.",
                            "Invalid or rotated code. Scan the QR code again.")},
        {"revoked", trOr("Bu telefonun bağlantısı kesildi. Yeniden bağlanmak için QR kodu tara.",
                         "This phone was disconnected. Scan the QR code again.")},
        {"throttled", trOr("Çok fazla hatalı deneme. Biraz bekleyip yeniden dene.", "Too many attempts. Try again shortly.")},
        {"offline", trOr("OmniTune'a ulaşılamıyor. Yeniden bağlanılıyor…", "Reconnecting to OmniTune…")},
        {"disconnectPhone", trOr("Bu telefonun bağlantısını kes", "Disconnect this phone")},
        {"tabNow", trOr("Şimdi çalıyor", "Now playing")},
        {"tabQueue", trOr("Sıradaki", "Queue")},
        {"tabSearch", trOr("Ara", "Search")},
        {"tabLibrary", trOr("Kitaplık", "Library")},
        {"nowLabel", trOr("ŞİMDİ ÇALIYOR", "NOW PLAYING")},
        {"nothing", trOr("Şu an bir şey çalmıyor", "Nothing playing")},
        {"nothingHint", trOr("Ara sekmesinden bir şarkı bul ya da kitaplığından bir liste aç.",
                             "Search for a song or open a playlist from Library.")},
        {"play", trOr("Oynat", "Play")},
        {"pause", trOr("Duraklat", "Pause")},
        {"next", trOr("Sonraki", "Next")},
        {"prev", trOr("Önceki", "Previous")},
        {"shuffle", trOr("Karıştır", "Shuffle")},
        {"smartShuffle", trOr("Akıllı karıştırma", "Smart shuffle")},
        {"repeat", trOr("Tekrarla", "Repeat")},
        {"like", trOr("Beğen", "Like")},
        {"volume", trOr("Ses düzeyi", "Volume")},
        {"live", trOr("Canlı", "Live")},
        {"queueNow", trOr("ŞİMDİ", "NOW")},
        {"queueNext", trOr("SONRAKİ", "NEXT")},
        {"queueEmpty", trOr("Sıra boş. Bir şarkı çal, burada görünsün.", "Queue is empty.")},
        {"playNow", trOr("Şimdi çal", "Play now")},
        {"remove", trOr("Sıradan kaldır", "Remove from queue")},
        {"searchPlaceholder", trOr("Ne dinlemek istersin?  Sanatçı, albüm, şarkı", "Search songs, albums, artists")},
        {"songs", trOr("Şarkılar", "Songs")},
        {"albums", trOr("Albümler", "Albums")},
        {"playlists", trOr("Çalma listeleri", "Playlists")},
        {"artists", trOr("Sanatçılar", "Artists")},
        {"noResults", trOr("Sonuç bulunamadı", "No results")},
        {"searchFailed", trOr("Arama yapılamadı. Bağlantını kontrol et.", "Search failed.")},
        {"error", trOr("Bir şeyler ters gitti", "Something went wrong")},
        {"retry", trOr("Tekrar dene", "Retry")},
        {"loading", trOr("Yükleniyor…", "Loading…")},
        {"playSong", trOr("Çal", "Play")},
        {"playNext", trOr("Sonra çal", "Play next")},
        {"addToQueue", trOr("Sıraya ekle", "Add to queue")},
        {"goAlbum", trOr("Albüme git", "Go to album")},
        {"goArtist", trOr("Sanatçıya git", "Go to artist")},
        {"cancel", trOr("Vazgeç", "Cancel")},
        {"back", trOr("Geri", "Back")},
        {"album", trOr("Albüm", "Album")},
        {"single", trOr("Tekli", "Single")},
        {"playlist", trOr("Çalma listesi", "Playlist")},
        {"artist", trOr("Sanatçı", "Artist")},
        {"popular", trOr("Popüler", "Popular")},
        {"likedSongs", trOr("Beğenilen Şarkılar", "Liked Songs")},
        {"libraryEmpty", trOr("Kitaplığında henüz bir şey yok", "Your library is empty")},
    };
    return dumpJson({{"lang", i18n.current()}, {"s", std::move(strings)}});
}

QrMatrix encodeQrCode(std::string_view text) {
    QrMatrix out;
    if (text.empty()) return out;
    try {
        const std::string owned(text);
        const auto qr = qrcodegen::QrCode::encodeText(owned.c_str(), qrcodegen::QrCode::Ecc::MEDIUM);
        const int sz = qr.getSize();
        out.size = sz;
        out.modules.resize(static_cast<std::size_t>(sz) * static_cast<std::size_t>(sz), 0);
        for (int y = 0; y < sz; ++y) {
            for (int x = 0; x < sz; ++x) {
                out.modules[static_cast<std::size_t>(y) * static_cast<std::size_t>(sz) + static_cast<std::size_t>(x)] =
                    qr.getModule(x, y) ? 1 : 0;
            }
        }
    } catch (...) {
        out = {};
    }
    return out;
}

} // namespace ot::remote
