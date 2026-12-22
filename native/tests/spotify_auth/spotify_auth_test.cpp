#include "spotify/SpotifyAuth.h"
#include "spotify/SpotifySession.h"
#include "TestHarness.h"

#include <chrono>
#include <string>
#include <vector>

namespace {

std::string bytesAsString(const std::vector<uint8_t>& bytes) {
    return std::string(bytes.begin(), bytes.end());
}

void testBase32AndTotpContract() {
    EXPECT_EQ(bytesAsString(ot::spotify::SpotifyAuth::decodeBase32("JBSWY3DPEHPK3PXP")),
              std::string("Hello!\xde\xad\xbe\xef"));
    EXPECT_EQ(ot::spotify::SpotifyAuth::generateTotp("GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ", 59), std::string("287082"));
    EXPECT(ot::spotify::SpotifyAuth::generateTotp("!", 59).empty());
}

void testV021AccountDocumentShape() {
    const nlohmann::json fixture = {{"accountId", "s0m3id"},
                                    {"displayName", "Artist Fan"},
                                    {"username", "s0m3id"},
                                    {"avatarUrl", "https://i.scdn.co/image/abc"},
                                    {"country", "IN"},
                                    {"product", "premium"},
                                    {"spDcCookie", "opaque-cookie"}};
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

void testTokenMintAndPathfinderProfileFallback() {
    using namespace ot::spotify;
    const auto futureExpMs = (std::chrono::duration_cast<std::chrono::seconds>(
                                  std::chrono::system_clock::now().time_since_epoch())
                                  .count() +
                              1800) *
                             1000;

    const auto mockRequester = [&](std::string_view method, std::string_view url,
                                   const std::vector<std::pair<std::string, std::string>>& headers,
                                   std::string_view) -> ot::core::HttpResponse {
        ot::core::HttpResponse r;
        if (url.find("nuances.json") != std::string_view::npos) {
            r.status = 200;
            r.body = R"([{"v":62,"s":"JBSWY3DPEHPK3PXP"}])";
            return r;
        }
        if (url.find("api/server-time") != std::string_view::npos) {
            r.status = 200;
            r.body = R"({"serverTime":1700000000})";
            return r;
        }
        if (url.find("api/token") != std::string_view::npos) {
            EXPECT(url.find("totpVer=62") != std::string_view::npos);
            bool hasCookie = false;
            for (const auto& [k, v] : headers) {
                if (k == "Cookie" && v.find("sp_dc=valid-spdc") != std::string::npos) hasCookie = true;
            }
            if (!hasCookie && url.find("reason=init") == std::string_view::npos) {
                r.status = 200;
                r.body = R"({"isAnonymous":true,"accessToken":"anon"})";
                return r;
            }
            r.status = 200;
            r.body = "{\"isAnonymous\":" + std::string(hasCookie ? "false" : "true") +
                     ",\"accessToken\":\"" + std::string(hasCookie ? "bearer-user-1" : "bearer-anon") +
                     "\",\"accessTokenExpirationTimestampMs\":" + std::to_string(futureExpMs) + "}";
            return r;
        }
        if (url.find("/v1/me") != std::string_view::npos) {
            r.status = 429;   // simulate /v1/me throttled -> Pathfinder profileAttributes fallback must run
            return r;
        }
        if (method == "POST" && url.find("pathfinder/v2/query") != std::string_view::npos) {
            r.status = 200;
            r.body =
                R"({"data":{"me":{"profile":{"uri":"spotify:user:alice","username":"alice","name":"Alice L","avatar":{"sources":[{"url":"https://i.scdn.co/alice.jpg"}]}}}}})";
            return r;
        }
        r.status = 404;
        return r;
    };

    const TokenMintResult anon = SpotifyAuth::mintAnonymousToken(mockRequester);
    EXPECT(anon.ok);
    EXPECT_EQ(anon.token, std::string("bearer-anon"));

    AccountInfo candidate;
    candidate.accountId = "alice";
    candidate.spDcCookie = "valid-spdc";
    const AuthResult okAuth = SpotifyAuth::validateExistingAccount(candidate, mockRequester);
    EXPECT(okAuth.ok);
    EXPECT_EQ(okAuth.accessToken, std::string("bearer-user-1"));
    EXPECT_EQ(okAuth.account.displayName, std::string("Alice L"));

    AccountInfo wrongUser;
    wrongUser.accountId = "bob";
    wrongUser.spDcCookie = "valid-spdc";
    const AuthResult mismatch = SpotifyAuth::validateExistingAccount(wrongUser, mockRequester);
    EXPECT(!mismatch.ok);
    EXPECT(mismatch.refused);

    AccountInfo badCookie;
    badCookie.accountId = "alice";
    badCookie.spDcCookie = "expired-cookie";
    const AuthResult refused = SpotifyAuth::validateExistingAccount(badCookie, mockRequester);
    EXPECT(!refused.ok);
    EXPECT(refused.refused);
}

void testSafeSpDcAccountSwitchingPreservesActiveOnFailure() {
    using namespace ot::spotify;
    SpotifySession session;
    const AccountInfo alice{"alice", "Alice", "alice", "", "US", "premium", "spdc-alice"};
    const AccountInfo bob{"bob", "Bob", "bob", "", "GB", "free", "spdc-bob-expired"};
    const AccountInfo carol{"carol", "Carol", "carol", "", "CA", "premium", "spdc-carol-ok"};

    session.applyValidatedAccount(alice, "tok-alice", 9'999'999'999LL);
    EXPECT_EQ(session.activeAccountId(), std::string("alice"));
    EXPECT_EQ(session.accessToken(), std::string("tok-alice"));

    const auto loader = [&](std::string_view id) -> std::optional<AccountInfo> {
        if (id == "bob") return bob;
        if (id == "carol") return carol;
        return std::nullopt;
    };
    bool persisted = false;
    const auto persister = [&](const AccountInfo&) {
        persisted = true;
        return true;
    };

    // Candidate whose sp_dc fails validation leaves active account ("alice") & token intact.
    const AuthResult failedSwitch = session.switchTo(
        "bob", loader,
        [](const AccountInfo&) {
            return AuthResult{false, {}, "Expired cookie", {}, 0, true, false};
        },
        persister);
    EXPECT(!failedSwitch.ok);
    EXPECT(!persisted);
    EXPECT_EQ(session.activeAccountId(), std::string("alice"));
    EXPECT_EQ(session.accessToken(), std::string("tok-alice"));
    EXPECT_EQ(session.api().username(), std::string("alice"));

    // Identity mismatch is also rejected without touching active account.
    const AuthResult mismatchSwitch = session.switchTo(
        "bob", loader,
        [](const AccountInfo&) {
            AccountInfo impostor{"mallory", "Mallory", "mallory", "", "", "", "x"};
            return AuthResult{true, impostor, {}, "tok-m", 9'999'999'999LL};
        },
        persister);
    EXPECT(!mismatchSwitch.ok);
    EXPECT(!persisted);
    EXPECT_EQ(session.activeAccountId(), std::string("alice"));

    // Verified sp_dc switches atomically to Carol.
    const AuthResult goodSwitch = session.switchTo(
        "carol", loader,
        [](const AccountInfo& c) {
            AccountInfo updated = c;
            updated.displayName = "Carol Verified";
            return AuthResult{true, updated, {}, "tok-carol", 9'999'999'999LL};
        },
        persister);
    EXPECT(goodSwitch.ok);
    EXPECT(persisted);
    EXPECT_EQ(session.activeAccountId(), std::string("carol"));
    EXPECT_EQ(session.accessToken(), std::string("tok-carol"));
    EXPECT_EQ(session.api().username(), std::string("carol"));
    EXPECT(session.activeAccount().has_value());
    if (session.activeAccount()) EXPECT_EQ(session.activeAccount()->displayName, std::string("Carol Verified"));

    // Batch G1 (P1-24): forced 401 refresh with staleToken skips re-minting if already refreshed.
    int mintCalls = 0;
    const std::string dedup = session.validAccessToken(
        true,
        [&](std::string_view, std::string_view, const std::vector<std::pair<std::string, std::string>>&,
            std::string_view) -> ot::core::HttpResponse {
            ++mintCalls;
            return {500, {}, {}, {}, "should not be called"};
        },
        "stale-older-token");
    EXPECT_EQ(mintCalls, 0);
    EXPECT_EQ(dedup, std::string("tok-carol"));
}

} // namespace

int main() {
    testBase32AndTotpContract();
    testV021AccountDocumentShape();
    testSavedAccountMustBeCompleteBeforeValidation();
    testTokenMintAndPathfinderProfileFallback();
    testSafeSpDcAccountSwitchingPreservesActiveOnFailure();
    return ottest::report("spotify_auth_test");
}
