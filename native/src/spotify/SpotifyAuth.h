#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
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

struct AuthResult {
    bool ok = false;
    AccountInfo account;
    std::string error;
};

class SpotifyAuth {
public:
    // These helpers are also used by the offline test to pin the v0.2.1 Web Player TOTP contract.
    static std::vector<uint8_t> decodeBase32(std::string_view encoded);
    static std::string generateTotp(std::string_view base32Secret, int64_t unixSeconds, int digits = 6,
                                    int periodSeconds = 30);
    static nlohmann::json toJson(const AccountInfo& account);
    static std::optional<AccountInfo> fromJson(const nlohmann::json& document);

    // Validates the candidate cookie with Spotify before storing it in the v0.2.1 DPAPI account file.
    static AuthResult authenticate(std::string_view spDcCookie);
    // Revalidates a saved account without changing persisted or active-account state.
    static AuthResult validateExistingAccount(const AccountInfo& account);
    static std::vector<AccountInfo> loadAccounts();
    static std::optional<AccountInfo> loadAccount(std::string_view accountId);
};

} // namespace ot::spotify
