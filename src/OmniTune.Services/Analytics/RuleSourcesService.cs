using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Net;
using System.Net.Http;
using System.Text;
using System.Threading;
using System.Threading.Tasks;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Core.Storage;

namespace OmniTune.Services.Analytics;

public sealed class RuleSourceEntry
{
    public string Id { get; set; } = "";
    public string Kind { get; set; } = ""; // liked | playlist | album
    public string Name { get; set; } = "";
    public int TotalTracks { get; set; } = -1;
    public int CachedCount { get; set; }
    public string SnapshotId { get; set; } = "";
    public string FileHash { get; set; } = "";
    public long SyncedAtUnix { get; set; }
    public long AttemptedAtUnix { get; set; }
    public long BackoffUntilUnix { get; set; }
    public int ConsecutiveFailures { get; set; }
    public string LastError { get; set; } = "";
    public bool Invalidated { get; set; }
}

public sealed class RuleSourcesIndex
{
    public int Version { get; set; } = 1;
    public long LastFullSyncUnix { get; set; }
    public long RateLimitedUntilUnix { get; set; }
    public List<RuleSourceEntry> Entries { get; set; } = [];
}

public sealed class RuleSourcesSyncCallbacks
{
    public Func<CancellationToken, Task<List<Track>?>>? FetchLikedAsync { get; init; }
    public Func<CancellationToken, Task<List<Playlist>?>>? FetchPlaylistsAsync { get; init; }
    public Func<CancellationToken, Task<List<Album>?>>? FetchAlbumsAsync { get; init; }
    public Func<string, CancellationToken, Task<List<Track>?>>? FetchPlaylistTracksAsync { get; init; }
    public Func<string, CancellationToken, Task<List<Track>?>>? FetchAlbumTracksAsync { get; init; }
}

public sealed record RuleSourcesSyncSummary(int Synced, int Skipped, int Failed, bool RateLimited, bool Complete);

public sealed class RuleSourcesRateLimitException(string message = "Spotify rate limit (429)") : Exception(message);

/// <summary>
/// Per-account disk cache and throttled background synchronizer for Spotify rule-list
/// sources (Liked Songs, playlists, and saved albums).
/// Stores index metadata at AppPaths.AccountFile(accountId, "rule-sources.json") and
/// per-source track arrays under AppPaths.RuleSourcesCacheDir\{fnv1a16}.json.
/// </summary>
public sealed class RuleSourcesService
{
    public const int GapMs = 1500;
    public const long LikedMinSec = 300;
    public const long ChangedMinSec = 60;
    public const long OldSec = 6L * 3600;
    public const long AlbumOldSec = 7L * 86400;
    public const long FailWaitSec = 900;
    public const long RateLimitWaitSec = 600;

    public const string LikedSourceId = "liked";
    public const string SpotifyLikedUri = "spotify:collection:tracks";

    private readonly object _lock = new();
    private readonly SemaphoreSlim _syncGate = new(1, 1);
    private RuleSourcesIndex _index = new();
    private int _syncing;

    public string? AccountId { get; private set; }
    public string IndexFilePath => AppPaths.AccountFile(AccountId, "rule-sources.json");
    public bool IsSyncing => Volatile.Read(ref _syncing) != 0;

    public event Action? OnChanged;

    public RuleSourcesService(string? accountId = null)
    {
        Load(accountId);
    }

    public void SwitchAccount(string? accountId)
    {
        Load(accountId);
        OnChanged?.Invoke();
    }

    public void Load(string? accountId = null)
    {
        lock (_lock)
        {
            AccountId = accountId;
            var path = IndexFilePath;
            _index = File.Exists(path)
                ? SafeStorage.ReadJson<RuleSourcesIndex>(path)
                : new RuleSourcesIndex();
            _index.Entries ??= [];
        }
    }

    private void SaveIndexLocked()
    {
        SafeStorage.WriteJson(IndexFilePath, _index);
    }

    public static string Fnv1a16(string key)
    {
        const ulong offsetBasis = 14695981039346656037UL;
        const ulong fnvPrime = 1099511628211UL;
        ulong hash = offsetBasis;
        foreach (byte b in Encoding.UTF8.GetBytes(key))
        {
            hash ^= b;
            hash *= fnvPrime;
        }
        return hash.ToString("x16");
    }

    public string GetCacheFilePath(string sourceId, string? kind = null)
    {
        var normId = NormalizeSourceId(sourceId);
        bool isAlbum = string.Equals(kind, "album", StringComparison.OrdinalIgnoreCase)
                    || normId.StartsWith("spotify:album:", StringComparison.OrdinalIgnoreCase);
        string hashInput = (isAlbum || string.IsNullOrWhiteSpace(AccountId))
            ? normId
            : $"{AccountId}|{normId}";
        string hash = Fnv1a16(hashInput);
        Directory.CreateDirectory(AppPaths.RuleSourcesCacheDir);
        return Path.Combine(AppPaths.RuleSourcesCacheDir, $"{hash}.json");
    }

    public IReadOnlyList<RuleSourceEntry> GetEntries()
    {
        lock (_lock)
            return _index.Entries.Select(CloneEntry).ToList();
    }

    public RuleSourceEntry? GetEntry(string sourceId)
    {
        var norm = NormalizeSourceId(sourceId);
        lock (_lock)
        {
            var e = FindEntryLocked(norm);
            return e != null ? CloneEntry(e) : null;
        }
    }

    public void InvalidateLiked() => InvalidatePlaylist(LikedSourceId);

    public void InvalidatePlaylist(string id)
    {
        if (string.IsNullOrWhiteSpace(id)) return;
        var norm = NormalizeSourceId(id);
        bool changed = false;

        lock (_lock)
        {
            var entry = FindEntryLocked(norm);
            if (entry != null)
            {
                entry.Invalidated = true;
                entry.SyncedAtUnix = 0;
                entry.BackoffUntilUnix = 0;
                changed = true;
            }
            else if (norm == LikedSourceId || norm.StartsWith("spotify:playlist:", StringComparison.OrdinalIgnoreCase))
            {
                _index.Entries.Add(new RuleSourceEntry
                {
                    Id = norm,
                    Kind = norm == LikedSourceId ? "liked" : "playlist",
                    FileHash = Path.GetFileNameWithoutExtension(GetCacheFilePath(norm)),
                    Invalidated = true
                });
                changed = true;
            }
            if (changed) SaveIndexLocked();
        }
        if (changed) OnChanged?.Invoke();
    }

    public List<Track> GetCachedLikedTracks() => GetCachedTracks(LikedSourceId);

    public List<Track> GetCachedPlaylistTracks(string playlistId) =>
        GetCachedTracks(NormalizeSourceId(playlistId));

    public List<Track> GetCachedAlbumTracks(string albumId) =>
        GetCachedTracks(NormalizeSourceId(albumId));

    public List<Track> GetCachedTracks(string sourceId)
    {
        var norm = NormalizeSourceId(sourceId);
        string? filePath = null;
        lock (_lock)
        {
            var entry = FindEntryLocked(norm);
            if (entry != null && !string.IsNullOrEmpty(entry.FileHash))
                filePath = Path.Combine(AppPaths.RuleSourcesCacheDir, $"{entry.FileHash}.json");
        }
        filePath ??= GetCacheFilePath(norm);
        if (!File.Exists(filePath)) return [];
        return SafeStorage.ReadJson<List<Track>>(filePath);
    }

    public List<(string PlaylistId, string Name, List<Track> Tracks)> GetAllCachedPlaylists()
    {
        List<RuleSourceEntry> entries;
        lock (_lock)
            entries = _index.Entries.Where(e => e.Kind == "playlist").Select(CloneEntry).ToList();

        var result = new List<(string, string, List<Track>)>(entries.Count);
        foreach (var e in entries)
        {
            var tracks = ReadCacheByEntry(e);
            if (tracks.Count > 0)
                result.Add((e.Id, e.Name, tracks));
        }
        return result;
    }

    public List<Track> GetAllCachedAlbumTracks()
    {
        List<RuleSourceEntry> entries;
        lock (_lock)
            entries = _index.Entries.Where(e => e.Kind == "album").Select(CloneEntry).ToList();

        var result = new List<Track>();
        foreach (var e in entries)
        {
            var tracks = ReadCacheByEntry(e);
            if (tracks.Count > 0) result.AddRange(tracks);
        }
        return result;
    }

    public bool AreSourcesComplete(IEnumerable<string>? requestedSources = null)
    {
        var req = requestedSources?.ToHashSet(StringComparer.OrdinalIgnoreCase);
        bool wantLiked = req == null || req.Contains("liked");
        bool wantPlaylists = req == null || req.Contains("playlists");
        bool wantAlbums = req == null || req.Contains("albums");

        lock (_lock)
        {
            if (wantLiked)
            {
                var liked = FindEntryLocked(LikedSourceId);
                if (liked == null || liked.SyncedAtUnix == 0 || !CacheExists(liked)) return false;
            }
            if (wantPlaylists)
            {
                var pls = _index.Entries.Where(e => e.Kind == "playlist").ToList();
                if (pls.Any(p => p.SyncedAtUnix == 0 || !CacheExists(p))) return false;
            }
            if (wantAlbums)
            {
                var albs = _index.Entries.Where(e => e.Kind == "album").ToList();
                if (albs.Any(a => a.SyncedAtUnix == 0 || !CacheExists(a))) return false;
            }
        }
        return true;
    }

    public Task<RuleSourcesSyncSummary> SyncMissingAsync(
        Func<CancellationToken, Task<List<Track>?>>? fetchLikedAsync,
        Func<CancellationToken, Task<List<Playlist>?>>? fetchPlaylistsAsync,
        Func<CancellationToken, Task<List<Album>?>>? fetchAlbumsAsync,
        Func<string, CancellationToken, Task<List<Track>?>>? fetchPlaylistTracksAsync,
        Func<string, CancellationToken, Task<List<Track>?>>? fetchAlbumTracksAsync = null,
        bool force = false,
        CancellationToken ct = default)
    {
        return SyncMissingAsync(new RuleSourcesSyncCallbacks
        {
            FetchLikedAsync = fetchLikedAsync,
            FetchPlaylistsAsync = fetchPlaylistsAsync,
            FetchAlbumsAsync = fetchAlbumsAsync,
            FetchPlaylistTracksAsync = fetchPlaylistTracksAsync,
            FetchAlbumTracksAsync = fetchAlbumTracksAsync
        }, force: force, ct: ct);
    }

    public async Task<RuleSourcesSyncSummary> SyncMissingAsync(
        RuleSourcesSyncCallbacks callbacks,
        bool syncLiked = true,
        bool syncPlaylists = true,
        bool syncAlbums = true,
        bool force = false,
        IProgress<(int Done, int Total, string Current)>? progress = null,
        CancellationToken ct = default)
    {
        await _syncGate.WaitAsync(ct).ConfigureAwait(false);
        Interlocked.Exchange(ref _syncing, 1);
        int synced = 0, skipped = 0, failed = 0;
        bool rateLimited = false;
        bool madeNetworkCall = false;

        try
        {
            long now = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
            lock (_lock)
            {
                if (!force && _index.RateLimitedUntilUnix > now)
                {
                    return new RuleSourcesSyncSummary(0, _index.Entries.Count, 0, true, AreSourcesComplete());
                }
            }

            async Task ThrottleGapAsync()
            {
                if (madeNetworkCall)
                    await Task.Delay(GapMs, ct).ConfigureAwait(false);
                madeNetworkCall = true;
            }

            // 1. Discover playlists & expected liked count
            List<Playlist>? discoveredPlaylists = null;
            if (syncPlaylists && callbacks.FetchPlaylistsAsync != null)
            {
                try
                {
                    await ThrottleGapAsync().ConfigureAwait(false);
                    discoveredPlaylists = await callbacks.FetchPlaylistsAsync(ct).ConfigureAwait(false);
                    if (discoveredPlaylists != null)
                        ReconcilePlaylistsCatalog(discoveredPlaylists);
                }
                catch (OperationCanceledException) { throw; }
                catch (Exception ex)
                {
                    if (IsRateLimitException(ex))
                    {
                        MarkRateLimited();
                        rateLimited = true;
                        return new RuleSourcesSyncSummary(synced, skipped, failed + 1, true, AreSourcesComplete());
                    }
                    AppLogger.Warn("RuleSources", $"FetchPlaylists failed: {ex.Message}");
                }
            }

            // 2. Discover saved albums
            List<Album>? discoveredAlbums = null;
            if (syncAlbums && callbacks.FetchAlbumsAsync != null)
            {
                try
                {
                    await ThrottleGapAsync().ConfigureAwait(false);
                    discoveredAlbums = await callbacks.FetchAlbumsAsync(ct).ConfigureAwait(false);
                    if (discoveredAlbums != null)
                        ReconcileAlbumsCatalog(discoveredAlbums);
                }
                catch (OperationCanceledException) { throw; }
                catch (Exception ex)
                {
                    if (IsRateLimitException(ex))
                    {
                        MarkRateLimited();
                        rateLimited = true;
                        return new RuleSourcesSyncSummary(synced, skipped, failed + 1, true, AreSourcesComplete());
                    }
                    AppLogger.Warn("RuleSources", $"FetchAlbums failed: {ex.Message}");
                }
            }

            // Build work queue of sources that need syncing
            var queue = new List<RuleSourceEntry>();
            lock (_lock)
            {
                if (syncLiked)
                {
                    var likedEntry = EnsureEntryLocked(LikedSourceId, "liked", "Liked Songs");
                    if (NeedsSyncLocked(likedEntry, now, force))
                        queue.Add(CloneEntry(likedEntry));
                    else
                        skipped++;
                }

                if (syncPlaylists)
                {
                    foreach (var pl in _index.Entries.Where(e => e.Kind == "playlist"))
                    {
                        if (NeedsSyncLocked(pl, now, force))
                            queue.Add(CloneEntry(pl));
                        else
                            skipped++;
                    }
                }

                if (syncAlbums)
                {
                    foreach (var al in _index.Entries.Where(e => e.Kind == "album"))
                    {
                        if (NeedsSyncLocked(al, now, force))
                            queue.Add(CloneEntry(al));
                        else
                            skipped++;
                    }
                }
            }

            var albumTrackPrefills = discoveredAlbums?
                .Where(a => !string.IsNullOrEmpty(a.Id) && a.Tracks.Count > 0)
                .ToDictionary(a => NormalizeSourceId(a.Id), a => a.Tracks, StringComparer.OrdinalIgnoreCase);

            int total = queue.Count;
            for (int i = 0; i < total; i++)
            {
                ct.ThrowIfCancellationRequested();
                var item = queue[i];
                progress?.Report((i, total, string.IsNullOrEmpty(item.Name) ? item.Id : item.Name));

                long stepNow = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
                try
                {
                    List<Track>? tracks = null;
                    bool didFetch = false;

                    if (item.Kind == "liked")
                    {
                        if (callbacks.FetchLikedAsync == null) { skipped++; continue; }
                        await ThrottleGapAsync().ConfigureAwait(false);
                        tracks = await callbacks.FetchLikedAsync(ct).ConfigureAwait(false);
                        didFetch = true;
                    }
                    else if (item.Kind == "playlist")
                    {
                        if (callbacks.FetchPlaylistTracksAsync == null) { skipped++; continue; }
                        await ThrottleGapAsync().ConfigureAwait(false);
                        tracks = await callbacks.FetchPlaylistTracksAsync(item.Id, ct).ConfigureAwait(false);
                        didFetch = true;
                    }
                    else if (item.Kind == "album")
                    {
                        if (albumTrackPrefills != null && albumTrackPrefills.TryGetValue(item.Id, out var prefilled))
                        {
                            tracks = prefilled;
                        }
                        else if (callbacks.FetchAlbumTracksAsync != null)
                        {
                            await ThrottleGapAsync().ConfigureAwait(false);
                            tracks = await callbacks.FetchAlbumTracksAsync(item.Id, ct).ConfigureAwait(false);
                            didFetch = true;
                        }
                        else
                        {
                            skipped++;
                            continue;
                        }
                    }

                    // Guard against suspicious empty responses when expected count > 0
                    if (tracks == null || (tracks.Count == 0 && item.TotalTracks > 0))
                    {
                        if (didFetch)
                        {
                            RecordFailure(item.Id, stepNow, "Empty or null response");
                            failed++;
                        }
                        continue;
                    }

                    WriteCacheForEntry(item.Id, item.Kind, tracks, stepNow);
                    synced++;
                }
                catch (OperationCanceledException) { throw; }
                catch (Exception ex)
                {
                    if (IsRateLimitException(ex))
                    {
                        MarkRateLimited(item.Id);
                        rateLimited = true;
                        failed++;
                        break;
                    }
                    RecordFailure(item.Id, stepNow, ex.Message);
                    failed++;
                }
            }

            progress?.Report((total, total, "Done"));

            lock (_lock)
            {
                if (!rateLimited && failed == 0)
                    _index.LastFullSyncUnix = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
                SaveIndexLocked();
            }

            return new RuleSourcesSyncSummary(synced, skipped, failed, rateLimited, AreSourcesComplete());
        }
        finally
        {
            Interlocked.Exchange(ref _syncing, 0);
            _syncGate.Release();
            if (synced > 0 || failed > 0 || rateLimited)
                OnChanged?.Invoke();
        }
    }

    private void ReconcilePlaylistsCatalog(List<Playlist> playlists)
    {
        var activeIds = new HashSet<string>(StringComparer.OrdinalIgnoreCase);

        lock (_lock)
        {
            foreach (var pl in playlists)
            {
                if (string.IsNullOrWhiteSpace(pl.Id)) continue;
                var norm = NormalizeSourceId(pl.Id);
                if (norm == LikedSourceId)
                {
                    var liked = EnsureEntryLocked(LikedSourceId, "liked", "Liked Songs");
                    if (pl.CountKnown && pl.TotalTracks >= 0)
                        liked.TotalTracks = pl.TotalTracks;
                    continue;
                }

                if (!norm.StartsWith("spotify:playlist:", StringComparison.OrdinalIgnoreCase)) continue;
                activeIds.Add(norm);
                var entry = EnsureEntryLocked(norm, "playlist", pl.Name);
                if (!string.IsNullOrEmpty(pl.Name)) entry.Name = pl.Name;
                if (pl.CountKnown && pl.TotalTracks >= 0) entry.TotalTracks = pl.TotalTracks;
            }

            // Drop playlists that are no longer in the user's library
            _index.Entries.RemoveAll(e => e.Kind == "playlist" && !activeIds.Contains(e.Id));
            SaveIndexLocked();
        }
    }

    private void ReconcileAlbumsCatalog(List<Album> albums)
    {
        var activeIds = new HashSet<string>(StringComparer.OrdinalIgnoreCase);

        lock (_lock)
        {
            foreach (var al in albums)
            {
                if (string.IsNullOrWhiteSpace(al.Id)) continue;
                var norm = NormalizeSourceId(al.Id);
                activeIds.Add(norm);
                var entry = EnsureEntryLocked(norm, "album", al.Name);
                if (!string.IsNullOrEmpty(al.Name)) entry.Name = al.Name;
                if (al.TotalTracks > 0) entry.TotalTracks = al.TotalTracks;
            }

            _index.Entries.RemoveAll(e => e.Kind == "album" && !activeIds.Contains(e.Id));
            SaveIndexLocked();
        }
    }

    private RuleSourceEntry EnsureEntryLocked(string normId, string kind, string name)
    {
        var existing = FindEntryLocked(normId);
        if (existing != null) return existing;

        var path = GetCacheFilePath(normId, kind);
        var created = new RuleSourceEntry
        {
            Id = normId,
            Kind = kind,
            Name = name,
            FileHash = Path.GetFileNameWithoutExtension(path)
        };
        _index.Entries.Add(created);
        return created;
    }

    private RuleSourceEntry? FindEntryLocked(string normId) =>
        _index.Entries.FirstOrDefault(e => string.Equals(e.Id, normId, StringComparison.OrdinalIgnoreCase));

    private bool CacheExists(RuleSourceEntry entry)
    {
        var path = !string.IsNullOrEmpty(entry.FileHash)
            ? Path.Combine(AppPaths.RuleSourcesCacheDir, $"{entry.FileHash}.json")
            : GetCacheFilePath(entry.Id, entry.Kind);
        return File.Exists(path);
    }

    private List<Track> ReadCacheByEntry(RuleSourceEntry entry)
    {
        var path = !string.IsNullOrEmpty(entry.FileHash)
            ? Path.Combine(AppPaths.RuleSourcesCacheDir, $"{entry.FileHash}.json")
            : GetCacheFilePath(entry.Id, entry.Kind);
        return File.Exists(path) ? SafeStorage.ReadJson<List<Track>>(path) : [];
    }

    private bool NeedsSyncLocked(RuleSourceEntry entry, long nowUnix, bool force)
    {
        if (entry.BackoffUntilUnix > nowUnix && !force)
            return false;

        if (!CacheExists(entry) || entry.SyncedAtUnix == 0 || entry.Invalidated)
            return true;

        if (force)
            return true;

        long age = Math.Max(0, nowUnix - entry.SyncedAtUnix);
        bool countChanged = entry.TotalTracks >= 0 && entry.TotalTracks != entry.CachedCount;

        return entry.Kind switch
        {
            "liked" => age >= LikedMinSec && (age >= OldSec || countChanged),
            "playlist" => countChanged ? age >= ChangedMinSec : age >= OldSec,
            "album" => age >= AlbumOldSec,
            _ => age >= OldSec
        };
    }

    private void WriteCacheForEntry(string sourceId, string kind, List<Track> tracks, long nowUnix)
    {
        var path = GetCacheFilePath(sourceId, kind);
        SafeStorage.WriteJson(path, tracks);
        var hash = Path.GetFileNameWithoutExtension(path);

        lock (_lock)
        {
            var entry = EnsureEntryLocked(sourceId, kind, sourceId);
            entry.FileHash = hash;
            entry.CachedCount = tracks.Count;
            if (entry.TotalTracks < 0) entry.TotalTracks = tracks.Count;
            entry.SyncedAtUnix = nowUnix;
            entry.AttemptedAtUnix = nowUnix;
            entry.BackoffUntilUnix = 0;
            entry.ConsecutiveFailures = 0;
            entry.LastError = "";
            entry.Invalidated = false;
            SaveIndexLocked();
        }
    }

    private void RecordFailure(string sourceId, long nowUnix, string error)
    {
        lock (_lock)
        {
            var entry = FindEntryLocked(sourceId);
            if (entry != null)
            {
                entry.AttemptedAtUnix = nowUnix;
                entry.ConsecutiveFailures++;
                entry.BackoffUntilUnix = nowUnix + FailWaitSec;
                entry.LastError = error;
                SaveIndexLocked();
            }
        }
    }

    private void MarkRateLimited(string? sourceId = null)
    {
        long now = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
        long until = now + RateLimitWaitSec;
        lock (_lock)
        {
            _index.RateLimitedUntilUnix = until;
            if (!string.IsNullOrEmpty(sourceId))
            {
                var entry = FindEntryLocked(sourceId);
                if (entry != null)
                {
                    entry.AttemptedAtUnix = now;
                    entry.BackoffUntilUnix = until;
                    entry.LastError = "Rate limited (429)";
                }
            }
            SaveIndexLocked();
        }
        AppLogger.Warn("RuleSources", $"Rate limited; pausing sync for {RateLimitWaitSec}s.");
    }

    private static bool IsRateLimitException(Exception ex)
    {
        if (ex is RuleSourcesRateLimitException) return true;
        if (ex is HttpRequestException hre && hre.StatusCode == HttpStatusCode.TooManyRequests) return true;
        return ex.Message.Contains("429", StringComparison.OrdinalIgnoreCase)
            || ex.Message.Contains("rate limit", StringComparison.OrdinalIgnoreCase);
    }

    public static string NormalizeSourceId(string id)
    {
        var s = (id ?? "").Trim();
        if (s.Equals(LikedSourceId, StringComparison.OrdinalIgnoreCase) ||
            s.Equals(SpotifyLikedUri, StringComparison.OrdinalIgnoreCase))
            return LikedSourceId;

        if (s.StartsWith("spotify:", StringComparison.OrdinalIgnoreCase))
            return s;

        if (s.Length == 22 && s.All(c => char.IsLetterOrDigit(c)))
            return $"spotify:playlist:{s}";

        return s;
    }

    private static RuleSourceEntry CloneEntry(RuleSourceEntry e) => new()
    {
        Id = e.Id,
        Kind = e.Kind,
        Name = e.Name,
        TotalTracks = e.TotalTracks,
        CachedCount = e.CachedCount,
        SnapshotId = e.SnapshotId,
        FileHash = e.FileHash,
        SyncedAtUnix = e.SyncedAtUnix,
        AttemptedAtUnix = e.AttemptedAtUnix,
        BackoffUntilUnix = e.BackoffUntilUnix,
        ConsecutiveFailures = e.ConsecutiveFailures,
        LastError = e.LastError,
        Invalidated = e.Invalidated
    };
}
