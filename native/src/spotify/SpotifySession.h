// Safe Spotify session manager: holds active credentials & API client and ensures verified sp_dc switching.
#pragma once

#include "spotify/SpotifyApi.h"
#include "spotify/SpotifyAuth.h"

#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace ot::spotify {

enum class SessionState { Disconnected, Connecting, Connected, Expired };

class SpotifySession {
public:
    using AccountLoader = std::function<std::optional<AccountInfo>(std::string_view accountId)>;
    using AccountValidator = std::function<AuthResult(const AccountInfo& candidate)>;
    using AccountPersister = std::function<bool(const AccountInfo& account)>;

    SpotifySession();
    ~SpotifySession();

    SessionState state() const;
    bool hasActiveAccount() const;
    std::string activeAccountId() const;
    std::optional<AccountInfo> activeAccount() const;
    std::string accessToken() const;

    // Direct API client wired to refresh expired tokens automatically from the active sp_dc.
    SpotifyApi& api() { return _api; }
    const SpotifyApi& api() const { return _api; }

    // Installs an already-validated session (e.g., initial login or startup restore).
    void applyValidatedAccount(const AccountInfo& account, std::string accessToken, int64_t expiresAtUnix);
    void clearSession();

    // Safely switches to `accountId`: loads & verifies candidate `sp_dc` (cookie + matching account identity)
    // BEFORE modifying active account, active token, or persisting updated DPAPI account data.
    // On any validation failure or identity mismatch, active state remains untouched.
    AuthResult switchTo(std::string_view accountId, const AccountLoader& loader = {},
                        const AccountValidator& validator = {}, const AccountPersister& persister = {});

    // Ensures a valid bearer token for the active account, minting/refreshing via `sp_dc` when expired.
    // When `staleToken` is non-empty during a forced 401 refresh, skips re-minting if another thread already refreshed it.
    std::string validAccessToken(bool forceRefresh = false, const SpotifyAuth::HttpRequester& requester = {},
                                 std::string_view staleToken = {});
    std::string anonymousAccessToken(bool forceRefresh = false, const SpotifyAuth::HttpRequester& requester = {});

private:
    mutable std::mutex _mutex;
    std::mutex _tokenMutex;
    SessionState _state = SessionState::Disconnected;
    std::optional<AccountInfo> _activeAccount;
    std::string _accessToken;
    int64_t _tokenExpiresAtUnix = 0;
    std::string _anonToken;
    int64_t _anonExpiresAtUnix = 0;
    SpotifyApi _api;
};

} // namespace ot::spotify
