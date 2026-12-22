#include "core/Audiobooks.h"

#include "core/JsonSafe.h"
#include "core/Util.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <unordered_set>

namespace ot::core::audiobook {

using nlohmann::json;

namespace {

std::string lowerAscii(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::string trim(std::string_view s) {
    size_t a = 0;
    size_t b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return std::string(s.substr(a, b - a));
}

std::string percentEncode(std::string_view s) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() + 16);
    for (unsigned char c : s) {
        const bool safe = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                          c == '-' || c == '_' || c == '.' || c == '~';
        if (safe) out.push_back(static_cast<char>(c));
        else {
            out.push_back('%');
            out.push_back(kHex[c >> 4]);
            out.push_back(kHex[c & 0x0F]);
        }
    }
    return out;
}

std::string extractHostLower(std::string_view url) {
    const std::string l = lowerAscii(trim(url));
    if (!l.starts_with("https://")) return {};
    const std::string_view rest = std::string_view(l).substr(8);
    const size_t end = rest.find_first_of("/?#");
    const std::string_view authority = rest.substr(0, end);
    if (authority.empty() || authority.find('@') != std::string_view::npos) return {};
    std::string_view host = authority;
    if (const size_t colon = authority.find(':'); colon != std::string_view::npos) {
        if (authority.substr(colon + 1) != "443") return {};
        host = authority.substr(0, colon);
    }
    return std::string(host);
}

bool isDigitsOnly(std::string_view s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](unsigned char c) { return c >= '0' && c <= '9'; });
}

int64_t parsePlaytimeMs(std::string_view s) {
    const std::string t = trim(s);
    if (t.empty()) return 0;
    if (t.find(':') != std::string::npos) {
        int64_t totalSec = 0;
        size_t pos = 0;
        while (pos < t.size()) {
            const size_t c = t.find(':', pos);
            const std::string_view seg = t.substr(pos, c == std::string_view::npos ? t.size() - pos : c - pos);
            int64_t v = 0;
            if (std::from_chars(seg.data(), seg.data() + seg.size(), v).ec != std::errc{} || v < 0) return 0;
            totalSec = totalSec * 60 + v;
            if (c == std::string_view::npos) break;
            pos = c + 1;
        }
        return totalSec * 1000;
    }
    int64_t sec = 0;
    if (std::from_chars(t.data(), t.data() + t.size(), sec).ec == std::errc{} && sec > 0) return sec * 1000;
    return 0;
}

std::string jsonStr(const json& obj, const char* key) {
    const auto it = obj.find(key);
    if (it == obj.end()) return {};
    if (it->is_string()) return it->get<std::string>();
    if (it->is_number_integer()) return std::to_string(it->get<int64_t>());
    return {};
}

std::string archiveIdentifierFromUrl(std::string_view url) {
    const std::string l = lowerAscii(url);
    const size_t pos = l.find("archive.org/details/");
    if (pos == std::string::npos) return {};
    const size_t start = pos + 20;
    const size_t end = l.find_first_of("/?#", start);
    return std::string(url.substr(start, end == std::string::npos ? url.size() - start : end - start));
}

HttpResponse defaultGet(std::string_view url) {
    if (!isAllowedAudiobookApiUrl(url)) return {};
    return HttpClient::get().get(std::string(url), {{"User-Agent", "OmniTune/0.3 (+https://github.com/omnitune)"}});
}

std::string formatAuthor(const json& authors) {
    if (!authors.is_array() || authors.empty()) return {};
    const auto& first = authors.front();
    if (!first.is_object()) return {};
    const std::string fn = trim(jsonStr(first, "first_name"));
    const std::string ln = trim(jsonStr(first, "last_name"));
    if (!fn.empty() && !ln.empty()) return fn + " " + ln;
    return !ln.empty() ? ln : fn;
}

std::string normalizeCoverUrl(std::string_view raw, std::string_view identifier) {
    if (!raw.empty()) {
        std::string candidate(raw);
        if (lowerAscii(candidate).starts_with("http://archive.org/") ||
            lowerAscii(candidate).starts_with("http://librivox.org/")) {
            candidate.replace(0, 4, "https");
        }
        if (isAllowedAudiobookMediaUrl(candidate)) return candidate;
    }
    if (!identifier.empty()) {
        return "https://archive.org/services/img/" + percentEncode(identifier);
    }
    return {};
}

std::string normalizeAudioUrl(std::string_view raw) {
    std::string url = trim(raw);
    if (lowerAscii(url).starts_with("http://archive.org/") ||
        lowerAscii(url).starts_with("http://www.archive.org/")) {
        url.replace(0, 4, "https");
    }
    if (isAllowedAudiobookMediaUrl(url)) return url;
    return {};
}

} // namespace

std::string Summary::effectiveCoverUrl() const {
    if (!coverUrl.empty() && isAllowedAudiobookMediaUrl(coverUrl)) return coverUrl;
    if (!identifier.empty()) return "https://archive.org/services/img/" + percentEncode(identifier);
    return {};
}

std::string Summary::feedUrl() const {
    if (!isDigitsOnly(id)) return {};
    return "https://librivox.org/rss/" + id;
}

std::vector<std::string> Book::uniqueReaders() const {
    std::vector<std::string> out;
    std::unordered_set<std::string> seen;
    for (const auto& s : sections) {
        for (const auto& r : s.readers) {
            const std::string key = lowerAscii(r);
            if (!r.empty() && seen.insert(key).second) out.push_back(r);
        }
    }
    return out;
}

double SavedBook::progressFraction() const {
    if (chapterCount <= 0) return 0.0;
    const double done = static_cast<double>(std::clamp(static_cast<int>(playedChapters.size()), 0, chapterCount));
    const double partial = (currentChapter >= 0 && currentChapter < chapterCount && positionMs > 0) ? 0.25 : 0.0;
    return std::clamp((done + partial) / static_cast<double>(chapterCount), 0.0, 1.0);
}

bool isAllowedAudiobookApiUrl(std::string_view url) {
    const std::string host = extractHostLower(url);
    return host == "librivox.org" || host == "www.librivox.org" ||
           host == "archive.org" || host == "www.archive.org";
}

bool isAllowedAudiobookMediaUrl(std::string_view url) {
    const std::string host = extractHostLower(url);
    if (host.empty()) return false;
    return host == "librivox.org" || host == "www.librivox.org" ||
           host == "archive.org" || host == "www.archive.org" ||
           host.ends_with(".archive.org");
}

bool isAudiobookFeed(std::string_view urlOrId) {
    const std::string l = lowerAscii(urlOrId);
    return l.starts_with("audiobook:") || l.starts_with("librivox:") ||
           l.find("librivox.org/rss/") != std::string::npos;
}

std::string sanitizePlainText(std::string_view input, size_t maxLen) {
    std::string out;
    out.reserve((std::min)(input.size(), maxLen));
    bool inTag = false;
    bool prevSpace = false;
    for (size_t i = 0; i < input.size() && out.size() < maxLen; ++i) {
        const unsigned char c = static_cast<unsigned char>(input[i]);
        if (c == '<') { inTag = true; continue; }
        if (c == '>') { inTag = false; if (!prevSpace && !out.empty()) { out.push_back(' '); prevSpace = true; } continue; }
        if (inTag) continue;
        if (c < 0x20 && c != '\n' && c != '\t') continue;
        if (c == '\r') continue;
        if (c == ' ' || c == '\t' || c == '\n') {
            if (!prevSpace && !out.empty()) { out.push_back(' '); prevSpace = true; }
            continue;
        }
        out.push_back(static_cast<char>(c));
        prevSpace = false;
    }
    return trim(out);
}

const std::vector<std::string_view>& browseGenres() {
    static const std::vector<std::string_view> kGenres{
        "All", "Fiction", "Mystery", "Science Fiction", "Fantasy",
        "History", "Biography", "Philosophy", "Classics", "Short Stories",
    };
    return kGenres;
}

std::vector<Summary> parseLibriVoxFeedJson(std::string_view jsonText) {
    std::vector<Summary> out;
    const json doc = json::parse(jsonText, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) return out;
    const auto it = doc.find("books");
    if (it == doc.end() || !it->is_array()) return out;
    out.reserve(it->size());
    for (const auto& b : *it) {
        if (!b.is_object()) continue;
        Summary s;
        s.id = trim(jsonStr(b, "id"));
        if (!isDigitsOnly(s.id)) continue;
        s.title = sanitizePlainText(jsonStr(b, "title"), 240);
        if (s.title.empty()) continue;
        if (const auto auth = b.find("authors"); auth != b.end()) s.author = sanitizePlainText(formatAuthor(*auth), 160);
        s.language = sanitizePlainText(jsonStr(b, "language"), 64);
        s.identifier = archiveIdentifierFromUrl(jsonStr(b, "url_iarchive"));
        s.totalMs = parsePlaytimeMs(jsonStr(b, "totaltime"));
        if (s.totalMs <= 0) s.totalMs = parsePlaytimeMs(jsonStr(b, "totaltimesecs"));
        s.coverUrl = normalizeCoverUrl({}, s.identifier);
        out.push_back(std::move(s));
    }
    return out;
}

std::optional<Book> parseLibriVoxBookJson(std::string_view jsonText) {
    const json doc = json::parse(jsonText, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) return std::nullopt;
    const auto it = doc.find("books");
    if (it == doc.end() || !it->is_array() || it->empty() || !it->front().is_object()) return std::nullopt;
    const json& b = it->front();

    Book book;
    book.id = trim(jsonStr(b, "id"));
    if (!isDigitsOnly(book.id)) return std::nullopt;
    book.title = sanitizePlainText(jsonStr(b, "title"), 240);
    if (book.title.empty()) return std::nullopt;
    book.description = sanitizePlainText(jsonStr(b, "description"), 2000);
    book.language = sanitizePlainText(jsonStr(b, "language"), 64);
    book.year = sanitizePlainText(jsonStr(b, "copyright_year"), 16);
    book.identifier = archiveIdentifierFromUrl(jsonStr(b, "url_iarchive"));
    book.totalMs = parsePlaytimeMs(jsonStr(b, "totaltime"));
    if (book.totalMs <= 0) book.totalMs = parsePlaytimeMs(jsonStr(b, "totaltimesecs"));
    const std::string lvUrl = jsonStr(b, "url_librivox");
    if (isAllowedAudiobookApiUrl(lvUrl)) book.librivoxUrl = lvUrl;
    book.coverUrl = normalizeCoverUrl({}, book.identifier);

    if (const auto auth = b.find("authors"); auth != b.end() && auth->is_array()) {
        for (const auto& a : *auth) {
            if (!a.is_object()) continue;
            const std::string fn = trim(jsonStr(a, "first_name"));
            const std::string ln = trim(jsonStr(a, "last_name"));
            std::string full = (!fn.empty() && !ln.empty()) ? (fn + " " + ln) : (!ln.empty() ? ln : fn);
            if (!full.empty()) book.authors.push_back(sanitizePlainText(full, 120));
        }
        if (!book.authors.empty()) book.author = book.authors.front();
    }
    if (const auto genres = b.find("genres"); genres != b.end() && genres->is_array()) {
        for (const auto& g : *genres) {
            if (!g.is_object()) continue;
            const std::string name = sanitizePlainText(jsonStr(g, "name"), 64);
            if (!name.empty()) book.genres.push_back(name);
        }
    }
    if (const auto secs = b.find("sections"); secs != b.end() && secs->is_array()) {
        for (const auto& sec : *secs) {
            if (!sec.is_object()) continue;
            Section s;
            const std::string numStr = jsonStr(sec, "section_number");
            int num = 0;
            std::from_chars(numStr.data(), numStr.data() + numStr.size(), num);
            s.number = num;
            s.title = sanitizePlainText(jsonStr(sec, "title"), 200);
            if (s.title.empty()) s.title = "Chapter " + std::to_string(num > 0 ? num : static_cast<int>(book.sections.size() + 1));
            s.url = normalizeAudioUrl(jsonStr(sec, "listen_url"));
            s.durationMs = parsePlaytimeMs(jsonStr(sec, "playtime"));
            if (const auto rds = sec.find("readers"); rds != sec.end() && rds->is_array()) {
                for (const auto& r : *rds) {
                    if (!r.is_object()) continue;
                    const std::string name = sanitizePlainText(jsonStr(r, "display_name"), 100);
                    if (!name.empty()) s.readers.push_back(name);
                }
            }
            book.sections.push_back(std::move(s));
        }
    }
    return book;
}

std::vector<Summary> parseArchiveSearchJson(std::string_view jsonText) {
    std::vector<Summary> out;
    const json doc = json::parse(jsonText, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) return out;
    const auto resp = doc.find("response");
    if (resp == doc.end() || !resp->is_object()) return out;
    const auto docs = resp->find("docs");
    if (docs == resp->end() || !docs->is_array()) return out;
    for (const auto& d : *docs) {
        if (!d.is_object()) continue;
        std::string callNum = trim(jsonStr(d, "call_number"));
        if (!isDigitsOnly(callNum)) continue;
        Summary s;
        s.id = callNum;
        s.title = sanitizePlainText(jsonStr(d, "title"), 240);
        if (s.title.empty()) continue;
        s.identifier = trim(jsonStr(d, "identifier"));
        if (const auto cr = d.find("creator"); cr != d.end()) {
            if (cr->is_string()) s.author = sanitizePlainText(cr->get<std::string>(), 140);
            else if (cr->is_array() && !cr->empty() && cr->front().is_string())
                s.author = sanitizePlainText(cr->front().get<std::string>(), 140);
        }
        if (const auto dl = d.find("downloads"); dl != d.end() && dl->is_number_integer()) {
            s.downloads = dl->get<int64_t>();
        }
        s.coverUrl = normalizeCoverUrl({}, s.identifier);
        out.push_back(std::move(s));
    }
    return out;
}

std::vector<Summary> fetchBrowse(std::string_view genre, std::string_view language,
                                 int limit, const HttpGetFn& transport) {
    const int capped = std::clamp(limit, 1, 50);
    const auto get = transport ? transport : defaultGet;
    std::string url = "https://librivox.org/api/feed/audiobooks/?format=json&limit=" + std::to_string(capped);
    if (!genre.empty() && genre != "All") {
        url += "&genre=" + percentEncode(genre);
    }
    const auto resp = get(url);
    if (!resp.ok()) return {};
    auto list = parseLibriVoxFeedJson(resp.body);
    if (!language.empty() && language != "*") {
        const std::string want = lowerAscii(language);
        std::stable_sort(list.begin(), list.end(), [&](const Summary& a, const Summary& b) {
            return (lowerAscii(a.language) == want) > (lowerAscii(b.language) == want);
        });
    }
    return list;
}

std::vector<Summary> searchBooks(std::string_view query, std::string_view /*language*/,
                                 int limit, const HttpGetFn& transport) {
    const std::string q = trim(query);
    if (q.empty()) return {};
    const int capped = std::clamp(limit, 1, 50);
    const auto get = transport ? transport : defaultGet;

    // Prefer archive.org librivoxaudio search (supports substring matching on title & author + popularity sort).
    std::string archUrl = "https://archive.org/advancedsearch.php?q=collection%3Alibrivoxaudio+AND+(" +
                          percentEncode(q) + ")&fl[]=identifier&fl[]=title&fl[]=creator&fl[]=call_number&fl[]=downloads"
                          "&sort[]=downloads+desc&rows=" + std::to_string(capped) + "&output=json";
    if (const auto resp = get(archUrl); resp.ok()) {
        auto hits = parseArchiveSearchJson(resp.body);
        if (!hits.empty()) return hits;
    }

    // Fallback: LibriVox prefix title query.
    const std::string lvUrl = "https://librivox.org/api/feed/audiobooks/?format=json&limit=" +
                              std::to_string(capped) + "&title=%5E" + percentEncode(q);
    if (const auto resp = get(lvUrl); resp.ok()) {
        return parseLibriVoxFeedJson(resp.body);
    }
    return {};
}

std::optional<Book> fetchBookDetail(std::string_view bookId, const HttpGetFn& transport) {
    const std::string id = trim(bookId);
    if (!isDigitsOnly(id)) return std::nullopt;
    const auto get = transport ? transport : defaultGet;
    const std::string url = "https://librivox.org/api/feed/audiobooks/?id=" + id + "&extended=1&format=json";
    const auto resp = get(url);
    if (!resp.ok()) return std::nullopt;
    return parseLibriVoxBookJson(resp.body);
}

bool AudiobookStore::load(const fs::path& file) {
    std::lock_guard lock(_mutex);
    _books.clear();
    const auto text = readFileUtf8(file);
    if (!text) return false;
    const json doc = json::parse(*text, nullptr, false);
    if (doc.is_discarded() || !doc.is_array()) return false;
    for (const auto& item : doc) {
        if (!item.is_object()) continue;
        SavedBook sb;
        sb.summary.id = jsonStr(item, "id");
        if (!isDigitsOnly(sb.summary.id)) continue;
        sb.summary.title = jsonStr(item, "title");
        sb.summary.author = jsonStr(item, "author");
        sb.summary.language = jsonStr(item, "language");
        sb.summary.identifier = jsonStr(item, "identifier");
        sb.summary.coverUrl = normalizeCoverUrl(jsonStr(item, "coverUrl"), sb.summary.identifier);
        sb.summary.totalMs = ot::core::jsonInt64(item, "totalMs", 0);
        sb.currentChapter = ot::core::jsonInt(item, "currentChapter", 0);
        sb.positionMs = ot::core::jsonInt64(item, "positionMs", 0);
        sb.chapterCount = ot::core::jsonInt(item, "chapterCount", 0);
        sb.lastPlayedUnix = ot::core::jsonInt64(item, "lastPlayedUnix", 0);
        if (const auto played = item.find("playedChapters"); played != item.end() && played->is_array()) {
            for (const auto& c : *played) if (c.is_number_integer()) sb.playedChapters.push_back(c.get<int>());
        }
        _books.push_back(std::move(sb));
    }
    return true;
}

bool AudiobookStore::save(const fs::path& file) const {
    json arr = json::array();
    {
        std::lock_guard lock(_mutex);
        for (const auto& sb : _books) {
            arr.push_back({
                {"id", sb.summary.id},
                {"title", sb.summary.title},
                {"author", sb.summary.author},
                {"language", sb.summary.language},
                {"identifier", sb.summary.identifier},
                {"coverUrl", sb.summary.coverUrl},
                {"totalMs", sb.summary.totalMs},
                {"currentChapter", sb.currentChapter},
                {"positionMs", sb.positionMs},
                {"chapterCount", sb.chapterCount},
                {"lastPlayedUnix", sb.lastPlayedUnix},
                {"playedChapters", sb.playedChapters},
            });
        }
    }
    return writeFileUtf8(file, arr.dump(2), /*withBom=*/false);
}

void AudiobookStore::upsertSaved(SavedBook entry) {
    if (!isDigitsOnly(entry.summary.id)) return;
    std::lock_guard lock(_mutex);
    for (auto& existing : _books) {
        if (existing.summary.id == entry.summary.id) {
            existing = std::move(entry);
            return;
        }
    }
    _books.push_back(std::move(entry));
}

bool AudiobookStore::removeSaved(std::string_view bookId) {
    std::lock_guard lock(_mutex);
    const size_t before = _books.size();
    std::erase_if(_books, [&](const SavedBook& sb) { return sb.summary.id == bookId; });
    return _books.size() < before;
}

void AudiobookStore::updateResume(const Summary& summary, int chapterIndex, int64_t positionMs,
                                  int totalChapters, bool markPlayed, int64_t nowUnix) {
    if (!isDigitsOnly(summary.id)) return;
    std::lock_guard lock(_mutex);
    SavedBook* target = nullptr;
    for (auto& sb : _books) {
        if (sb.summary.id == summary.id) { target = &sb; break; }
    }
    if (!target) {
        _books.push_back({});
        target = &_books.back();
        target->summary = summary;
    }
    target->currentChapter = (std::max)(0, chapterIndex);
    target->positionMs = (std::max)(int64_t{0}, positionMs);
    if (totalChapters > 0) target->chapterCount = totalChapters;
    target->lastPlayedUnix = nowUnix;
    if (markPlayed && std::find(target->playedChapters.begin(), target->playedChapters.end(), chapterIndex) ==
                          target->playedChapters.end()) {
        target->playedChapters.push_back(chapterIndex);
    }
}

std::optional<SavedBook> AudiobookStore::find(std::string_view bookId) const {
    std::lock_guard lock(_mutex);
    for (const auto& sb : _books) {
        if (sb.summary.id == bookId) return sb;
    }
    return std::nullopt;
}

std::vector<SavedBook> AudiobookStore::savedBooks() const {
    std::lock_guard lock(_mutex);
    return _books;
}

size_t AudiobookStore::size() const {
    std::lock_guard lock(_mutex);
    return _books.size();
}

} // namespace ot::core::audiobook
