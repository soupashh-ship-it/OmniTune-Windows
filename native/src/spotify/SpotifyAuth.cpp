#include "spotify/SpotifyAuth.h"

#include "core/AppPaths.h"
#include "core/JsonSafe.h"
#include "core/Secret.h"
#include "core/Util.h"
#include "spotify/SpotifyHashRegistry.h"

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>

namespace ot::spotify {
namespace {

constexpr std::string_view kNuanceUrl =
    "https://gist.githubusercontent.com/raw/22ed9c6ba463899e933427f7de1f0eef/nuances.json";
constexpr int kFallbackNuanceVersion = 61;
constexpr std::string_view kFallbackNuanceSecret =
    "GM3TMMJTGYZTQNZVGM4DINJZHA4TGOBYGMZTCMRTGEYDSMJRHE4TEOBUG4YTCMRUGQ4DQOJUGQYTAMRRGA2TCMJSHE3TCMBY";
constexpr std::string_view kWebPlayerUserAgent =
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) "
    "Chrome/131.0.0.0 Safari/537.36";

struct Nuance {
    int version = kFallbackNuanceVersion;
    std::string secret{kFallbackNuanceSecret.data(), kFallbackNuanceSecret.size()};
};

core::HttpResponse sendHttp(const SpotifyAuth::HttpRequester& requester, std::string_view method, std::string_view url,
                            const std::vector<std::pair<std::string, std::string>>& headers,
                            std::string_view body = {}) {
    if (requester) return requester(method, url, headers, body);
    return core::HttpClient::get().request(method, url, headers, body);
}

std::string stringField(const nlohmann::json& document, const char* key) {
    const auto it = document.find(key);
    return it != document.end() && it->is_string() ? it->get<std::string>() : std::string{};
}

Nuance fetchNuance(bool bustCache, const SpotifyAuth::HttpRequester& requester) {
    Nuance best;
    std::string url(kNuanceUrl);
    if (bustCache) url += "?t=" + std::to_string(core::nowUnixMs());
    const auto response = sendHttp(requester, "GET", url, {{"User-Agent", std::string(kWebPlayerUserAgent)}});
    if (!response.ok()) return best;

    const auto document = nlohmann::json::parse(response.body, nullptr, false);
    if (!document.is_array()) return best;
    int highestVersion = -1;
    for (const auto& item : document) {
        if (!item.is_object()) continue;
        const auto version = item.find("v");
        const auto secret = item.find("s");
        if (version == item.end() || !version->is_number_integer() || secret == item.end() || !secret->is_string())
            continue;
        const int candidateVersion = version->get<int>();
        const std::string candidateSecret = secret->get<std::string>();
        if (candidateVersion > highestVersion && !candidateSecret.empty()) {
            highestVersion = candidateVersion;
            best = {candidateVersion, candidateSecret};
        }
    }
    return best;
}

int64_t spotifyServerTime(const SpotifyAuth::HttpRequester& requester) {
    const auto response = sendHttp(requester, "GET", "https://open.spotify.com/api/server-time",
                                   {{"User-Agent", std::string(kWebPlayerUserAgent)},
                                    {"Referer", "https://open.spotify.com/"},
                                    {"App-Platform", "WebPlayer"}});
    if (response.ok()) {
        const auto document = nlohmann::json::parse(response.body, nullptr, false);
        const auto serverTime = document.is_object() ? document.find("serverTime") : document.end();
        if (serverTime != document.end() && serverTime->is_number_integer()) return serverTime->get<int64_t>();
    }
    return core::nowUnixSeconds();
}

TokenMintResult mintTokenInternal(std::string_view cookie, bool allowAnonymous,
                                  const SpotifyAuth::HttpRequester& requester) {
    if (!cookie.empty() &&
        (cookie.size() > 8192 ||
         std::any_of(cookie.begin(), cookie.end(), [](unsigned char c) { return c < 0x20 || c == 0x7f || c == ';'; }))) {
        return {false, {}, 0, true, false, "Spotify returned an invalid session cookie."};
    }
    if (cookie.empty() && !allowAnonymous) {
        return {false, {}, 0, true, false, "Spotify session cookie is empty."};
    }

    const char* reason = allowAnonymous && cookie.empty() ? "init" : "transport";
    for (int attempt = 0; attempt < 2; ++attempt) {
        const Nuance nuance = fetchNuance(attempt > 0, requester);
        const std::string totp = SpotifyAuth::generateTotp(nuance.secret, spotifyServerTime(requester));
        if (totp.empty()) return {false, {}, 0, false, false, "Could not prepare Spotify sign-in validation."};
        const std::string url = std::string("https://open.spotify.com/api/token?reason=") + reason +
                                "&productType=web-player&totp=" + totp + "&totpServer=" + totp +
                                "&totpVer=" + std::to_string(nuance.version);
        std::vector<std::pair<std::string, std::string>> headers{
            {"User-Agent", std::string(kWebPlayerUserAgent)},
            {"Referer", "https://open.spotify.com/"},
            {"App-Platform", "WebPlayer"},
        };
        if (!cookie.empty()) headers.push_back({"Cookie", "sp_dc=" + std::string(cookie) + ";"});

        const auto response = sendHttp(requester, "GET", url, headers);
        if (response.status == 401 || (attempt == 0 && response.status == 400)) continue;
        if (!response.ok()) {
            const bool netErr = response.status == 0;
            const bool refused = response.status == 400 || response.status == 401 || response.status == 403;
            return {false, {}, 0, refused, netErr,
                    netErr ? "Could not reach Spotify to validate this account."
                           : "Spotify rejected the sign-in request (HTTP " + std::to_string(response.status) + ")."};
        }
        const auto document = nlohmann::json::parse(response.body, nullptr, false);
        if (document.is_object()) {
            const bool isAnon = core::jsonBool(document, "isAnonymous", false);
            if (!cookie.empty() && isAnon) {
                if (attempt == 0) continue;
                return {false, {}, 0, true, false, "Spotify did not accept the signed-in session."};
            }
            const auto token = document.find("accessToken");
            if (token != document.end() && token->is_string() && !token->get_ref<const std::string&>().empty()) {
                int64_t expSec = core::nowUnixSeconds() + 3000;
                const auto expMs = document.find("accessTokenExpirationTimestampMs");
                if (expMs != document.end() && expMs->is_number_integer()) expSec = expMs->get<int64_t>() / 1000;
                return {true, token->get<std::string>(), expSec, false, false, {}};
            }
        }
        if (attempt == 1) return {false, {}, 0, false, false, "Spotify returned an invalid sign-in response."};
    }
    return {false, {}, 0, true, false, "Spotify did not accept the signed-in session."};
}

std::optional<AccountInfo> parseProfileViaWebApi(std::string_view token, std::string_view cookie,
                                                 const SpotifyAuth::HttpRequester& requester, std::string& error,
                                                 bool& netErr) {
    const auto response = sendHttp(
        requester, "GET", "https://api.spotify.com/v1/me",
        {{"Authorization", "Bearer " + std::string(token)}, {"User-Agent", std::string(kWebPlayerUserAgent)}});
    if (!response.ok()) {
        netErr = response.status == 0;
        error = netErr ? "Could not reach Spotify profile services."
                       : "Spotify profile validation failed (HTTP " + std::to_string(response.status) + ").";
        return std::nullopt;
    }
    const auto document = nlohmann::json::parse(response.body, nullptr, false);
    if (!document.is_object()) {
        error = "Spotify returned an unreadable profile response.";
        return std::nullopt;
    }
    AccountInfo account;
    account.accountId = stringField(document, "id");
    if (account.accountId.empty()) {
        error = "Spotify returned a profile without an account ID.";
        return std::nullopt;
    }
    account.username = account.accountId;
    account.displayName = stringField(document, "display_name");
    if (account.displayName.empty()) account.displayName = account.accountId;
    account.country = stringField(document, "country");
    account.product = stringField(document, "product");
    account.spDcCookie = std::string(cookie);
    const auto images = document.find("images");
    if (images != document.end() && images->is_array() && !images->empty() && images->front().is_object())
        account.avatarUrl = stringField(*images->begin(), "url");
    return account;
}

std::optional<AccountInfo> parseProfileViaPathfinder(std::string_view token, std::string_view cookie,
                                                     const SpotifyAuth::HttpRequester& requester) {
    const std::string hash = HashRegistry::instance().getHash("profileAttributes");
    if (hash.empty()) return std::nullopt;
    const nlohmann::json reqBody = {
        {"variables", nlohmann::json::object()},
        {"operationName", "profileAttributes"},
        {"extensions", {{"persistedQuery", {{"version", 1}, {"sha256Hash", hash}}}}},
    };
    const auto response = sendHttp(requester, "POST", "https://api-partner.spotify.com/pathfinder/v2/query",
                                   {{"Authorization", "Bearer " + std::string(token)},
                                    {"Content-Type", "application/json"},
                                    {"Accept", "application/json"},
                                    {"User-Agent", std::string(kWebPlayerUserAgent)},
                                    {"App-Platform", "WebPlayer"},
                                    {"Cookie", "sp_dc=" + std::string(cookie) + ";"}},
                                   reqBody.dump());
    if (!response.ok()) return std::nullopt;
    const auto doc = nlohmann::json::parse(response.body, nullptr, false);
    if (!doc.is_object() || !doc.contains("data") || !doc["data"].is_object()) return std::nullopt;
    const auto& data = doc["data"];
    if (!data.contains("me") || !data["me"].is_object() || !data["me"].contains("profile")) return std::nullopt;
    const auto& p = data["me"]["profile"];
    if (!p.is_object()) return std::nullopt;
    std::string username = stringField(p, "username");
    const std::string uri = stringField(p, "uri");
    if (username.empty() && uri.rfind("spotify:user:", 0) == 0) username = uri.substr(13);
    if (username.empty()) return std::nullopt;

    AccountInfo account;
    account.accountId = username;
    account.username = username;
    account.displayName = stringField(p, "name");
    if (account.displayName.empty()) account.displayName = username;
    account.spDcCookie = std::string(cookie);
    if (p.contains("avatar") && p["avatar"].is_object() && p["avatar"].contains("sources") &&
        p["avatar"]["sources"].is_array() && !p["avatar"]["sources"].empty()) {
        account.avatarUrl = stringField(p["avatar"]["sources"].back(), "url");
    }
    return account;
}

std::optional<AccountInfo> readProtectedAccount(const core::fs::path& path) {
    auto plaintext = core::Secret::read(path);
    if (!plaintext) return std::nullopt;
    const auto parsed = nlohmann::json::parse(*plaintext, nullptr, false);
    if (!plaintext->empty()) ::SecureZeroMemory(plaintext->data(), plaintext->size());
    if (!parsed.is_object()) return std::nullopt;
    return SpotifyAuth::fromJson(parsed);
}

AuthResult validateCookie(std::string_view spDcCookie, const SpotifyAuth::HttpRequester& requester) {
    const TokenMintResult token = mintTokenInternal(spDcCookie, false, requester);
    if (!token.ok) return {false, {}, token.error, {}, 0, token.refused, token.networkError};

    std::string profileError;
    bool netErr = false;
    auto account = parseProfileViaWebApi(token.token, spDcCookie, requester, profileError, netErr);
    if (!account) account = parseProfileViaPathfinder(token.token, spDcCookie, requester);
    if (!account) return {false, {}, std::move(profileError), {}, 0, false, netErr};
    return {true, *account, {}, token.token, token.expiresAtUnix, false, false};
}

} // namespace

std::vector<uint8_t> SpotifyAuth::decodeBase32(std::string_view encoded) {
    std::vector<uint8_t> result;
    result.reserve(encoded.size() * 5 / 8 + 1);
    uint32_t buffer = 0;
    int bits = 0;
    for (const unsigned char ch : encoded) {
        const int value = ch >= 'A' && ch <= 'Z' ? ch - 'A'
                          : ch >= 'a' && ch <= 'z' ? ch - 'a'
                          : ch >= '2' && ch <= '7' ? ch - '2' + 26
                                                   : -1;
        if (value < 0) continue;
        buffer = (buffer << 5) | static_cast<uint32_t>(value);
        bits += 5;
        if (bits >= 8) {
            bits -= 8;
            result.push_back(static_cast<uint8_t>((buffer >> bits) & 0xff));
        }
    }
    return result;
}

std::string SpotifyAuth::generateTotp(std::string_view base32Secret, int64_t unixSeconds, int digits,
                                      int periodSeconds) {
    if (digits < 1 || digits > 9 || periodSeconds <= 0 || unixSeconds < 0) return {};
    const std::vector<uint8_t> key = decodeBase32(base32Secret);
    if (key.empty()) return {};

    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hashHandle = nullptr;
    DWORD objectLength = 0;
    DWORD bytesWritten = 0;
    if (::BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA1_ALGORITHM, nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG) < 0)
        return {};
    if (::BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objectLength),
                            sizeof(objectLength), &bytesWritten, 0) < 0 ||
        objectLength == 0) {
        ::BCryptCloseAlgorithmProvider(algorithm, 0);
        return {};
    }
    std::vector<uint8_t> hashObject(objectLength);
    std::array<uint8_t, 8> counter{};
    uint64_t counterValue = static_cast<uint64_t>(unixSeconds / periodSeconds);
    for (int i = 7; i >= 0; --i) {
        counter[static_cast<size_t>(i)] = static_cast<uint8_t>(counterValue & 0xff);
        counterValue >>= 8;
    }
    NTSTATUS status = ::BCryptCreateHash(algorithm, &hashHandle, hashObject.data(), objectLength,
                                         const_cast<PUCHAR>(key.data()), static_cast<ULONG>(key.size()), 0);
    if (status >= 0) status = ::BCryptHashData(hashHandle, counter.data(), static_cast<ULONG>(counter.size()), 0);
    std::array<uint8_t, 20> digest{};
    if (status >= 0) status = ::BCryptFinishHash(hashHandle, digest.data(), static_cast<ULONG>(digest.size()), 0);
    if (hashHandle) ::BCryptDestroyHash(hashHandle);
    ::BCryptCloseAlgorithmProvider(algorithm, 0);
    if (status < 0) return {};

    const size_t offset = digest.back() & 0x0f;
    const uint32_t binary = ((static_cast<uint32_t>(digest[offset]) & 0x7f) << 24) |
                            (static_cast<uint32_t>(digest[offset + 1]) << 16) |
                            (static_cast<uint32_t>(digest[offset + 2]) << 8) | digest[offset + 3];
    uint32_t modulus = 1;
    for (int i = 0; i < digits; ++i) modulus *= 10;
    std::string code = std::to_string(binary % modulus);
    if (code.size() < static_cast<size_t>(digits)) code.insert(0, static_cast<size_t>(digits) - code.size(), '0');
    return code;
}

nlohmann::json SpotifyAuth::toJson(const AccountInfo& account) {
    return {{"accountId", account.accountId},
            {"displayName", account.displayName},
            {"username", account.username},
            {"avatarUrl", account.avatarUrl},
            {"country", account.country},
            {"product", account.product},
            {"spDcCookie", account.spDcCookie}};
}

std::optional<AccountInfo> SpotifyAuth::fromJson(const nlohmann::json& document) {
    if (!document.is_object()) return std::nullopt;
    AccountInfo account;
    account.accountId = stringField(document, "accountId");
    account.displayName = stringField(document, "displayName");
    account.username = stringField(document, "username");
    account.avatarUrl = stringField(document, "avatarUrl");
    account.country = stringField(document, "country");
    account.product = stringField(document, "product");
    account.spDcCookie = stringField(document, "spDcCookie");
    if (account.accountId.empty() || account.spDcCookie.empty()) return std::nullopt;
    return account;
}

TokenMintResult SpotifyAuth::mintToken(std::string_view spDcCookie, const HttpRequester& requester) {
    return mintTokenInternal(spDcCookie, false, requester);
}

TokenMintResult SpotifyAuth::mintAnonymousToken(const HttpRequester& requester) {
    return mintTokenInternal({}, true, requester);
}

bool SpotifyAuth::saveAccount(const AccountInfo& account) {
    if (account.accountId.empty() || account.spDcCookie.empty()) return false;
    std::string serialized = toJson(account).dump(2);
    const bool ok = core::Secret::write(core::AppPaths::get().spotifyAccountFile(core::toWide(account.accountId)), serialized);
    if (!serialized.empty()) ::SecureZeroMemory(serialized.data(), serialized.size());
    return ok;
}

AuthResult SpotifyAuth::authenticate(std::string_view spDcCookie, const HttpRequester& requester) {
    AuthResult validated = validateCookie(spDcCookie, requester);
    if (!validated.ok) return validated;
    if (!saveAccount(validated.account)) return {false, {}, "Could not save the Spotify account securely."};
    return validated;
}

AuthResult SpotifyAuth::validateExistingAccount(const AccountInfo& account, const HttpRequester& requester) {
    if (account.accountId.empty() || account.spDcCookie.empty())
        return {false, {}, "The saved Spotify account is incomplete."};

    AuthResult validated = validateCookie(account.spDcCookie, requester);
    if (!validated.ok) return validated;
    if (validated.account.accountId != account.accountId) {
        return {false, {}, "The saved Spotify session belongs to a different Spotify account.", {}, 0, true, false};
    }
    return validated;
}

std::optional<AccountInfo> SpotifyAuth::loadAccount(std::string_view accountId) {
    if (accountId.empty()) return std::nullopt;
    const auto account = readProtectedAccount(core::AppPaths::get().spotifyAccountFile(core::toWide(accountId)));
    if (!account || account->accountId != accountId) return std::nullopt;
    return account;
}

std::vector<AccountInfo> SpotifyAuth::loadAccounts() {
    std::vector<AccountInfo> accounts;
    const auto addAccount = [&accounts](AccountInfo account) {
        if (std::none_of(accounts.begin(), accounts.end(), [&](const auto& existing) {
                return existing.accountId == account.accountId;
            })) {
            accounts.push_back(std::move(account));
        }
    };

    const auto& paths = core::AppPaths::get();
    std::error_code ec;
    if (!std::filesystem::exists(paths.accounts, ec)) return accounts;
    for (std::filesystem::directory_iterator it(paths.accounts, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_directory(ec)) continue;
        if (auto account = readProtectedAccount(it->path() / L"spotify.dat")) addAccount(std::move(*account));
    }
    ec.clear();
    for (std::filesystem::directory_iterator it(paths.accounts, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec) || it->path().extension() != L".spdat") continue;
        auto account = readProtectedAccount(it->path());
        if (!account) continue;
        const auto modernPath = paths.spotifyAccountFile(core::toWide(account->accountId));
        std::string serialized = toJson(*account).dump(2);
        const bool ok = core::Secret::write(modernPath, serialized);
        if (!serialized.empty()) ::SecureZeroMemory(serialized.data(), serialized.size());
        if (ok) addAccount(std::move(*account));
    }
    std::sort(accounts.begin(), accounts.end(), [](const auto& a, const auto& b) { return a.accountId < b.accountId; });
    return accounts;
}

} // namespace ot::spotify
