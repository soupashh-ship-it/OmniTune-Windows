using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Net;
using System.Net.Http;
using System.Net.Http.Headers;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;
using System.Threading;
using System.Threading.Tasks;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Core.Storage;

namespace OmniTune.Services.Spotify;

public sealed class SpotifyAccountInfo
{
    public string AccountId { get; set; } = "";
    public string DisplayName { get; set; } = "";
    public string Username { get; set; } = "";
    public string AvatarUrl { get; set; } = "";
    public string Country { get; set; } = "";
    public string Product { get; set; } = "";
    public string SpDcCookie { get; set; } = "";
}

public sealed class SpotifyFriendActivity
{
    public string UserUri { get; set; } = "";
    public string UserName { get; set; } = "";
    public string ImageUrl { get; set; } = "";
    public Track Track { get; set; } = new();
    public string ContextUri { get; set; } = "";
    public string ContextName { get; set; } = "";
    public long TimestampMs { get; set; }
}

public sealed class SpotifyEnhancedItem
{
    public string Uri { get; set; } = "";
    public string Uid { get; set; } = "";
    public bool Recommended { get; set; }
    public int Slot { get; set; }
}

public sealed class SpotifySearchResults
{
    public List<Track> Tracks { get; set; } = [];
    public List<Album> Albums { get; set; } = [];
    public List<Artist> Artists { get; set; } = [];
    public List<Playlist> Playlists { get; set; } = [];
    public List<PodcastShow> Shows { get; set; } = [];
    public string TopResultUri { get; set; } = "";
    public int NextOffset { get; set; } = -1;
}

public sealed class SpotifyLibrarySnapshot
{
    public List<Playlist> Playlists { get; set; } = [];
    public SpotifyPlaylistTree PlaylistTree { get; set; } = new();
    public List<Album> Albums { get; set; } = [];
    public List<Artist> Artists { get; set; } = [];
    public List<PodcastShow> Shows { get; set; } = [];
    public HashSet<string> LikedIds { get; set; } = new(StringComparer.Ordinal);
    public bool Loaded { get; set; }
}

public enum SpotifySessionState { Disconnected, Connecting, Connected, Expired }

public sealed class SpotifySessionService
{
    private const string NuanceGistUrl = "https://gist.githubusercontent.com/raw/22ed9c6ba463899e933427f7de1f0eef/nuances.json";
    private const int FallbackNuanceVersion = 61;
    private const string FallbackNuanceBase32 = "GM3TMMJTGYZTQNZVGM4DINJZHA4TGOBYGMZTCMRTGEYDSMJRHE4TEOBUG4YTCMRUGQ4DQOJUGQYTAMRRGA2TCMJSHE3TCMBY";

    private string _accessToken = "";
    private long _tokenExpiresAtUnix;
    private (int Version, string Base32Secret)? _cachedNuance;
    private readonly SemaphoreSlim _tokenLock = new(1, 1);

    public SpotifySessionState State { get; private set; } = SpotifySessionState.Disconnected;
    public SpotifyAccountInfo? ActiveAccount { get; private set; }
    public List<SpotifyAccountInfo> Accounts { get; } = [];
    public SpotifyLibrarySnapshot Library { get; private set; } = new();
    public bool Offline { get; private set; }
    public event Action? OnSessionChanged;
    public event Action? OnLibraryChanged;

    public SpotifySessionService() => LoadAccounts();

    public void LoadAccounts()
    {
        Accounts.Clear();
        if (!Directory.Exists(AppPaths.AccountsDir)) return;
        foreach (var file in Directory.GetFiles(AppPaths.AccountsDir, "*.spdat"))
        {
            var json = SafeStorage.ReadProtected(file);
            if (string.IsNullOrEmpty(json)) continue;
            try
            {
                var acc = JsonSerializer.Deserialize<SpotifyAccountInfo>(json, SafeStorage.JsonOpts);
                if (acc != null && !string.IsNullOrEmpty(acc.SpDcCookie)) Accounts.Add(acc);
            }
            catch { }
        }
        var activeId = AppSettings.Current.ActiveSpotifyAccountId;
        ActiveAccount = Accounts.FirstOrDefault(a => a.AccountId == activeId) ?? Accounts.FirstOrDefault();
        if (ActiveAccount != null)
            _ = RestoreAndLoadAsync();
    }

    private async Task RestoreAndLoadAsync()
    {
        if (await RefreshTokenAsync())
            await ReloadLibraryAsync();
    }

    public async Task<bool> ConnectWithSpDcAsync(string spDcCookie)
    {
        State = SpotifySessionState.Connecting;
        Offline = false;
        OnSessionChanged?.Invoke();

        var tempAcc = new SpotifyAccountInfo { SpDcCookie = spDcCookie };
        var (token, refused, _) = await ExchangeSpDcForTokenAsync(spDcCookie);
        if (string.IsNullOrEmpty(token))
        {
            State = refused ? SpotifySessionState.Expired : SpotifySessionState.Disconnected;
            OnSessionChanged?.Invoke();
            return false;
        }
        _accessToken = token;

        // Fetch profileAttributes via Pathfinder (works with web player tokens; /v1/me fallback included)
        try
        {
            var api = new SpotifyApiClient(this);
            var prof = await api.GetProfileAsync();
            if (prof != null)
            {
                tempAcc.AccountId = prof.Id.StartsWith("spotify:user:", StringComparison.Ordinal) ? prof.Id["spotify:user:".Length..] : prof.Id;
                tempAcc.Username = tempAcc.AccountId;
                tempAcc.DisplayName = string.IsNullOrEmpty(prof.Name) ? tempAcc.AccountId : prof.Name;
                tempAcc.AvatarUrl = prof.Images.LastOrDefault()?.Url ?? "";
            }
        }
        catch { }

        if (string.IsNullOrEmpty(tempAcc.AccountId))
        {
            try
            {
                using var req = new HttpRequestMessage(HttpMethod.Get, "https://api.spotify.com/v1/me");
                req.Headers.Authorization = new AuthenticationHeaderValue("Bearer", _accessToken);
                using var resp = await HttpHelper.Client.SendAsync(req);
                if (resp.IsSuccessStatusCode)
                {
                    using var doc = JsonDocument.Parse(await resp.Content.ReadAsStringAsync());
                    var r = doc.RootElement;
                    tempAcc.AccountId = r.TryGetProperty("id", out var id) ? (id.GetString() ?? "user") : "user";
                    tempAcc.Username = tempAcc.AccountId;
                    tempAcc.DisplayName = r.TryGetProperty("display_name", out var dn) ? (dn.GetString() ?? tempAcc.AccountId) : tempAcc.AccountId;
                    tempAcc.Country = r.TryGetProperty("country", out var ct) ? (ct.GetString() ?? "") : "";
                    tempAcc.Product = r.TryGetProperty("product", out var pr) ? (pr.GetString() ?? "free") : "free";
                    if (r.TryGetProperty("images", out var imgs) && imgs.GetArrayLength() > 0)
                        tempAcc.AvatarUrl = imgs[0].GetProperty("url").GetString() ?? "";
                }
            }
            catch { tempAcc.AccountId = "spotify_user"; tempAcc.DisplayName = "Spotify User"; }
        }

        if (string.IsNullOrEmpty(tempAcc.AccountId)) { tempAcc.AccountId = "spotify_user"; tempAcc.DisplayName = "Spotify User"; }

        Accounts.RemoveAll(a => a.AccountId == tempAcc.AccountId);
        Accounts.Add(tempAcc);
        ActiveAccount = tempAcc;
        Library = new SpotifyLibrarySnapshot();
        AppSettings.Current.ActiveSpotifyAccountId = tempAcc.AccountId;
        AppSettings.Current.MarkDirty();

        var path = Path.Combine(AppPaths.AccountsDir, $"{tempAcc.AccountId}.spdat");
        SafeStorage.WriteProtected(path, JsonSerializer.Serialize(tempAcc, SafeStorage.JsonOpts));

        State = SpotifySessionState.Connected;
        OnSessionChanged?.Invoke();
        _ = ReloadLibraryAsync();
        return true;
    }

    public async Task<string?> GetValidAccessTokenAsync(bool forceRefresh = false)
    {
        if (ActiveAccount == null) return null;
        if (!forceRefresh && !string.IsNullOrEmpty(_accessToken) && DateTimeOffset.UtcNow.ToUnixTimeSeconds() < _tokenExpiresAtUnix - 30)
            return _accessToken;
        return await RefreshTokenAsync() ? _accessToken : null;
    }

    public async Task<bool> RefreshTokenAsync()
    {
        if (ActiveAccount == null || string.IsNullOrEmpty(ActiveAccount.SpDcCookie))
        {
            State = SpotifySessionState.Disconnected;
            OnSessionChanged?.Invoke();
            return false;
        }
        await _tokenLock.WaitAsync();
        try
        {
            var (tok, refused, networkErr) = await ExchangeSpDcForTokenAsync(ActiveAccount.SpDcCookie);
            if (string.IsNullOrEmpty(tok))
            {
                Offline = networkErr;
                State = refused ? SpotifySessionState.Expired : (State == SpotifySessionState.Connected ? SpotifySessionState.Connected : SpotifySessionState.Disconnected);
                OnSessionChanged?.Invoke();
                return false;
            }
            _accessToken = tok;
            Offline = false;
            State = SpotifySessionState.Connected;
            OnSessionChanged?.Invoke();
            return true;
        }
        finally { _tokenLock.Release(); }
    }

    public async Task ReloadLibraryAsync(CancellationToken ct = default)
    {
        if (State != SpotifySessionState.Connected) return;
        try
        {
            var api = new SpotifyApiClient(this);
            var snap = await api.LoadFullSnapshotAsync(ct);
            Library = snap;
            OnLibraryChanged?.Invoke();
        }
        catch (Exception ex) { AppLogger.Warn("SpotifySession", $"Library load failed: {ex.Message}"); }
    }

    public void MarkLiked(string trackUri, bool liked)
    {
        if (liked) Library.LikedIds.Add(trackUri);
        else Library.LikedIds.Remove(trackUri);
        OnLibraryChanged?.Invoke();
    }

    public bool IsSavedAlbum(string albumUri) => Library.Albums.Any(a => a.Id == albumUri);
    public bool IsFollowingArtist(string artistUri) => Library.Artists.Any(a => a.Id == artistUri);

    public void SwitchAccount(string accountId)
    {
        var acc = Accounts.FirstOrDefault(a => a.AccountId == accountId);
        if (acc == null) return;
        ActiveAccount = acc;
        _accessToken = "";
        _tokenExpiresAtUnix = 0;
        Library = new SpotifyLibrarySnapshot();
        AppSettings.Current.ActiveSpotifyAccountId = acc.AccountId;
        AppSettings.Current.MarkDirty();
        _ = RestoreAndLoadAsync();
    }

    public void LogoutActive()
    {
        if (ActiveAccount == null) return;
        var path = Path.Combine(AppPaths.AccountsDir, $"{ActiveAccount.AccountId}.spdat");
        if (File.Exists(path)) File.Delete(path);
        Accounts.Remove(ActiveAccount);
        ActiveAccount = Accounts.FirstOrDefault();
        _accessToken = "";
        Library = new SpotifyLibrarySnapshot();
        AppSettings.Current.ActiveSpotifyAccountId = ActiveAccount?.AccountId ?? "";
        AppSettings.Current.MarkDirty();
        State = ActiveAccount == null ? SpotifySessionState.Disconnected : SpotifySessionState.Connecting;
        OnSessionChanged?.Invoke();
        OnLibraryChanged?.Invoke();
        if (ActiveAccount != null) _ = RestoreAndLoadAsync();
    }

    private async Task<(int Version, string Base32Secret)> FetchNuanceAsync(bool bustCache)
    {
        if (!bustCache && _cachedNuance.HasValue) return _cachedNuance.Value;
        var best = (Version: FallbackNuanceVersion, Base32Secret: FallbackNuanceBase32);
        try
        {
            var url = bustCache ? $"{NuanceGistUrl}?t={DateTimeOffset.UtcNow.ToUnixTimeMilliseconds()}" : NuanceGistUrl;
            using var req = new HttpRequestMessage(HttpMethod.Get, url);
            req.Headers.TryAddWithoutValidation("User-Agent", SpotifyHashRegistry.UserAgent);
            using var resp = await HttpHelper.NeutralClient.SendAsync(req);
            if (resp.IsSuccessStatusCode)
            {
                using var doc = JsonDocument.Parse(await resp.Content.ReadAsStringAsync());
                if (doc.RootElement.ValueKind == JsonValueKind.Array)
                {
                    int topV = -1;
                    foreach (var el in doc.RootElement.EnumerateArray())
                    {
                        int v = el.TryGetProperty("v", out var vp) && vp.ValueKind == JsonValueKind.Number ? vp.GetInt32() : -1;
                        var s = el.TryGetProperty("s", out var sp) ? (sp.GetString() ?? "") : "";
                        if (v > topV && !string.IsNullOrEmpty(s))
                        {
                            topV = v;
                            best = (v, s);
                        }
                    }
                }
            }
        }
        catch { }
        _cachedNuance = best;
        return best;
    }

    private static async Task<long> FetchServerTimeSecondsAsync()
    {
        try
        {
            using var req = new HttpRequestMessage(HttpMethod.Get, "https://open.spotify.com/api/server-time");
            req.Headers.TryAddWithoutValidation("User-Agent", SpotifyHashRegistry.UserAgent);
            req.Headers.TryAddWithoutValidation("Referer", "https://open.spotify.com/");
            req.Headers.TryAddWithoutValidation("App-Platform", "WebPlayer");
            using var resp = await HttpHelper.NeutralClient.SendAsync(req);
            if (resp.IsSuccessStatusCode)
            {
                using var doc = JsonDocument.Parse(await resp.Content.ReadAsStringAsync());
                if (doc.RootElement.TryGetProperty("serverTime", out var st) && st.ValueKind == JsonValueKind.Number)
                    return st.GetInt64();
            }
        }
        catch { }
        return DateTimeOffset.UtcNow.ToUnixTimeSeconds();
    }

    private async Task<(string? Token, bool Refused, bool NetworkError)> ExchangeSpDcForTokenAsync(string spDc)
    {
        for (int attempt = 0; attempt < 2; attempt++)
        {
            try
            {
                var nuance = await FetchNuanceAsync(bustCache: attempt > 0);
                var serverSec = await FetchServerTimeSecondsAsync();
                var totp = GenerateTotp(nuance.Base32Secret, serverSec);
                var url = $"https://open.spotify.com/api/token?reason=transport&productType=web-player&totp={totp}&totpServer={totp}&totpVer={nuance.Version}";

                using var req = new HttpRequestMessage(HttpMethod.Get, url);
                req.Headers.TryAddWithoutValidation("Cookie", $"sp_dc={spDc};");
                req.Headers.TryAddWithoutValidation("User-Agent", SpotifyHashRegistry.UserAgent);
                req.Headers.TryAddWithoutValidation("Referer", "https://open.spotify.com/");
                req.Headers.TryAddWithoutValidation("App-Platform", "WebPlayer");
                using var resp = await HttpHelper.NeutralClient.SendAsync(req);

                if (resp.StatusCode == HttpStatusCode.Unauthorized)
                {
                    if (attempt == 0) continue;
                    return (null, true, false);
                }
                if (!resp.IsSuccessStatusCode)
                {
                    if (attempt == 0 && resp.StatusCode == HttpStatusCode.BadRequest) continue;
                    return (null, false, (int)resp.StatusCode >= 500 || resp.StatusCode == HttpStatusCode.RequestTimeout);
                }

                using var doc = JsonDocument.Parse(await resp.Content.ReadAsStringAsync());
                var root = doc.RootElement;
                bool isAnon = root.TryGetProperty("isAnonymous", out var an) && an.ValueKind == JsonValueKind.True;
                if (isAnon)
                {
                    if (attempt == 0) continue;
                    return (null, true, false);
                }
                if (root.TryGetProperty("accessToken", out var tok))
                {
                    if (root.TryGetProperty("accessTokenExpirationTimestampMs", out var exp) && exp.ValueKind == JsonValueKind.Number)
                        _tokenExpiresAtUnix = exp.GetInt64() / 1000;
                    else
                        _tokenExpiresAtUnix = DateTimeOffset.UtcNow.ToUnixTimeSeconds() + 3000;
                    return (tok.GetString(), false, false);
                }
            }
            catch (Exception ex)
            {
                AppLogger.Warn("SpotifyAuth", $"Token exchange attempt {attempt + 1} failed: {ex.Message}");
                if (attempt == 1) return (null, false, true);
            }
        }
        return (null, false, false);
    }

    public static byte[] DecodeBase32(string s)
    {
        var outBytes = new List<byte>(s.Length * 5 / 8 + 1);
        int buffer = 0, bits = 0;
        foreach (char c in s)
        {
            int v = c is >= 'A' and <= 'Z' ? c - 'A'
                : c is >= 'a' and <= 'z' ? c - 'a'
                : c is >= '2' and <= '7' ? c - '2' + 26 : -1;
            if (v < 0) continue;
            buffer = (buffer << 5) | v;
            bits += 5;
            if (bits >= 8)
            {
                bits -= 8;
                outBytes.Add((byte)((buffer >> bits) & 0xFF));
            }
        }
        return [.. outBytes];
    }

    public static string GenerateTotp(string base32Secret, long unixSeconds, int digits = 6, int period = 30)
    {
        var key = DecodeBase32(base32Secret);
        var counterBytes = BitConverter.GetBytes(unixSeconds / period);
        if (BitConverter.IsLittleEndian) Array.Reverse(counterBytes);
        using var hmac = new HMACSHA1(key);
        var hash = hmac.ComputeHash(counterBytes);
        int offset = hash[^1] & 0x0F;
        int binary = ((hash[offset] & 0x7F) << 24) | ((hash[offset + 1] & 0xFF) << 16) |
                     ((hash[offset + 2] & 0xFF) << 8) | (hash[offset + 3] & 0xFF);
        int mod = 1;
        for (int i = 0; i < digits; i++) mod *= 10;
        return (binary % mod).ToString($"D{digits}");
    }
}

public sealed class SpotifyApiClient(SpotifySessionService session)
{
    public const string LikedSongsUri = "spotify:collection:tracks";
    public const string LikedSongsMirrorUri = "spotify:playlist:37i9dQZF1F5p3rmiWPIYgZ";
    private const string PathfinderUrl = "https://api-partner.spotify.com/pathfinder/v2/query";
    private const string SpClientHost = "https://spclient.wg.spotify.com";

    // ---- Low-level Pathfinder GraphQL + spclient transports --------------------------------------------------

    public async Task<JsonDocument?> QueryGraphQlAsync(
        string operationName, object variables, CancellationToken ct = default, string? acceptLanguage = null)
    {
        var tok = await session.GetValidAccessTokenAsync();
        if (string.IsNullOrEmpty(tok)) return null;
        var spDc = session.ActiveAccount?.SpDcCookie ?? "";

        var hash = SpotifyHashRegistry.Instance.GetHash(operationName);
        if (string.IsNullOrEmpty(hash)) return null;

        bool healed = false, renewed = false;
        while (true)
        {
            var payload = JsonSerializer.Serialize(new
            {
                variables,
                operationName,
                extensions = new { persistedQuery = new { version = 1, sha256Hash = hash } }
            });

            using var req = new HttpRequestMessage(HttpMethod.Post, PathfinderUrl)
            {
                Content = new StringContent(payload, Encoding.UTF8, "application/json")
            };
            req.Headers.Authorization = new AuthenticationHeaderValue("Bearer", tok);
            req.Headers.TryAddWithoutValidation("User-Agent", SpotifyHashRegistry.UserAgent);
            req.Headers.TryAddWithoutValidation("App-Platform", "WebPlayer");
            req.Headers.TryAddWithoutValidation("Accept", "application/json");
            if (!string.IsNullOrEmpty(spDc)) req.Headers.TryAddWithoutValidation("Cookie", $"sp_dc={spDc};");
            if (!string.IsNullOrEmpty(acceptLanguage)) req.Headers.TryAddWithoutValidation("Accept-Language", acceptLanguage);

            using var resp = await HttpHelper.NeutralClient.SendAsync(req, ct);
            if (resp.StatusCode == HttpStatusCode.Unauthorized && !renewed)
            {
                renewed = true;
                var fresh = await session.GetValidAccessTokenAsync(forceRefresh: true);
                if (!string.IsNullOrEmpty(fresh) && fresh != tok) { tok = fresh; continue; }
            }

            var body = await resp.Content.ReadAsStringAsync(ct);
            if (resp.IsSuccessStatusCode)
            {
                var doc = JsonDocument.Parse(body);
                if (!doc.RootElement.TryGetProperty("errors", out var errs) || errs.GetArrayLength() == 0)
                {
                    if (doc.RootElement.TryGetProperty("data", out _)) return doc;
                }
                doc.Dispose();
            }

            if ((int)resp.StatusCode == 412 || body.Contains("PersistedQueryNotFound", StringComparison.OrdinalIgnoreCase) ||
                body.Contains("hash", StringComparison.OrdinalIgnoreCase))
            {
                if (!healed)
                {
                    healed = true;
                    var freshHash = await SpotifyHashRegistry.Instance.HealAsync(operationName, hash, ct);
                    if (!string.IsNullOrEmpty(freshHash) && freshHash != hash) { hash = freshHash; continue; }
                }
            }
            AppLogger.Warn("SpotifyGql", $"{operationName} HTTP {(int)resp.StatusCode}");
            return null;
        }
    }

    private async Task<JsonDocument?> SpClientAsync(
        HttpMethod method, string url, object? bodyObj = null, CancellationToken ct = default)
    {
        var tok = await session.GetValidAccessTokenAsync();
        if (string.IsNullOrEmpty(tok)) return null;
        var spDc = session.ActiveAccount?.SpDcCookie ?? "";

        for (int attempt = 0; attempt < 2; attempt++)
        {
            using var req = new HttpRequestMessage(method, url);
            req.Headers.Authorization = new AuthenticationHeaderValue("Bearer", tok);
            req.Headers.TryAddWithoutValidation("User-Agent", SpotifyHashRegistry.UserAgent);
            req.Headers.TryAddWithoutValidation("App-Platform", "WebPlayer");
            req.Headers.TryAddWithoutValidation("Origin", "https://open.spotify.com");
            req.Headers.TryAddWithoutValidation("Referer", "https://open.spotify.com/");
            req.Headers.TryAddWithoutValidation("Accept", "application/json");
            if (!string.IsNullOrEmpty(spDc)) req.Headers.TryAddWithoutValidation("Cookie", $"sp_dc={spDc};");
            if (bodyObj != null)
                req.Content = new StringContent(JsonSerializer.Serialize(bodyObj), Encoding.UTF8, "application/json");

            using var resp = await HttpHelper.NeutralClient.SendAsync(req, ct);
            if (resp.StatusCode == HttpStatusCode.Unauthorized && attempt == 0)
            {
                var fresh = await session.GetValidAccessTokenAsync(forceRefresh: true);
                if (!string.IsNullOrEmpty(fresh)) { tok = fresh; continue; }
            }
            if (!resp.IsSuccessStatusCode) return null;
            var txt = await resp.Content.ReadAsStringAsync(ct);
            return string.IsNullOrWhiteSpace(txt) ? null : JsonDocument.Parse(txt);
        }
        return null;
    }

    // ---- Profile & Full Library Snapshot ---------------------------------------------------------------------

    public async Task<Profile?> GetProfileAsync(CancellationToken ct = default)
    {
        using var doc = await QueryGraphQlAsync("profileAttributes", new { }, ct);
        if (doc == null) return null;
        if (!doc.RootElement.GetProperty("data").TryGetProperty("me", out var me) ||
            !me.TryGetProperty("profile", out var p)) return null;

        var prof = new Profile
        {
            Id = Str(p, "uri"),
            Name = Str(p, "name"),
            Images = p.TryGetProperty("avatar", out var av) ? ImagesFrom(av, "sources") : []
        };
        if (string.IsNullOrEmpty(prof.Name)) prof.Name = Str(p, "username");
        return prof;
    }

    public async Task<SpotifyLibrarySnapshot> LoadFullSnapshotAsync(CancellationToken ct = default)
    {
        var snap = new SpotifyLibrarySnapshot();
        var user = session.ActiveAccount?.AccountId ?? "";
        var playlistsTask = GetUserPlaylistsWithTreeAsync(user, ct);
        var albumsTask = GetSavedAlbumsAsync(ct);
        var artistsTask = GetFollowedArtistsAsync(ct);
        var likedTask = GetLikedSongsAsync(ct);
        await Task.WhenAll(playlistsTask, albumsTask, artistsTask, likedTask);

        snap.Playlists = playlistsTask.Result.Playlists;
        snap.PlaylistTree = playlistsTask.Result.Tree;
        snap.Albums = albumsTask.Result;
        snap.Artists = artistsTask.Result;
        foreach (var t in likedTask.Result) snap.LikedIds.Add(t.Id);
        snap.Loaded = true;
        return snap;
    }

    public async Task<(List<Playlist> Playlists, SpotifyPlaylistTree Tree)> GetUserPlaylistsWithTreeAsync(
        string username, CancellationToken ct = default)
    {
        var list = new List<Playlist>();
        var seen = new HashSet<string>(StringComparer.Ordinal);
        var tree = new SpotifyPlaylistTree();

        for (int offset = 0, page = 0; page < 15; page++)
        {
            using var doc = await QueryGraphQlAsync("libraryV3", LibraryVars("Playlists", offset, flatten: true), ct);
            if (doc == null) break;
            if (!doc.RootElement.GetProperty("data").TryGetProperty("me", out var me) ||
                !me.TryGetProperty("libraryV3", out var lib) ||
                !lib.TryGetProperty("items", out var items)) break;

            int rawCount = items.GetArrayLength();
            if (rawCount == 0) break;

            foreach (var entry in items.EnumerateArray())
            {
                if (!entry.TryGetProperty("item", out var wrap) || !wrap.TryGetProperty("data", out var d)) continue;
                var tn = Str(wrap, "__typename");
                if (tn.Contains("PseudoPlaylist", StringComparison.Ordinal) || Str(d, "__typename") == "PseudoPlaylist")
                {
                    var pid = Str(d, "uri");
                    if (pid == LikedSongsUri && seen.Add(pid))
                    {
                        list.Add(new Playlist
                        {
                            Id = pid,
                            Name = "Liked Songs",
                            TotalTracks = Int(d, "count"),
                            Images = d.TryGetProperty("image", out var im) ? ImagesFrom(im, "sources") : [],
                            OwnerId = username,
                            CountKnown = true
                        });
                    }
                    continue;
                }
                if (Str(d, "__typename") != "Playlist") continue;
                var pl = ParsePlaylistObj(d, username);
                pl.CountKnown = false;
                if (!string.IsNullOrEmpty(pl.Id) && seen.Add(pl.Id)) list.Add(pl);
            }
            offset += rawCount;
            if (offset >= Int(lib, "totalCount")) break;
        }

        // Enrich folder tree & exact playlist track counts from rootlist
        if (!string.IsNullOrEmpty(username))
        {
            try
            {
                var rlUrl = $"{SpClientHost}/playlist/v2/user/{Uri.EscapeDataString(username)}/rootlist?decorate=revision%2Clength%2Cattributes%2Ctimestamp%2Cowner%2Ccapabilities&bustCache={DateTimeOffset.UtcNow.ToUnixTimeMilliseconds()}";
                using var rlDoc = await SpClientAsync(HttpMethod.Get, rlUrl, null, ct);
                if (rlDoc != null)
                {
                    tree = SpotifyPlaylistTreeBuilder.ParseRootlist(rlDoc.RootElement);
                    if (rlDoc.RootElement.TryGetProperty("contents", out var c) &&
                        c.TryGetProperty("items", out var rItems) &&
                        c.TryGetProperty("metaItems", out var rMetas))
                    {
                        var lengths = new Dictionary<string, int>(StringComparer.Ordinal);
                        var rowIdx = new List<int>();
                        for (int i = 0; i < rItems.GetArrayLength(); i++)
                            if (rMetas.GetArrayLength() == rItems.GetArrayLength() || Str(rItems[i], "uri").StartsWith("spotify:playlist:", StringComparison.Ordinal))
                                rowIdx.Add(i);
                        if (rowIdx.Count == rMetas.GetArrayLength())
                        {
                            for (int k = 0; k < rowIdx.Count; k++)
                            {
                                var uri = Str(rItems[rowIdx[k]], "uri");
                                if (uri.StartsWith("spotify:playlist:", StringComparison.Ordinal))
                                    lengths[uri] = Int(rMetas[k], "length");
                            }
                        }
                        foreach (var p in list)
                        {
                            if (lengths.TryGetValue(p.Id, out int len)) { p.TotalTracks = len; p.CountKnown = true; }
                        }
                    }
                }
            }
            catch { }
        }
        return (list, tree);
    }

    public async Task<List<Playlist>> GetUserPlaylistsAsync(CancellationToken ct = default)
    {
        var user = session.ActiveAccount?.AccountId ?? "";
        return (await GetUserPlaylistsWithTreeAsync(user, ct)).Playlists;
    }

    public async Task<List<Track>> GetLikedSongsAsync(CancellationToken ct = default)
    {
        var list = new List<Track>();
        for (int offset = 0, page = 0; page < 20; page++)
        {
            using var doc = await QueryGraphQlAsync("fetchLibraryTracks", new { offset, limit = 50, order = (string?)null }, ct);
            if (doc == null) break;
            if (!doc.RootElement.GetProperty("data").TryGetProperty("me", out var me) ||
                !me.TryGetProperty("library", out var lib) ||
                !lib.TryGetProperty("tracks", out var tracks) ||
                !tracks.TryGetProperty("items", out var items)) break;

            int raw = items.GetArrayLength();
            if (raw == 0) break;
            foreach (var it in items.EnumerateArray())
            {
                if (!it.TryGetProperty("track", out var tw) || !tw.TryGetProperty("data", out var d)) continue;
                var t = ParseTrackObj(d);
                if (string.IsNullOrEmpty(t.Id)) t.Id = Str(tw, "_uri");
                if (!string.IsNullOrEmpty(t.Id)) list.Add(t);
            }
            offset += raw;
            if (offset >= Int(tracks, "totalCount")) break;
        }
        return list;
    }

    public async Task<List<Track>> GetPlaylistTracksAsync(string playlistUri, CancellationToken ct = default)
    {
        if (playlistUri == LikedSongsUri) return await GetLikedSongsAsync(ct);

        var list = new List<Track>();
        for (int offset = 0, page = 0; page < 15; page++)
        {
            using var doc = await QueryGraphQlAsync("fetchPlaylist",
                new { uri = ToUri("playlist", playlistUri), offset, limit = 100, enableWatchFeedEntrypoint = false }, ct);
            if (doc == null) break;
            if (!doc.RootElement.GetProperty("data").TryGetProperty("playlistV2", out var pv2) ||
                !pv2.TryGetProperty("content", out var content) ||
                !content.TryGetProperty("items", out var items)) break;

            int raw = items.GetArrayLength();
            if (raw == 0) break;
            foreach (var it in items.EnumerateArray())
            {
                if (!it.TryGetProperty("itemV2", out var iv2) || !iv2.TryGetProperty("data", out var d)) continue;
                if (Str(d, "__typename") != "Track") continue;
                var t = ParseTrackObj(d);
                t.Uid = Str(it, "uid");
                list.Add(t);
            }
            offset += raw;
            if (offset >= Int(content, "totalCount")) break;
        }
        return list;
    }

    public async Task<List<Album>> GetSavedAlbumsAsync(CancellationToken ct = default)
    {
        var list = new List<Album>();
        for (int offset = 0, page = 0; page < 10; page++)
        {
            using var doc = await QueryGraphQlAsync("libraryV3", LibraryVars("Albums", offset, false), ct);
            if (doc == null) break;
            if (!doc.RootElement.GetProperty("data").TryGetProperty("me", out var me) ||
                !me.TryGetProperty("libraryV3", out var lib) ||
                !lib.TryGetProperty("items", out var items)) break;

            int raw = items.GetArrayLength();
            if (raw == 0) break;
            foreach (var entry in items.EnumerateArray())
            {
                if (!entry.TryGetProperty("item", out var wrap) || !wrap.TryGetProperty("data", out var d)) continue;
                var al = ParseAlbumObj(d, withTracks: false);
                if (!string.IsNullOrEmpty(al.Id)) list.Add(al);
            }
            offset += raw;
            if (offset >= Int(lib, "totalCount")) break;
        }
        return list;
    }

    public async Task<List<Artist>> GetFollowedArtistsAsync(CancellationToken ct = default)
    {
        var list = new List<Artist>();
        for (int offset = 0, page = 0; page < 10; page++)
        {
            using var doc = await QueryGraphQlAsync("libraryV3", LibraryVars("Artists", offset, false), ct);
            if (doc == null) break;
            if (!doc.RootElement.GetProperty("data").TryGetProperty("me", out var me) ||
                !me.TryGetProperty("libraryV3", out var lib) ||
                !lib.TryGetProperty("items", out var items)) break;

            int raw = items.GetArrayLength();
            if (raw == 0) break;
            foreach (var entry in items.EnumerateArray())
            {
                if (!entry.TryGetProperty("item", out var wrap) || !wrap.TryGetProperty("data", out var d)) continue;
                var ar = ParseArtistObj(d);
                if (!string.IsNullOrEmpty(ar.Id)) list.Add(ar);
            }
            offset += raw;
            if (offset >= Int(lib, "totalCount")) break;
        }
        return list;
    }

    // ---- Catalog: Album, Artist Overview, Home, Search, Radio, Credits, Friends, What's New ----------------

    public async Task<Album?> GetAlbumAsync(string albumUri, CancellationToken ct = default)
    {
        using var doc = await QueryGraphQlAsync("getAlbum", new { uri = ToUri("album", albumUri), offset = 0, limit = 50 }, ct);
        if (doc == null) return null;
        if (!doc.RootElement.GetProperty("data").TryGetProperty("albumUnion", out var a)) return null;
        return ParseAlbumObj(a, withTracks: true);
    }

    public async Task<ArtistPageData?> GetArtistAsync(string artistUri, CancellationToken ct = default)
    {
        var uri = ToUri("artist", artistUri);
        using var doc = await QueryGraphQlAsync("queryArtistOverview", new { uri, locale = "", preReleaseV2 = true }, ct);
        if (doc == null) return null;
        if (!doc.RootElement.GetProperty("data").TryGetProperty("artistUnion", out var a)) return null;
        if (Str(a, "__typename") == "NotFound") return null;

        var page = new ArtistPageData();
        var prof = a.TryGetProperty("profile", out var pr) ? pr : default;
        page.Artist.Id = Str(a, "uri");
        if (string.IsNullOrEmpty(page.Artist.Id)) page.Artist.Id = uri;
        page.Artist.Name = Str(prof, "name");
        page.Artist.Bio = prof.ValueKind == JsonValueKind.Object && prof.TryGetProperty("biography", out var bio)
            ? StripHtml(Str(bio, "text")) : "";
        page.Artist.Images = a.TryGetProperty("visuals", out var vis) && vis.TryGetProperty("avatarImage", out var avi)
            ? ImagesFrom(avi, "sources") : [];
        if (a.TryGetProperty("stats", out var st))
        {
            if (st.TryGetProperty("monthlyListeners", out var ml) && ml.ValueKind == JsonValueKind.Number)
            {
                long m = ml.GetInt64();
                page.Artist.MonthlyListeners = m;
                page.Subscribers = $"{m:N0} monthly listeners";
            }
        }

        var owner = new ArtistRef { Id = page.Artist.Id, Name = page.Artist.Name };
        if (a.TryGetProperty("discography", out var disc))
        {
            if (disc.TryGetProperty("topTracks", out var tt) && tt.TryGetProperty("items", out var ttItems))
            {
                foreach (var it in ttItems.EnumerateArray())
                {
                    var d = it.TryGetProperty("track", out var tr) ? tr : (it.TryGetProperty("data", out var dt) ? dt : default);
                    if (d.ValueKind == JsonValueKind.Object)
                    {
                        var track = ParseTrackObj(d);
                        if (!string.IsNullOrEmpty(track.Id)) page.TopTracks.Add(track);
                    }
                }
            }
            ParseDiscographyGroup(disc, "albums", owner, page.Albums);
            ParseDiscographyGroup(disc, "singles", owner, page.Singles);
        }

        if (a.TryGetProperty("relatedContent", out var rel))
        {
            if (rel.TryGetProperty("relatedArtists", out var ra) && ra.TryGetProperty("items", out var raItems))
                foreach (var it in raItems.EnumerateArray())
                {
                    var ar = ParseArtistObj(it);
                    if (!string.IsNullOrEmpty(ar.Id)) page.Similar.Add(ar);
                }
            ParseDiscographyGroup(rel, "appearsOn", owner, page.AppearsOn);
            if (rel.TryGetProperty("featuringV2", out var feat) && feat.TryGetProperty("items", out var fItems))
                foreach (var it in fItems.EnumerateArray())
                {
                    if (it.TryGetProperty("data", out var d))
                    {
                        var pl = ParsePlaylistObj(d, "");
                        if (!string.IsNullOrEmpty(pl.Id))
                            page.FeaturedPlaylists.Add(new CardItem { Kind = CardKind.Playlist, Id = pl.Id, Title = pl.Name, Subtitle = pl.OwnerName, Images = pl.Images });
                    }
                }
        }
        return page;
    }

    public async Task<List<Shelf>> GetHomeAsync(CancellationToken ct = default)
    {
        var tz = TimeZoneInfo.Local.Id;
        var vars = new
        {
            homeEndUserIntegration = "INTEGRATION_WEB_PLAYER",
            timeZone = string.IsNullOrEmpty(tz) ? "UTC" : tz,
            sp_t = "",
            facet = "",
            sectionItemsLimit = 10,
            includeEpisodeContentRatingsV2 = false
        };
        var lang = CultureInfo.CurrentUICulture.Name;
        using var doc = await QueryGraphQlAsync("home", vars, ct, $"{lang},en;q=0.8");
        var shelves = new List<Shelf>();
        if (doc == null) return shelves;

        if (!doc.RootElement.GetProperty("data").TryGetProperty("home", out var h) ||
            !h.TryGetProperty("sectionContainer", out var sc) ||
            !sc.TryGetProperty("sections", out var secs) ||
            !secs.TryGetProperty("items", out var secItems)) return shelves;

        foreach (var sec in secItems.EnumerateArray())
        {
            if (!sec.TryGetProperty("data", out var sd)) continue;
            var title = LabelText(sd, "title");
            if (string.IsNullOrEmpty(title)) continue;
            var shelf = new Shelf { Id = Str(sec, "uri"), Title = title, Label = "SPOTIFY" };
            var seen = new HashSet<string>(StringComparer.Ordinal);
            if (sec.TryGetProperty("sectionItems", out var si) && si.TryGetProperty("items", out var items))
            {
                foreach (var item in items.EnumerateArray())
                {
                    var card = ParseHomeCard(item);
                    if (card != null && seen.Add(card.Id)) shelf.Items.Add(card);
                }
            }
            if (shelf.Items.Count > 0) shelves.Add(shelf);
        }
        return shelves;
    }

    public async Task<SpotifySearchResults> SearchAllAsync(string query, int limit = 15, CancellationToken ct = default)
    {
        var vars = new
        {
            searchTerm = query,
            offset = 0,
            limit,
            numberOfTopResults = 5,
            includeAudiobooks = false,
            includeArtistHasConcertsField = false,
            includePreReleases = false,
            includeLocalConcertsField = false,
            includeAuthors = false
        };
        using var doc = await QueryGraphQlAsync("searchDesktop", vars, ct);
        var res = new SpotifySearchResults();
        if (doc == null || !doc.RootElement.GetProperty("data").TryGetProperty("searchV2", out var s)) return res;

        CollectSearchKind(s, "tracksV2", "Track", res);
        CollectSearchKind(s, "albumsV2", "Album", res);
        CollectSearchKind(s, "artists", "Artist", res);
        CollectSearchKind(s, "playlists", "Playlist", res);
        if (s.TryGetProperty("topResultsV2", out var top) && top.TryGetProperty("itemsV2", out var topItems) && topItems.GetArrayLength() > 0)
        {
            if (topItems[0].TryGetProperty("item", out var it) && it.TryGetProperty("data", out var td))
                res.TopResultUri = Str(td, "uri");
        }
        return res;
    }

    public async Task<SpotifySearchResults> SearchKindAsync(string query, string kind, int offset = 0, int limit = 25, CancellationToken ct = default)
    {
        var (op, jsonKey, typeName) = kind switch
        {
            "songs" => ("searchTracks", "tracksV2", "Track"),
            "albums" => ("searchAlbums", "albumsV2", "Album"),
            "artists" => ("searchArtists", "artists", "Artist"),
            "playlists" => ("searchPlaylists", "playlists", "Playlist"),
            _ => ("searchTracks", "tracksV2", "Track")
        };
        var vars = new
        {
            searchTerm = query,
            offset,
            limit,
            numberOfTopResults = limit,
            includeAudiobooks = true,
            includePreReleases = false,
            includeAlbumPreReleases = false,
            includeAuthors = false,
            includeEpisodeContentRatingsV2 = false
        };
        using var doc = await QueryGraphQlAsync(op, vars, ct);
        var res = new SpotifySearchResults();
        if (doc == null || !doc.RootElement.GetProperty("data").TryGetProperty("searchV2", out var s)) return res;
        CollectSearchKind(s, jsonKey, typeName, res);
        if (s.TryGetProperty(jsonKey, out var pg) && pg.TryGetProperty("pagingInfo", out var pi) &&
            pi.TryGetProperty("nextOffset", out var no) && no.ValueKind == JsonValueKind.Number)
            res.NextOffset = no.GetInt32();
        return res;
    }

    public async Task<List<Track>> GetRadioTracksAsync(string seedUri, CancellationToken ct = default)
    {
        var uri = seedUri.StartsWith("spotify:", StringComparison.Ordinal) ? seedUri : $"spotify:track:{seedUri}";
        using var doc = await SpClientAsync(HttpMethod.Get, $"{SpClientHost}/inspiredby-mix/v2/seed_to_playlist/{uri}?response-format=json", null, ct);
        if (doc == null || !doc.RootElement.TryGetProperty("mediaItems", out var arr)) return [];
        foreach (var item in arr.EnumerateArray())
        {
            var plUri = Str(item, "uri");
            if (plUri.StartsWith("spotify:playlist:", StringComparison.Ordinal))
                return await GetPlaylistTracksAsync(plUri, ct);
        }
        return [];
    }

    public async Task<Track?> GetTrackAsync(string trackUriOrId, CancellationToken ct = default)
    {
        var id = trackUriOrId.Replace("spotify:track:", "", StringComparison.Ordinal);
        var gid = Base62ToGidHex(id);
        if (string.IsNullOrEmpty(gid)) return null;
        using var doc = await SpClientAsync(HttpMethod.Get, $"{SpClientHost}/metadata/4/track/{gid}?market=from_token", null, ct);
        if (doc == null) return null;
        var root = doc.RootElement;
        var t = new Track
        {
            Id = $"spotify:track:{id}",
            Name = Str(root, "name"),
            DurationMs = Int(root, "duration"),
            ExplicitContent = root.TryGetProperty("explicit", out var ex) && ex.ValueKind == JsonValueKind.True,
            TrackNumber = Int(root, "number")
        };
        if (root.TryGetProperty("artist", out var arts) && arts.ValueKind == JsonValueKind.Array)
        {
            foreach (var a in arts.EnumerateArray())
            {
                var agid = Str(a, "gid");
                var aid = GidHexToBase62(agid);
                t.Artists.Add(new ArtistRef { Id = string.IsNullOrEmpty(aid) ? "" : $"spotify:artist:{aid}", Name = Str(a, "name") });
            }
        }
        if (root.TryGetProperty("album", out var al))
        {
            var alGid = Str(al, "gid");
            var alId = GidHexToBase62(alGid);
            t.Album = new AlbumRef { Id = string.IsNullOrEmpty(alId) ? "" : $"spotify:album:{alId}", Name = Str(al, "name") };
            if (al.TryGetProperty("cover_group", out var cg) && cg.TryGetProperty("image", out var imgs))
            {
                foreach (var im in imgs.EnumerateArray())
                {
                    var fid = Str(im, "file_id");
                    if (!string.IsNullOrEmpty(fid))
                        t.Album.Images.Add(new MediaImage { Url = $"https://i.scdn.co/image/{fid}", Width = Int(im, "width"), Height = Int(im, "height") });
                }
            }
        }
        return t;
    }

    public async Task<List<Album>> GetWhatsNewReleasesAsync(int limit = 40, CancellationToken ct = default)
    {
        var vars = new
        {
            offset = 0,
            limit,
            onlyUnPlayedItems = false,
            includedContentTypes = new[] { "ALBUM" },
            includeEpisodeContentRatingsV2 = false
        };
        using var doc = await QueryGraphQlAsync("queryWhatsNewFeed", vars, ct);
        var list = new List<Album>();
        if (doc == null || !doc.RootElement.GetProperty("data").TryGetProperty("whatsNewFeedItems", out var feed) ||
            !feed.TryGetProperty("items", out var items)) return list;

        var seen = new HashSet<string>(StringComparer.Ordinal);
        foreach (var it in items.EnumerateArray())
        {
            if (!it.TryGetProperty("content", out var cont) || !cont.TryGetProperty("data", out var d)) continue;
            var tn = Str(d, "__typename");
            if (tn != "Album" && Str(cont, "__typename") != "AlbumResponseWrapper") continue;
            var al = ParseAlbumObj(d, withTracks: false);
            if (!string.IsNullOrEmpty(al.Id) && seen.Add(al.Id)) list.Add(al);
        }
        return list;
    }

    public async Task<List<SpotifyFriendActivity>> GetFriendActivityAsync(CancellationToken ct = default)
    {
        using var doc = await SpClientAsync(HttpMethod.Get, "https://guc-spclient.spotify.com/presence-view/v1/buddylist", null, ct)
            ?? await SpClientAsync(HttpMethod.Get, $"{SpClientHost}/presence-view/v1/buddylist", null, ct);
        var outList = new List<SpotifyFriendActivity>();
        if (doc == null || !doc.RootElement.TryGetProperty("friends", out var arr)) return outList;

        foreach (var f in arr.EnumerateArray())
        {
            if (!f.TryGetProperty("user", out var u) || !f.TryGetProperty("track", out var tr)) continue;
            var fa = new SpotifyFriendActivity
            {
                UserUri = Str(u, "uri"),
                UserName = Str(u, "name"),
                ImageUrl = Https(Str(u, "imageUrl")),
                TimestampMs = f.TryGetProperty("timestamp", out var ts) && ts.ValueKind == JsonValueKind.Number ? ts.GetInt64() : 0,
                Track = new Track
                {
                    Id = Str(tr, "uri"),
                    Name = Str(tr, "name"),
                    Artists = tr.TryGetProperty("artist", out var ar) ? [new ArtistRef { Id = Str(ar, "uri"), Name = Str(ar, "name") }] : [],
                    Album = tr.TryGetProperty("album", out var al) ? new AlbumRef
                    {
                        Id = Str(al, "uri"),
                        Name = Str(al, "name"),
                        Images = string.IsNullOrEmpty(Str(tr, "imageUrl")) ? [] : [new MediaImage { Url = Https(Str(tr, "imageUrl")), Width = 640, Height = 640 }]
                    } : new AlbumRef()
                }
            };
            if (tr.TryGetProperty("context", out var ctx))
            {
                var curi = Str(ctx, "uri");
                int idx = curi.IndexOf(":playlist:", StringComparison.Ordinal);
                fa.ContextUri = curi.StartsWith("spotify:user:", StringComparison.Ordinal) && idx > 0
                    ? "spotify:playlist:" + curi[(idx + 10)..] : curi;
                fa.ContextName = Str(ctx, "name");
            }
            if (!string.IsNullOrEmpty(fa.Track.Id)) outList.Add(fa);
        }
        return [.. outList.OrderByDescending(x => x.TimestampMs)];
    }

    public async Task<string?> GetColorLyricsJsonAsync(string trackUriOrId, CancellationToken ct = default)
    {
        var id = trackUriOrId.Replace("spotify:track:", "", StringComparison.Ordinal);
        using var doc = await SpClientAsync(HttpMethod.Get, $"{SpClientHost}/color-lyrics/v2/track/{id}?format=json&vocalRemoval=false&market=from_token", null, ct);
        return doc?.RootElement.GetRawText();
    }

    // ---- Spotify Enhance (Smart Shuffle) ----------------------------------------------------------------------

    public async Task<List<SpotifyEnhancedItem>> GetEnhancedContextAsync(string playlistUri, CancellationToken ct = default)
    {
        var id = playlistUri == LikedSongsUri ? "37i9dQZF1F5p3rmiWPIYgZ" : playlistUri.Replace("spotify:playlist:", "", StringComparison.Ordinal);
        using var doc = await SpClientAsync(HttpMethod.Get, $"{SpClientHost}/context-resolve/v1/spotify:playlist:{id}?spotify-apply-lenses=enhance", null, ct);
        var list = new List<SpotifyEnhancedItem>();
        if (doc == null || !doc.RootElement.TryGetProperty("pages", out var pages)) return list;
        foreach (var pg in pages.EnumerateArray())
        {
            if (!pg.TryGetProperty("tracks", out var tracks)) continue;
            foreach (var tr in tracks.EnumerateArray())
            {
                var uri = Str(tr, "uri");
                if (string.IsNullOrEmpty(uri)) continue;
                var md = tr.TryGetProperty("metadata", out var m) ? m : default;
                list.Add(new SpotifyEnhancedItem
                {
                    Uri = uri,
                    Uid = Str(tr, "uid"),
                    Recommended = Str(md, "provider") == "enhanced_recommendation"
                });
            }
        }
        return list;
    }

    public async Task SendEnhanceSignalAsync(string playlistUri, string identifier, string uid = "", CancellationToken ct = default)
    {
        var id = playlistUri == LikedSongsUri ? "37i9dQZF1F5p3rmiWPIYgZ" : playlistUri.Replace("spotify:playlist:", "", StringComparison.Ordinal);
        var pb = new List<byte> { 0x0A, 7 }; // field 1: "enhance"
        pb.AddRange(Encoding.ASCII.GetBytes("enhance"));
        if (!string.IsNullOrEmpty(uid) && uid.Length % 2 == 0)
        {
            try
            {
                var uidBytes = Convert.FromHexString(uid);
                pb.Add(0x1A);
                pb.Add((byte)uidBytes.Length);
                pb.AddRange(uidBytes);
            }
            catch { }
        }
        var dataB64 = Convert.ToBase64String(pb.ToArray());
        var body = new { emittedSignals = new[] { new { identifier, data = dataB64 } } };
        using var _ = await SpClientAsync(HttpMethod.Post, $"{SpClientHost}/playlist/v2/playlist/{id}/signals?spotify-apply-lenses=enhance", body, ct);
    }

    // ---- Write Mutations (Pathfinder + spclient /playlist/v2) ------------------------------------------------

    public async Task<bool> ToggleSaveTrackAsync(string trackUri, bool save)
    {
        using var doc = await QueryGraphQlAsync(save ? "addToLibrary" : "removeFromLibrary",
            new { libraryItemUris = new[] { ToUri("track", trackUri) } });
        return doc != null;
    }

    public async Task<bool> SetAlbumSavedAsync(string albumUri, bool save)
    {
        using var doc = await QueryGraphQlAsync(save ? "addToLibrary" : "removeFromLibrary",
            new { libraryItemUris = new[] { ToUri("album", albumUri) } });
        return doc != null;
    }

    public async Task<bool> SetArtistFollowedAsync(string artistUri, bool follow)
    {
        using var doc = await QueryGraphQlAsync(follow ? "addToLibrary" : "removeFromLibrary",
            new { libraryItemUris = new[] { ToUri("artist", artistUri) } });
        return doc != null;
    }

    public async Task<bool> AddToPlaylistAsync(string playlistUri, IEnumerable<string> trackUris)
    {
        var vars = new
        {
            playlistUri = ToUri("playlist", playlistUri),
            playlistItemUris = trackUris.Select(u => ToUri("track", u)).ToArray(),
            newPosition = new { moveType = "BOTTOM_OF_PLAYLIST", fromUid = (string?)null }
        };
        using var doc = await QueryGraphQlAsync("addToPlaylist", vars);
        return doc != null;
    }

    public async Task<bool> RemoveFromPlaylistAsync(string playlistUri, IEnumerable<string> uids)
    {
        var clean = uids.Where(u => !string.IsNullOrEmpty(u)).ToArray();
        if (clean.Length == 0) return false;
        using var doc = await QueryGraphQlAsync("removeFromPlaylist", new { playlistUri = ToUri("playlist", playlistUri), uids = clean });
        return doc != null;
    }

    public async Task<string?> CreatePlaylistAsync(string name, string description = "")
    {
        var user = session.ActiveAccount?.AccountId ?? "";
        if (string.IsNullOrEmpty(name) || string.IsNullOrEmpty(user)) return null;
        var createBody = new
        {
            ops = new[]
            {
                new { kind = "UPDATE_LIST_ATTRIBUTES", updateListAttributes = new { newAttributes = new { values = new { name, description } } } }
            }
        };
        using var doc = await SpClientAsync(HttpMethod.Post, $"{SpClientHost}/playlist/v2/playlist", createBody);
        var uri = doc != null ? Str(doc.RootElement, "uri") : "";
        if (string.IsNullOrEmpty(uri)) return null;

        var rlBody = new
        {
            deltas = new[]
            {
                new
                {
                    ops = new[]
                    {
                        new { kind = "ADD", add = new { addFirst = true, items = new[] { new { uri, attributes = new { timestamp = DateTimeOffset.UtcNow.ToUnixTimeMilliseconds().ToString() } } } } }
                    },
                    info = new { source = new { client = "WEBPLAYER" } }
                }
            }
        };
        using var _ = await SpClientAsync(HttpMethod.Post, $"{SpClientHost}/playlist/v2/user/{Uri.EscapeDataString(user)}/rootlist/changes", rlBody);
        return uri;
    }

    // ---- JSON Mapping Helpers --------------------------------------------------------------------------------

    private static object LibraryVars(string filter, int offset, bool flatten) => new
    {
        order = (string?)null,
        textFilter = "",
        features = new[] { "LIKED_SONGS", "YOUR_EPISODES_V2", "PRERELEASES", "PRERELEASES_V2", "EVENTS" },
        filters = new[] { filter },
        limit = 50,
        offset,
        flatten,
        expandedFolders = Array.Empty<string>(),
        folderUri = (string?)null,
        includeFoldersWhenFlattening = true
    };

    private static string ToUri(string kind, string idOrUri) =>
        idOrUri.StartsWith("spotify:", StringComparison.Ordinal) ? idOrUri : $"spotify:{kind}:{idOrUri}";

    private static string Https(string url) => url.StartsWith("http://", StringComparison.Ordinal) ? "https://" + url[7..] : url;

    private static string Str(JsonElement el, string prop) =>
        el.ValueKind == JsonValueKind.Object && el.TryGetProperty(prop, out var v) && v.ValueKind == JsonValueKind.String ? (v.GetString() ?? "") : "";

    private static int Int(JsonElement el, string prop) =>
        el.ValueKind == JsonValueKind.Object && el.TryGetProperty(prop, out var v) && v.ValueKind == JsonValueKind.Number ? v.GetInt32() : 0;

    private static string StripHtml(string html) =>
        string.IsNullOrEmpty(html) ? "" : WebUtility.HtmlDecode(Regex.Replace(html, "<[^>]+>", " ")).Trim();

    private static string LabelText(JsonElement sd, string prop)
    {
        if (!sd.TryGetProperty(prop, out var j)) return "";
        if (j.ValueKind == JsonValueKind.String) return j.GetString() ?? "";
        var s = Str(j, "transformedLabel");
        if (string.IsNullOrEmpty(s)) s = Str(j, "text");
        return s;
    }

    private static List<MediaImage> ImagesFrom(JsonElement parent, string arrayProp)
    {
        var list = new List<MediaImage>();
        if (parent.ValueKind != JsonValueKind.Object || !parent.TryGetProperty(arrayProp, out var arr) || arr.ValueKind != JsonValueKind.Array) return list;
        foreach (var im in arr.EnumerateArray())
        {
            var u = Str(im, "url");
            if (!string.IsNullOrEmpty(u)) list.Add(new MediaImage { Url = u, Width = Int(im, "width"), Height = Int(im, "height") });
        }
        return list;
    }

    private static List<ArtistRef> ArtistsFrom(JsonElement el, string prop)
    {
        var list = new List<ArtistRef>();
        if (!el.TryGetProperty(prop, out var arts)) return list;
        var arr = arts.ValueKind == JsonValueKind.Array ? arts : (arts.TryGetProperty("items", out var it) ? it : default);
        if (arr.ValueKind != JsonValueKind.Array) return list;
        foreach (var a in arr.EnumerateArray())
        {
            var d = a.TryGetProperty("data", out var dt) && dt.ValueKind == JsonValueKind.Object ? dt : a;
            var name = d.TryGetProperty("profile", out var pr) ? Str(pr, "name") : "";
            if (string.IsNullOrEmpty(name)) name = Str(d, "name");
            if (!string.IsNullOrEmpty(name)) list.Add(new ArtistRef { Id = Str(d, "uri"), Name = name });
        }
        return list;
    }

    private static Track ParseTrackObj(JsonElement d, AlbumRef? albumCtx = null)
    {
        int durMs = d.TryGetProperty("trackDuration", out var td) ? Int(td, "totalMilliseconds")
            : (d.TryGetProperty("duration", out var dur) ? Int(dur, "totalMilliseconds") : 0);
        var tr = new Track
        {
            Id = Str(d, "uri"),
            Name = Str(d, "name"),
            DurationMs = durMs,
            TrackNumber = Int(d, "trackNumber"),
            ExplicitContent = d.TryGetProperty("contentRating", out var cr) && Str(cr, "label") == "EXPLICIT",
            Artists = ArtistsFrom(d, "artists")
        };
        if (d.TryGetProperty("albumOfTrack", out var al) && al.ValueKind == JsonValueKind.Object)
        {
            tr.Album = new AlbumRef
            {
                Id = Str(al, "uri"),
                Name = Str(al, "name"),
                Images = al.TryGetProperty("coverArt", out var ca) ? ImagesFrom(ca, "sources") : []
            };
            if (tr.Artists.Count == 0) tr.Artists = ArtistsFrom(al, "artists");
        }
        else if (albumCtx != null) tr.Album = albumCtx;
        return tr;
    }

    private static Playlist ParsePlaylistObj(JsonElement d, string me)
    {
        var imgs = d.TryGetProperty("images", out var im) && im.TryGetProperty("items", out var arr) && arr.GetArrayLength() > 0
            ? ImagesFrom(arr[0], "sources") : [];
        var owData = d.TryGetProperty("ownerV2", out var ow) && ow.TryGetProperty("data", out var od) ? od : default;
        var ownerId = Str(owData, "username");
        if (string.IsNullOrEmpty(ownerId)) ownerId = Str(owData, "id");
        bool canEdit = d.TryGetProperty("currentUserCapabilities", out var cap) && cap.TryGetProperty("canEditItems", out var ce)
            ? ce.ValueKind == JsonValueKind.True : (!string.IsNullOrEmpty(me) && ownerId == me);
        return new Playlist
        {
            Id = Str(d, "uri"),
            Name = Str(d, "name"),
            Description = StripHtml(Str(d, "description")),
            Images = imgs,
            OwnerId = ownerId,
            OwnerName = Str(owData, "name"),
            Owned = !string.IsNullOrEmpty(me) && ownerId == me,
            Editable = Str(d, "format") != "listen-later" && canEdit
        };
    }

    private static Artist ParseArtistObj(JsonElement d) => new()
    {
        Id = Str(d, "uri"),
        Name = d.TryGetProperty("profile", out var pr) && !string.IsNullOrEmpty(Str(pr, "name")) ? Str(pr, "name") : Str(d, "name"),
        Images = d.TryGetProperty("visuals", out var v) && v.TryGetProperty("avatarImage", out var av) ? ImagesFrom(av, "sources") : []
    };

    private static Album ParseAlbumObj(JsonElement a, bool withTracks)
    {
        var date = "";
        if (a.TryGetProperty("date", out var dt))
        {
            var iso = Str(dt, "isoString");
            date = iso.Length >= 10 ? iso[..10] : (dt.TryGetProperty("year", out var yr) && yr.ValueKind == JsonValueKind.Number ? yr.GetInt32().ToString() : "");
        }
        var al = new Album
        {
            Id = Str(a, "uri"),
            Name = Str(a, "name"),
            PrimaryType = Str(a, "type") switch { "SINGLE" => "Single", "EP" => "EP", "COMPILATION" => "Compilation", _ => "Album" },
            Label = Str(a, "label"),
            FirstReleaseDate = date,
            Images = a.TryGetProperty("coverArt", out var ca) ? ImagesFrom(ca, "sources") : [],
            Artists = ArtistsFrom(a, "artists")
        };
        if (withTracks && a.TryGetProperty("tracksV2", out var tv2) && tv2.TryGetProperty("items", out var items))
        {
            var ctx = new AlbumRef { Id = al.Id, Name = al.Name, Images = al.Images };
            foreach (var it in items.EnumerateArray())
            {
                if (!it.TryGetProperty("track", out var tr)) continue;
                var t = ParseTrackObj(tr, ctx);
                if (t.Artists.Count == 0) t.Artists = al.Artists;
                al.Tracks.Add(t);
            }
        }
        al.TotalTracks = al.Tracks.Count > 0 ? al.Tracks.Count : Int(a, "tracks");
        return al;
    }

    private static void ParseDiscographyGroup(JsonElement parent, string key, ArtistRef owner, List<Album> outList)
    {
        if (!parent.TryGetProperty(key, out var group) || !group.TryGetProperty("items", out var items)) return;
        foreach (var it in items.EnumerateArray())
        {
            var d = it.TryGetProperty("releases", out var rels) && rels.TryGetProperty("items", out var rItems) && rItems.GetArrayLength() > 0
                ? rItems[0] : it;
            if (d.ValueKind != JsonValueKind.Object) continue;
            var al = ParseAlbumObj(d, withTracks: false);
            if (!string.IsNullOrEmpty(al.Id) && outList.All(x => x.Id != al.Id))
            {
                if (al.Artists.Count == 0) al.Artists = [owner];
                outList.Add(al);
            }
        }
    }

    private static CardItem? ParseHomeCard(JsonElement item)
    {
        if (!item.TryGetProperty("content", out var content) || !content.TryGetProperty("data", out var d)) return null;
        var uri = Str(item, "uri");
        if (string.IsNullOrEmpty(uri)) uri = Str(content, "uri");
        var tn = Str(d, "__typename");
        if (string.IsNullOrEmpty(tn)) tn = Str(content, "__typename").Replace("ResponseWrapper", "");

        if (uri == LikedSongsUri || uri.EndsWith(":collection", StringComparison.Ordinal))
            return new CardItem { Kind = CardKind.Playlist, Id = LikedSongsUri, Title = "Liked Songs", Subtitle = "Playlist" };
        if (tn == "Playlist")
        {
            var p = ParsePlaylistObj(d, "");
            return new CardItem { Kind = CardKind.Playlist, Id = p.Id.Length > 0 ? p.Id : uri, Title = p.Name, Subtitle = p.Description.Length > 0 ? p.Description : p.OwnerName, Images = p.Images };
        }
        if (tn == "Album")
        {
            var a = ParseAlbumObj(d, false);
            return new CardItem { Kind = CardKind.Album, Id = a.Id.Length > 0 ? a.Id : uri, Title = a.Name, Subtitle = a.ArtistLine, Images = a.Images, Artists = a.Artists };
        }
        if (tn == "Artist")
        {
            var ar = ParseArtistObj(d);
            return new CardItem { Kind = CardKind.Artist, Id = ar.Id.Length > 0 ? ar.Id : uri, Title = ar.Name, Subtitle = "Artist", Images = ar.Images };
        }
        return null;
    }

    private static void CollectSearchKind(JsonElement s, string jsonKey, string typeName, SpotifySearchResults res)
    {
        if (!s.TryGetProperty(jsonKey, out var page) || !page.TryGetProperty("items", out var items)) return;
        foreach (var it in items.EnumerateArray())
        {
            var inner = it.TryGetProperty("item", out var i2) && i2.ValueKind == JsonValueKind.Object ? i2 : it;
            if (!inner.TryGetProperty("data", out var d) || d.ValueKind != JsonValueKind.Object) continue;
            if (Str(d, "__typename") is var tn && !string.IsNullOrEmpty(tn) && tn != typeName) continue;
            if (typeName == "Track") { var t = ParseTrackObj(d); if (!string.IsNullOrEmpty(t.Id)) res.Tracks.Add(t); }
            else if (typeName == "Album") { var al = ParseAlbumObj(d, false); if (!string.IsNullOrEmpty(al.Id)) res.Albums.Add(al); }
            else if (typeName == "Artist") { var ar = ParseArtistObj(d); if (!string.IsNullOrEmpty(ar.Id)) res.Artists.Add(ar); }
            else if (typeName == "Playlist") { var pl = ParsePlaylistObj(d, ""); if (!string.IsNullOrEmpty(pl.Id)) res.Playlists.Add(pl); }
        }
    }

    public static string Base62ToGidHex(string base62)
    {
        const string alphabet = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
        System.Numerics.BigInteger val = 0;
        foreach (char c in base62)
        {
            int idx = alphabet.IndexOf(c);
            if (idx < 0) return "";
            val = val * 62 + idx;
        }
        return val.ToString("x32");
    }

    public static string GidHexToBase62(string hex)
    {
        if (string.IsNullOrEmpty(hex)) return "";
        const string alphabet = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
        if (!System.Numerics.BigInteger.TryParse("0" + hex, NumberStyles.HexNumber, null, out var val)) return "";
        var chars = new char[22];
        for (int i = 21; i >= 0; i--)
        {
            chars[i] = alphabet[(int)(val % 62)];
            val /= 62;
        }
        return new string(chars);
    }
}
