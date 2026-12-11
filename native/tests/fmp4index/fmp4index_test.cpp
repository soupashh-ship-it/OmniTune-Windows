// Fmp4Index: sidx parsing, segment lookup and edit-list fixing, over hand-built ISO BMFF boxes.
#include "audio/Fmp4Index.h"
#include "TestHarness.h"

#include <cstdint>
#include <string>
#include <vector>

namespace {

using Bytes = std::vector<uint8_t>;

void put32(Bytes& out, uint32_t value) {
    out.push_back(static_cast<uint8_t>(value >> 24));
    out.push_back(static_cast<uint8_t>(value >> 16));
    out.push_back(static_cast<uint8_t>(value >> 8));
    out.push_back(static_cast<uint8_t>(value));
}

void put64(Bytes& out, uint64_t value) {
    put32(out, static_cast<uint32_t>(value >> 32));
    put32(out, static_cast<uint32_t>(value));
}

Bytes box(const char* type, const Bytes& payload) {
    Bytes out;
    put32(out, static_cast<uint32_t>(8 + payload.size()));
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}

void append(Bytes& out, const Bytes& more) { out.insert(out.end(), more.begin(), more.end()); }

void fullBoxHeader(Bytes& out, uint8_t version, uint32_t flags = 0) {
    out.push_back(version);
    out.push_back(static_cast<uint8_t>(flags >> 16));
    out.push_back(static_cast<uint8_t>(flags >> 8));
    out.push_back(static_cast<uint8_t>(flags));
}

// moov/trak with mdia/mdhd (timescale) and edts/elst (media time in the timescale).
Bytes buildMoov(uint32_t timescale, int32_t mediaTime) {
    Bytes mdhd;
    fullBoxHeader(mdhd, 0);
    put32(mdhd, 0);   // creation
    put32(mdhd, 0);   // modification
    put32(mdhd, timescale);
    put32(mdhd, 1000);   // duration
    put32(mdhd, 0);      // language + pre_defined
    const Bytes mdia = box("mdia", box("mdhd", mdhd));

    Bytes elst;
    fullBoxHeader(elst, 0);
    put32(elst, 1);                                       // entry_count
    put32(elst, 1000);                                    // segment_duration
    put32(elst, static_cast<uint32_t>(mediaTime));        // media_time
    put32(elst, 0x00010000);                              // media_rate 1.0
    const Bytes edts = box("edts", box("elst", elst));

    Bytes trak;
    append(trak, mdia);
    append(trak, edts);
    return box("moov", box("trak", trak));
}

Bytes buildSidx(uint32_t timescale, uint32_t earliest, uint32_t firstOffset, uint32_t refCount,
                const std::vector<std::pair<uint32_t, uint32_t>>& entries) {
    Bytes payload;
    fullBoxHeader(payload, 0);
    put32(payload, 1);            // reference_ID
    put32(payload, timescale);
    put32(payload, earliest);
    put32(payload, firstOffset);
    payload.push_back(0);
    payload.push_back(0);         // reserved
    payload.push_back(static_cast<uint8_t>(refCount >> 8));
    payload.push_back(static_cast<uint8_t>(refCount));
    for (const auto& [size, duration] : entries) {
        put32(payload, size);
        put32(payload, duration);
        put32(payload, 0x90000000);   // sap
    }
    return box("sidx", payload);
}

void testParseSidx() {
    const uint32_t timescale = 1000;
    // media time 40 ticks -> 40 ms = 40,000 us.
    const Bytes moov = buildMoov(timescale, 40);
    const Bytes ftyp = box("ftyp", Bytes{'i', 's', 'o', 'm', 0, 0, 0, 0});
    const Bytes sidx = buildSidx(timescale, /*earliest=*/0, /*firstOffset=*/0, 2, {{100, 500}, {150, 500}});

    Bytes head;
    append(head, ftyp);
    append(head, moov);
    append(head, sidx);
    // Two fragments, at the offsets the sidx points at.
    const Bytes media(250, 0xAA);
    append(head, media);
    const int64_t fileLength = static_cast<int64_t>(head.size());

    const ot::audio::Fmp4Index index = ot::audio::parseFmp4Index(head, fileLength);
    EXPECT(index.valid());
    EXPECT_EQ(index.segments.size(), static_cast<size_t>(2));
    EXPECT(index.init.size() > 0);
    EXPECT_EQ(index.editUs, static_cast<int64_t>(40'000));

    const size_t initEnd = ftyp.size() + moov.size();
    EXPECT_EQ(index.segments[0].offset, static_cast<int64_t>(initEnd + sidx.size()));
    EXPECT_EQ(index.segments[0].size, static_cast<int64_t>(100));
    EXPECT_EQ(index.segments[1].offset, index.segments[0].offset + 100);
    EXPECT_EQ(index.segments[1].size, static_cast<int64_t>(150));
    EXPECT_EQ(index.segments[1].startUs, static_cast<int64_t>(500'000));

    // Lookup: the last segment starting at or before the time; before the first -> 0.
    EXPECT_EQ(index.segmentAt(0), static_cast<size_t>(0));
    EXPECT_EQ(index.segmentAt(499'999), static_cast<size_t>(0));
    EXPECT_EQ(index.segmentAt(500'000), static_cast<size_t>(1));
    EXPECT_EQ(index.segmentAt(9'000'000), static_cast<size_t>(1));

    // The init boxes carry the edts rename (same size, so offsets do not move).
    std::string initText(reinterpret_cast<const char*>(index.init.data()), index.init.size());
    EXPECT(initText.find("edts") == std::string::npos);
    EXPECT(initText.find("free") != std::string::npos);
    EXPECT(initText.find("sidx") == std::string::npos);

    // Malformed / non-fragmented input is rejected, never crashes.
    EXPECT(!ot::audio::parseFmp4Index({}, 0).valid());
    EXPECT(!ot::audio::parseFmp4Index(std::span<const uint8_t>(head.data(), 20), fileLength).valid());
    const Bytes noMoov = box("ftyp", Bytes{'i', 's', 'o', 'm', 0, 0, 0, 0});
    EXPECT(!ot::audio::parseFmp4Index(noMoov, static_cast<int64_t>(noMoov.size())).valid());
}

void testEditFix() {
    // Fragmented: moov carries mvex, and the track has a positive edit list.
    const Bytes mdhd = [] {
        Bytes out;
        fullBoxHeader(out, 0);
        put32(out, 0);
        put32(out, 0);
        put32(out, 48000);
        put32(out, 1000);
        put32(out, 0);
        return box("mdhd", out);
    }();
    Bytes elst;
    fullBoxHeader(elst, 0);
    put32(elst, 1);
    put32(elst, 1024);
    put32(elst, 1024);   // media time 1024 / 48000 s ~ 21333 us
    put32(elst, 0x00010000);
    Bytes trak;
    append(trak, box("mdia", mdhd));
    append(trak, box("edts", box("elst", elst)));
    Bytes moovInner;
    append(moovInner, box("trak", trak));
    append(moovInner, box("mvex", Bytes{0, 0, 0, 0}));
    const Bytes moov = box("moov", moovInner);

    Bytes head;
    append(head, box("ftyp", Bytes{'i', 's', 'o', 'm', 0, 0, 0, 0}));
    append(head, moov);
    const int64_t body = static_cast<int64_t>(head.size());
    append(head, Bytes(64, 0x11));

    const auto fix = ot::audio::freeFragmentedEditList(head);
    EXPECT(fix.has_value());
    if (!fix) return;
    EXPECT_EQ(fix->bodyOffset, body);
    EXPECT(fix->editUs > 21'000 && fix->editUs < 21'500);
    // The init keeps everything up to moov and frees the edit list in place.
    EXPECT_EQ(fix->init.size(), static_cast<size_t>(body));

    // An ordinary (non-fragmented) MP4 with the same edit list has nothing to fix.
    Bytes plainInner;
    append(plainInner, box("trak", trak));
    Bytes plain;
    append(plain, box("ftyp", Bytes{'i', 's', 'o', 'm', 0, 0, 0, 0}));
    append(plain, box("moov", plainInner));
    EXPECT(!ot::audio::freeFragmentedEditList(plain).has_value());
    // No edit list: nothing to fix either.
    Bytes noEdit;
    Bytes noEditInner;
    append(noEditInner, box("trak", box("mdia", mdhd)));
    append(noEditInner, box("mvex", Bytes{0, 0, 0, 0}));
    append(noEdit, box("ftyp", Bytes{'i', 's', 'o', 'm', 0, 0, 0, 0}));
    append(noEdit, box("moov", noEditInner));
    EXPECT(!ot::audio::freeFragmentedEditList(noEdit).has_value());
}

} // namespace

int main() {
    testParseSidx();
    testEditFix();
    return ottest::report("fmp4index_test");
}
