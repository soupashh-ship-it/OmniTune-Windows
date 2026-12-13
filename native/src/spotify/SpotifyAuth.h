#pragma once

#include "core/Http.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ot::spotify {

struct AccountInfo {
    std::string accountId;
    std::string displayName;
    std::string username;
    std::string avatarUrl;
    std::string country;
    std::string product;
    std::string spDcCookie;
};

struct TokenMintResult {
    bool ok = false;
    std::string token;
    int64_t expiresAtUnix = 0;
    bool refused = false;
    bool networkError = false;
    std::string error;
};

struct AuthResult {
    bool ok = false;
    AccountInfo account;
    std::string error;
    std::string accessToken;
    int64_t tokenExpiresAtUnix = 0;
    bool refused = false;
    bool networkError = false;
};

class SpotifyAuth {
public:
    using HttpRequester = std::function<core::HttpResponse(
        std::string_view method, std::string_view url,
        const std::vector<std::pair<std::string, std::string>>& headers, std::string_view body)>;

    // These helpers are also used by the offline test to pin the v0.2.1 Web Player TOTP contract.
    static std::vector<uint8_t> decodeBase32(std::string_view encoded);
    static std::string generateTotp(std::string_view base32Secret, int64_t unixSeconds, int digits = 6,
                                    int periodSeconds = 30);
    static nlohmann::json toJson(const AccountInfo& account);
    static std::optional<AccountInfo> fromJson(const nlohmann::json& document);

    // Mints a Web Player access token (authenticated when `spDcCookie` is non-empty, anonymous when omitted).
    static TokenMintResult mintToken(std::string_view spDcCookie, const HttpRequester& requester = {});
    static TokenMintResult mintAnonymousToken(const HttpRequester& requester = {});

    // Validates the candidate cookie with Spotify before storing it in the v0.2.1 DPAPI account file.
    static AuthResult authenticate(std::string_view spDcCookie, const HttpRequester& requester = {});
    // Revalidates a saved account without changing persisted or active-account state.
    static AuthResult validateExistingAccount(const AccountInfo& account, const HttpRequester& requester = {});
    static std::vector<AccountInfo> loadAccounts();
    static std::optional<AccountInfo> loadAccount(std::string_view accountId);
    static bool saveAccount(const AccountInfo& account);
};

} // namespace ot::spotify
