#include "lyrics/LyricsLrc.h"
#include "TestHarness.h"

#include <string>

namespace {

void testLrcParsingAndRoundTrip() {
    const std::string input = "\xEF\xBB\xBF[ti:夜明けの歌]\r\n[ar:Artist]\r\n[offset:+50]\r\n"
        "[00:01.20][00:03.50]\xE5\xA4\x9C\xE3\x81\xAB\xE9\xA7\x86\xE3\x81\x91\xE3\x82\x8B\r\n"
        "[00:02.300]\xE5\x85\x89\xE3\x81\xAE\xE4\xB8\xAD\xE3\x81\xB8\r\n";
    auto document = ot::lyrics::parseLrc(input);
    EXPECT(document.has_value());
    if (!document) return;
    EXPECT_EQ(document->offsetMs, static_cast<int64_t>(50));
    EXPECT_EQ(document->metadataLines.size(), static_cast<std::size_t>(2));
    EXPECT_EQ(document->lines.size(), static_cast<std::size_t>(3));
    EXPECT_EQ(document->lines[0].timestampMs.value_or(-1), static_cast<int64_t>(1'250));
    EXPECT_EQ(document->lines[0].text, std::wstring(L"\u591c\u306b\u99c6\u3051\u308b"));
    EXPECT_EQ(document->lines[1].timestampMs.value_or(-1), static_cast<int64_t>(2'350));
    EXPECT_EQ(document->lines[1].text, std::wstring(L"\u5149\u306e\u4e2d\u3078"));
    EXPECT_EQ(document->lines[2].timestampMs.value_or(-1), static_cast<int64_t>(3'550));

    const std::string output = ot::lyrics::serializeLrc(*document, document->lines);
    EXPECT(output.find("[ti:") != std::string::npos);
    EXPECT(output.find("[ar:Artist]") != std::string::npos);
    EXPECT(output.find("[offset:+50]") != std::string::npos);
    auto roundTrip = ot::lyrics::parseLrc(output);
    EXPECT(roundTrip.has_value());
    if (roundTrip) {
        EXPECT_EQ(roundTrip->lines.size(), document->lines.size());
        for (std::size_t i = 0; i < document->lines.size() && i < roundTrip->lines.size(); ++i) {
            EXPECT_EQ(roundTrip->lines[i].timestampMs, document->lines[i].timestampMs);
            EXPECT_EQ(roundTrip->lines[i].text, document->lines[i].text);
        }
    }

    auto millisecondEdit = document->lines;
    millisecondEdit[0].timestampMs = 1'251;
    auto exactRoundTrip = ot::lyrics::parseLrc(ot::lyrics::serializeLrc(*document, millisecondEdit));
    EXPECT(exactRoundTrip.has_value());
    EXPECT(exactRoundTrip && exactRoundTrip->lines[0].timestampMs.value_or(-1) == 1'251);
}

void testLongMinutesAndMalformedUtf8() {
    const auto document = ot::lyrics::parseLrc("[120:00.00]Long intro\n[99:99.00]invalid timestamp\n");
    EXPECT(document.has_value());
    if (document) {
        EXPECT_EQ(document->lines.size(), static_cast<std::size_t>(1));
        EXPECT_EQ(document->lines[0].timestampMs.value_or(-1), static_cast<int64_t>(7'200'000));
        EXPECT_EQ(document->metadataLines.size(), static_cast<std::size_t>(1));
    }
    const std::string invalidUtf8{"\xC3\x28", 2};
    EXPECT(!ot::lyrics::parseLrc(invalidUtf8).has_value());
}

} // namespace

int main() {
    testLrcParsingAndRoundTrip();
    testLongMinutesAndMalformedUtf8();
    return ottest::report("lyrics_lrc_test");
}
