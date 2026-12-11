#include "spotify/SpotifyAuth.h"
#include "TestHarness.h"

#include <string>

namespace {

std::string bytesAsString(const std::vector<uint8_t>& bytes) {
    return std::string(bytes.begin(), bytes.end());
}

void testBase32AndTotpContract() {
    EXPECT_EQ(bytesAsString(ot::spotify::SpotifyAuth::decodeBase32("JBSWY3DPEHPK3PXP")), std::string("Hello!\xde\xad\xbe\xef"));
    EXPECT_EQ(ot::spotify::SpotifyAuth::generateTotp("GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ", 59), std::string("287082"));
    EXPECT(ot::spotify::SpotifyAuth::generateTotp("!", 59).empty());
}

void testV021AccountDocumentShape() {
    const nlohmann::json fixture = {{"accountId", "s0m3id"}, {"displayName", "Artist Fan"},
                                    {"username", "s0m3id"}, {"avatarUrl", "https://i.scdn.co/image/abc"},
                                    {"country", "IN"}, {"product", "premium"}, {"spDcCookie", "opaque-cookie"}};
    const auto parsed = ot::spotify::SpotifyAuth::fromJson(fixture);
    EXPECT(parsed.has_value());
    if (parsed) {
        EXPECT_EQ(parsed->accountId, std::string("s0m3id"));
        EXPECT_EQ(parsed->displayName, std::string("Artist Fan"));
        EXPECT_EQ(parsed->spDcCookie, std::string("opaque-cookie"));
        EXPECT_EQ(ot::spotify::SpotifyAuth::toJson(*parsed), fixture);
    }
    EXPECT(!ot::spotify::SpotifyAuth::fromJson({{"accountId", "no-cookie"}}).has_value());
}

void testSavedAccountMustBeCompleteBeforeValidation() {
    const auto result = ot::spotify::SpotifyAuth::validateExistingAccount({});
    EXPECT(!result.ok);
    EXPECT_EQ(result.error, std::string("The saved Spotify account is incomplete."));
}

} // namespace

int main() {
    testBase32AndTotpContract();
    testV021AccountDocumentShape();
    testSavedAccountMustBeCompleteBeforeValidation();
    return ottest::report("spotify_auth_test");
}
