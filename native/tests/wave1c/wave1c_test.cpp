#include "TestHarness.h"

#include "audio/TagWriter.h"
#include "core/Audiobooks.h"
#include "core/Util.h"

#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

fs::path makeTempDir(const std::wstring& tag) {
    const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
    fs::path dir = fs::temp_directory_path() / (L"omnitune-wave1c-" + tag + L"-" + std::to_wstring(now));
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir;
}

std::vector<uint8_t> minimalPng() {
    // Valid 1x1 RGB PNG bytes (starts with 89 50 4E 47 0D 0A 1A 0A).
    return {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A,
        0x00, 0x00, 0x00, 0x0D, 'I', 'H', 'D', 'R',
        0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
        0x08, 0x02, 0x00, 0x00, 0x00, 0x90, 0x77, 0x53, 0xDE,
        0x00, 0x00, 0x00, 0x0C, 'I', 'D', 'A', 'T',
        0x08, 0xD7, 0x63, 0xF8, 0xCF, 0xC0, 0x00, 0x00, 0x03, 0x01, 0x01, 0x00,
        0x18, 0xDD, 0x8D, 0xB0,
        0x00, 0x00, 0x00, 0x00, 'I', 'E', 'N', 'D',
        0xAE, 0x42, 0x60, 0x82
    };
}

std::vector<uint8_t> minimalJpeg() {
    return {0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x10, 'J', 'F', 'I', 'F', 0x00, 0x01, 0x01, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0xFF, 0xD9};
}

void writeBytes(const fs::path& p, const std::vector<uint8_t>& bytes) {
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

void appendBe32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>(v & 0xFF));
}

std::vector<uint8_t> makeMp3Fixture() {
    // Raw MPEG frame payload (synthetic deterministic audio bytes).
    std::vector<uint8_t> bytes;
    for (int i = 0; i < 64; ++i) {
        bytes.push_back(0xFF);
        bytes.push_back(0xFB);
        bytes.push_back(0x90);
        bytes.push_back(static_cast<uint8_t>(i & 0xFF));
    }
    return bytes;
}

std::vector<uint8_t> makeFlacFixture() {
    std::vector<uint8_t> bytes{'f', 'L', 'a', 'C'};
    // STREAMINFO block (type 0, last=1, length=34)
    bytes.push_back(0x80);
    bytes.push_back(0x00);
    bytes.push_back(0x00);
    bytes.push_back(34);
    bytes.resize(bytes.size() + 34, 0x11);
    // Synthetic FLAC audio frames
    for (int i = 0; i < 128; ++i) bytes.push_back(static_cast<uint8_t>(0xA0 + (i % 32)));
    return bytes;
}

std::vector<uint8_t> makeMp4Fixture() {
    auto box = [](const char type[4], const std::vector<uint8_t>& payload) {
        std::vector<uint8_t> b;
        appendBe32(b, static_cast<uint32_t>(8 + payload.size()));
        b.insert(b.end(), type, type + 4);
        b.insert(b.end(), payload.begin(), payload.end());
        return b;
    };
    std::vector<uint8_t> ftypPayload{'M', '4', 'A', ' ', 0, 0, 0, 0, 'M', '4', 'A', ' ', 'i', 's', 'o', 'm'};
    auto ftyp = box("ftyp", ftypPayload);

    // Build stco pointing to mdat payload right after moov
    std::vector<uint8_t> stcoPayload(12, 0);
    stcoPayload[7] = 1; // 1 chunk offset entry
    auto stco = box("stco", stcoPayload);
    auto stbl = box("stbl", stco);
    auto minf = box("minf", stbl);
    auto mdia = box("mdia", minf);
    auto trak = box("trak", mdia);
    auto moov = box("moov", trak);

    std::vector<uint8_t> mdatPayload(96, 0x55);
    auto mdat = box("mdat", mdatPayload);

    // Patch initial stco entry to exact mdat payload start.
    const uint32_t mdatDataOff = static_cast<uint32_t>(ftyp.size() + moov.size() + 8);
    // stco payload starts at: moov(8) + trak(8) + mdia(8) + minf(8) + stbl(8) + stco(8) + 8 = 56
    const size_t stcoValPos = 56;
    moov[stcoValPos + 0] = static_cast<uint8_t>((mdatDataOff >> 24) & 0xFF);
    moov[stcoValPos + 1] = static_cast<uint8_t>((mdatDataOff >> 16) & 0xFF);
    moov[stcoValPos + 2] = static_cast<uint8_t>((mdatDataOff >> 8) & 0xFF);
    moov[stcoValPos + 3] = static_cast<uint8_t>(mdatDataOff & 0xFF);

    std::vector<uint8_t> out;
    out.insert(out.end(), ftyp.begin(), ftyp.end());
    out.insert(out.end(), moov.begin(), moov.end());
    out.insert(out.end(), mdat.begin(), mdat.end());
    return out;
}

void testLibriVoxAudiobooks() {
    using namespace ot::core::audiobook;
    EXPECT(isAllowedAudiobookApiUrl("https://librivox.org/api/feed/audiobooks/?format=json"));
    EXPECT(isAllowedAudiobookApiUrl("https://archive.org/advancedsearch.php?q=test"));
    EXPECT(!isAllowedAudiobookApiUrl("http://librivox.org/api/feed/audiobooks/"));
    EXPECT(!isAllowedAudiobookApiUrl("https://librivox.org.evil.com/api"));
    EXPECT(!isAllowedAudiobookApiUrl("https://user@librivox.org/api"));
    EXPECT(isAllowedAudiobookMediaUrl("https://ia800100.us.archive.org/1/items/test/ch1.mp3"));
    EXPECT(!isAllowedAudiobookMediaUrl("https://evil.example/ch1.mp3"));
    EXPECT(isAudiobookFeed("https://librivox.org/rss/52"));
    EXPECT(isAudiobookFeed("audiobook:11:0"));
    EXPECT(!isAudiobookFeed("yt:dX3k_QDnzHE"));

    EXPECT(sanitizePlainText("<b>Hello</b>\x01  World") == "Hello World");

    const std::string detailJson = R"({"books":[{
        "id":"52","title":"Pride and Prejudice","description":"<p>Classic novel</p>",
        "language":"English","copyright_year":"1813",
        "url_iarchive":"https://archive.org/details/pride_and_prejudice_librivox",
        "url_librivox":"https://librivox.org/pride-and-prejudice-by-jane-austen/",
        "totaltime":"11:30:00",
        "authors":[{"first_name":"Jane","last_name":"Austen"}],
        "genres":[{"name":"Classics"},{"name":"Romance"}],
        "sections":[{"section_number":"1","title":"Chapter 1","listen_url":"http://archive.org/download/pnp/ch1.mp3",
                     "playtime":"08:15","readers":[{"display_name":"Karen Savage"}]}]
    }]})";
    const auto book = parseLibriVoxBookJson(detailJson);
    EXPECT(book.has_value());
    EXPECT(book && book->id == "52" && book->author == "Jane Austen");
    EXPECT(book && book->description == "Classic novel");
    EXPECT(book && book->sections.size() == 1 && book->sections[0].url.starts_with("https://"));
    EXPECT(book && book->sections[0].durationMs == 495000);
    EXPECT(book && book->uniqueReaders().size() == 1 && book->uniqueReaders()[0] == "Karen Savage");

    const std::string archiveJson = R"({"response":{"docs":[{
        "call_number":"11","identifier":"sherlock_librivox","title":"Sherlock Holmes",
        "creator":"Arthur Conan Doyle","downloads":95000
    }]}})";
    const auto hits = parseArchiveSearchJson(archiveJson);
    EXPECT(hits.size() == 1 && hits[0].id == "11" && hits[0].effectiveCoverUrl().find("archive.org/services/img/") != std::string::npos);

    const fs::path dir = makeTempDir(L"ab");
    const fs::path file = dir / L"audiobooks.json";
    AudiobookStore store;
    store.updateResume(*book, 1, 125000, 10, true, 1700000000);
    EXPECT(store.save(file));

    AudiobookStore loaded;
    EXPECT(loaded.load(file));
    const auto found = loaded.find("52");
    EXPECT(found.has_value());
    EXPECT(found && found->currentChapter == 1 && found->positionMs == 125000);
    EXPECT(found && found->progressFraction() > 0.1 && found->progressFraction() < 0.2);
    std::error_code ec;
    fs::remove_all(dir, ec);
}

void verifyFormatRoundTrip(const fs::path& file, const std::vector<uint8_t>& fixture) {
    using namespace ot::audio::tags;
    writeBytes(file, fixture);
    const std::string origHash = audioPayloadSha256(file);
    EXPECT(!origHash.empty());

    Edit edit;
    edit.title = "Midnight City";
    edit.artist = "M83";
    edit.album = "Hurry Up, We're Dreaming";
    edit.albumArtist = "M83";
    edit.genre = "Electronic";
    edit.comment = "Wave 1C verified";
    edit.track = 1;
    edit.disc = 2;
    edit.year = 2011;
    edit.cover = Edit::CoverMode::Set;
    edit.picture = {minimalPng(), "image/png", 3};

    const WriteResult wr = write(file, edit);
    EXPECT(wr.ok());
    EXPECT(audioPayloadSha256(file) == origHash); // exact byte-for-byte audio payload preserved!

    const ReadResult rr = read(file);
    EXPECT(rr.ok);
    EXPECT(rr.tags.title == "Midnight City");
    EXPECT(rr.tags.artist == "M83");
    EXPECT(rr.tags.album == "Hurry Up, We're Dreaming");
    EXPECT(rr.tags.albumArtist == "M83");
    EXPECT(rr.tags.genre == "Electronic");
    EXPECT(rr.tags.comment == "Wave 1C verified");
    EXPECT(rr.tags.track == 1);
    EXPECT(rr.tags.disc == 2);
    EXPECT(rr.tags.year == 2011);
    EXPECT(rr.tags.cover.has_value() && rr.tags.cover->mime == "image/png");
    EXPECT(rr.tags.cover && rr.tags.cover->data == minimalPng());

    // Batch edit: only change genre + replace cover with JPEG; preserve title/track/artist!
    Edit batch;
    batch.genre = "Synthpop";
    batch.cover = Edit::CoverMode::Set;
    batch.picture = {minimalJpeg(), "image/jpeg", 3};
    EXPECT(write(file, batch).ok());
    EXPECT(audioPayloadSha256(file) == origHash);
    const ReadResult rr2 = read(file);
    EXPECT(rr2.ok && rr2.tags.genre == "Synthpop");
    EXPECT(rr2.tags.title == "Midnight City" && rr2.tags.track == 1 && rr2.tags.artist == "M83");
    EXPECT(rr2.tags.cover.has_value() && rr2.tags.cover->mime == "image/jpeg");

    // Remove cover cleanly while keeping payload identical.
    Edit rm;
    rm.cover = Edit::CoverMode::Remove;
    EXPECT(write(file, rm).ok());
    EXPECT(audioPayloadSha256(file) == origHash);
    const ReadResult rr3 = read(file);
    EXPECT(rr3.ok && !rr3.tags.cover.has_value());
}

void testTagWriterSecurityAndFormats() {
    using namespace ot::audio::tags;
    std::string mime;
    EXPECT(validateCoverImage(minimalPng(), mime) && mime == "image/png");
    EXPECT(validateCoverImage(minimalJpeg(), mime) && mime == "image/jpeg");
    EXPECT(!validateCoverImage({1, 2, 3, 4}, mime));
    EXPECT(!validateCoverImage({}, mime));

    const fs::path dir = makeTempDir(L"tags");
    verifyFormatRoundTrip(dir / L"song.mp3", makeMp3Fixture());
    verifyFormatRoundTrip(dir / L"song.flac", makeFlacFixture());
    verifyFormatRoundTrip(dir / L"song.m4a", makeMp4Fixture());

    // Invalid image must be rejected without touching original file.
    const fs::path mp3 = dir / L"song.mp3";
    const std::string beforeHash = audioPayloadSha256(mp3);
    Edit bad;
    bad.title = "Should Not Apply";
    bad.cover = Edit::CoverMode::Set;
    bad.picture = {{0xDE, 0xAD, 0xBE, 0xEF}, "image/png", 3};
    EXPECT(write(mp3, bad).status == WriteStatus::InvalidImage);
    EXPECT(audioPayloadSha256(mp3) == beforeHash);
    EXPECT(read(mp3).tags.title == "Midnight City");

    std::error_code ec;
    fs::remove_all(dir, ec);
}

} // namespace

int main() {
    testLibriVoxAudiobooks();
    testTagWriterSecurityAndFormats();
    return ottest::report("wave1c_test");
}
