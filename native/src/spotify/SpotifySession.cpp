#include "spotify/SpotifySession.h"

#include "core/Util.h"

namespace ot::spotify {

SpotifySession::SpotifySession() {
    _api.setTokenRenewer([this](const std::string& staleToken) {
        (void)staleToken;
        return validAccessToken(true);
    });
}

SessionState SpotifySession::state() const {
    std::lock_guard lock(_mutex);
    return _state;
}

bool SpotifySession::hasActiveAccount() const {
    std::lock_guard lock(_mutex);
    return _activeAccount.has_value();
}

std::string SpotifySession::activeAccountId() const {
    std::lock_guard lock(_mutex);
    return _activeAccount ? _activeAccount->accountId : std::string{};
}

std::optional<AccountInfo> SpotifySession::activeAccount() const {
    std::lock_guard lock(_mutex);
    return _activeAccount;
}

std::string SpotifySession::accessToken() const {
    std::lock_guard lock(_mutex);
    return _accessToken;
}

void SpotifySession::applyValidatedAccount(const AccountInfo& account, std::string accessToken, int64_t expiresAtUnix) {
    {
        std::lock_guard lock(_mutex);
        _activeAccount = account;
        _accessToken = accessToken;
        _tokenExpiresAtUnix = expiresAtUnix;
        _state = SessionState::Connected;
    }
    _api.setCredentials(std::move(accessToken), account.spDcCookie);
    _api.setUsername(account.username.empty() ? account.accountId : account.username);
}

void SpotifySession::clearSession() {
    {
        std::lock_guard lock(_mutex);
        _activeAccount.reset();
        _accessToken.clear();
        _tokenExpiresAtUnix = 0;
        _state = SessionState::Disconnected;
    }
    _api.clearCredentials();
}

AuthResult SpotifySession::switchTo(std::string_view accountId, const AccountLoader& loader,
                                    const AccountValidator& validator, const AccountPersister& persister) {
    if (accountId.empty()) return {false, {}, "No Spotify account ID was specified."};

    const std::optional<AccountInfo> candidate = loader ? loader(accountId) : SpotifyAuth::loadAccount(accountId);
    if (!candidate) return {false, {}, "That saved Spotify account is no longer available."};
    if (candidate->accountId.empty() || candidate->spDcCookie.empty())
        return {false, {}, "The saved Spotify account is incomplete."};

    // Validate candidate sp_dc BEFORE disturbing any currently active account or token.
    AuthResult result = validator ? validator(*candidate) : SpotifyAuth::validateExistingAccount(*candidate);
    if (!result.ok) return result;
    if (result.account.accountId != candidate->accountId) {
        return {false, {}, "The saved Spotify session belongs to a different Spotify account.", {}, 0, true, false};
    }

    if (persister) {
        persister(result.account);
    } else if (!loader) {
        SpotifyAuth::saveAccount(result.account);
    }

    applyValidatedAccount(result.account, result.accessToken, result.tokenExpiresAtUnix);
    return result;
}

std::string SpotifySession::validAccessToken(bool forceRefresh, const SpotifyAuth::HttpRequester& requester) {
    std::optional<AccountInfo> active;
    {
        std::lock_guard lock(_mutex);
        active = _activeAccount;
        if (!forceRefresh && !_accessToken.empty() && core::nowUnixSeconds() + 30 < _tokenExpiresAtUnix)
            return _accessToken;
    }
    if (!active || active->spDcCookie.empty()) return {};

    std::lock_guard tokenLock(_tokenMutex);
    {
        std::lock_guard lock(_mutex);
        if (!forceRefresh && !_accessToken.empty() && core::nowUnixSeconds() + 30 < _tokenExpiresAtUnix)
            return _accessToken;
        if (!_activeAccount || _activeAccount->accountId != active->accountId) return _accessToken;
    }

    const TokenMintResult minted = SpotifyAuth::mintToken(active->spDcCookie, requester);
    if (!minted.ok) {
        std::lock_guard lock(_mutex);
        if (_activeAccount && _activeAccount->accountId == active->accountId && minted.refused)
            _state = SessionState::Expired;
        return {};
    }

    {
        std::lock_guard lock(_mutex);
        if (_activeAccount && _activeAccount->accountId == active->accountId) {
            _accessToken = minted.token;
            _tokenExpiresAtUnix = minted.expiresAtUnix;
            _state = SessionState::Connected;
            _api.setAccessToken(minted.token);
            return _accessToken;
        }
        return _accessToken;
    }
}

std::string SpotifySession::anonymousAccessToken(bool forceRefresh, const SpotifyAuth::HttpRequester& requester) {
    std::lock_guard tokenLock(_tokenMutex);
    if (!forceRefresh && !_anonToken.empty() && core::nowUnixSeconds() + 30 < _anonExpiresAtUnix)
        return _anonToken;

    const TokenMintResult minted = SpotifyAuth::mintAnonymousToken(requester);
    if (!minted.ok) return {};
    _anonToken = minted.token;
    _anonExpiresAtUnix = minted.expiresAtUnix;
    return _anonToken;
}

} // namespace ot::spotify
