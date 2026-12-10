using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;
using System.Threading;
using System.Threading.Tasks;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Core.Storage;
using OmniTune.Services.Spotify;

namespace OmniTune.Services.Social;

public sealed record ArtistEventsScanResult(
    List<Concert> Concerts,
    List<UpcomingRelease> Upcoming,
    string DetectedCity = "");

public sealed partial class ArtistEventsService
{
    public const int StoreVersion = 1;
    public const int MaxEntries = 80;
    public const int MaxScanArtists = 30;
    public const int MaxOutputItems = 20;
    public const int RequestGapMs = 1500;
    public const long EntryTtlSec = 12L * 3600;
    public const long NameMapTtlSec = 30L * 86400;

    public sealed class CachedArtistEventsEntry
    {
        public string ArtistId { get; set; } = "";
        public string ArtistName { get; set; } = "";
        public long FetchedAt { get; set; }
        public List<Concert> Concerts { get; set; } = [];
        public List<UpcomingRelease> Upcoming { get; set; } = [];
    }

    public sealed class ArtistUriCacheItem
    {
        public string Uri { get; set; } = "";
        public long ResolvedAt { get; set; }
    }

    private sealed class StoreData
    {
        public int v { get; set; } = StoreVersion;
        public string AutoDetectedCity { get; set; } = "";
        public long MbFetchedAt { get; set; }
        public List<UpcomingRelease> MbUpcoming { get; set; } = [];
        public Dictionary<string, CachedArtistEventsEntry> Entries { get; set; } = new(StringComparer.OrdinalIgnoreCase);
        public Dictionary<string, ArtistUriCacheItem> ArtistNameToUri { get; set; } = new(StringComparer.OrdinalIgnoreCase);
    }

    private readonly string _cacheFile;
    private readonly object _lock = new();
    private StoreData _store = new();
    private bool _loaded;
    private int _scanning;

    public event Action? OnChanged;

    public bool IsScanning => Volatile.Read(ref _scanning) != 0;

    public string AutoDetectedCity
    {
        get
        {
            lock (_lock)
            {
                EnsureLoadedLocked();
                return _store.AutoDetectedCity;
            }
        }
    }

    public ArtistEventsService() : this(null) { }

    public ArtistEventsService(string? cacheFilePath)
    {
        _cacheFile = string.IsNullOrWhiteSpace(cacheFilePath)
            ? AppPaths.ArtistEventsCacheFile
            : cacheFilePath;
    }

    private void EnsureLoadedLocked()
    {
        if (_loaded) return;
        _loaded = true;

        if (!File.Exists(_cacheFile))
        {
            _store = new StoreData();
            return;
        }

        var loaded = SafeStorage.ReadJson<StoreData>(_cacheFile);
        if (loaded.v != StoreVersion)
        {
            _store = new StoreData();
            return;
        }

        loaded.MbUpcoming ??= [];
        loaded.Entries = loaded.Entries != null
            ? new Dictionary<string, CachedArtistEventsEntry>(loaded.Entries, StringComparer.OrdinalIgnoreCase)
            : new Dictionary<string, CachedArtistEventsEntry>(StringComparer.OrdinalIgnoreCase);
        loaded.ArtistNameToUri = loaded.ArtistNameToUri != null
            ? new Dictionary<string, ArtistUriCacheItem>(loaded.ArtistNameToUri, StringComparer.OrdinalIgnoreCase)
            : new Dictionary<string, ArtistUriCacheItem>(StringComparer.OrdinalIgnoreCase);
        _store = loaded;
    }

    private void SaveLocked()
    {
        _store.v = StoreVersion;
        SafeStorage.WriteJson(_cacheFile, _store);
    }

    public static string FoldCity(string? city)
    {
        if (string.IsNullOrWhiteSpace(city)) return "";

        var decomposed = city.Normalize(NormalizationForm.FormD);
        var noMarks = new StringBuilder(decomposed.Length);
        foreach (char c in decomposed)
        {
            if (CharUnicodeInfo.GetUnicodeCategory(c) != UnicodeCategory.NonSpacingMark)
                noMarks.Append(c);
        }

        var folded = noMarks.ToString().Normalize(NormalizationForm.FormC).ToLowerInvariant();
        var sb = new StringBuilder(folded.Length);
        foreach (char c in folded)
            sb.Append(char.IsLetterOrDigit(c) ? c : ' ');

        return MultiSpaceRegex().Replace(sb.ToString(), " ").Trim();
    }

    public static List<string> ParseCities(string? citiesText)
    {
        if (string.IsNullOrWhiteSpace(citiesText)) return [];

        var result = new List<string>();
        var seen = new HashSet<string>(StringComparer.Ordinal);
        var parts = citiesText.Split([',', ';', '|', '\n', '\r'], StringSplitOptions.RemoveEmptyEntries);
        foreach (var raw in parts)
        {
            var trimmed = raw.Trim();
            var folded = FoldCity(trimmed);
            if (!string.IsNullOrEmpty(folded) && seen.Add(folded))
                result.Add(trimmed);
        }
        return result;
    }

    public static bool InCities(Concert concert, IReadOnlyList<string>? cities)
    {
        if (concert == null || string.IsNullOrWhiteSpace(concert.City) || cities == null || cities.Count == 0)
            return false;

        var fullFolded = FoldCity(concert.City);
        if (string.IsNullOrEmpty(fullFolded)) return false;

        // Primary city segment before comma (e.g. "New York, NY" -> "new york")
        var primarySegment = concert.City.Split(',')[0];
        var primaryFolded = FoldCity(primarySegment);

        foreach (var rawCity in cities)
        {
            var wanted = FoldCity(rawCity);
            if (string.IsNullOrEmpty(wanted)) continue;

            if (fullFolded == wanted ||
                primaryFolded == wanted ||
                fullFolded.StartsWith(wanted + " ", StringComparison.Ordinal))
            {
                return true;
            }
        }
        return false;
    }

    public static string FormatCountdown(long secondsUntil)
    {
        if (secondsUntil <= 0) return "Now";
        if (secondsUntil < 3600) return $"{Math.Max(1, secondsUntil / 60)}m";
        if (secondsUntil < 86400) return $"{secondsUntil / 3600}h";
        if (secondsUntil < 7L * 86400) return $"{secondsUntil / 86400}d";
        if (secondsUntil < 30L * 86400) return $"{secondsUntil / (7L * 86400)}w";
        return $"{secondsUntil / (30L * 86400)}mo";
    }

    public List<Concert> NearbyConcerts(IReadOnlyList<string>? cities = null)
    {
        long nowUnix = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
        long minStartUnix = nowUnix - 3L * 3600;

        List<string> effectiveCities;
        List<CachedArtistEventsEntry> snapshot;
        lock (_lock)
        {
            EnsureLoadedLocked();
            if (cities != null)
            {
                effectiveCities = cities.Where(c => !string.IsNullOrWhiteSpace(c)).ToList();
            }
            else
            {
                effectiveCities = ParseCities(AppSettings.Current.ConcertCities);
                if (effectiveCities.Count == 0 && !string.IsNullOrWhiteSpace(_store.AutoDetectedCity))
                    effectiveCities = [_store.AutoDetectedCity];
            }
            snapshot = _store.Entries.Values.ToList();
        }

        if (effectiveCities.Count == 0) return [];

        var dedup = new Dictionary<string, (Concert Concert, long StartsAtUnix)>(StringComparer.Ordinal);
        foreach (var entry in snapshot)
        {
            foreach (var c in entry.Concerts)
            {
                if (!InCities(c, effectiveCities)) continue;
                if (!TryParseUnix(c.StartsAt, out long startUnix) || startUnix < minStartUnix)
                    continue;

                var key = !string.IsNullOrWhiteSpace(c.Id)
                    ? c.Id
                    : $"{FoldCity(c.City)}|{startUnix}|{FoldCity(c.Venue)}|{FoldCity(c.Title)}";

                if (dedup.TryGetValue(key, out var existing))
                {
                    foreach (var art in c.Artists)
                    {
                        if (!string.IsNullOrWhiteSpace(art) &&
                            !existing.Concert.Artists.Contains(art, StringComparer.OrdinalIgnoreCase))
                        {
                            existing.Concert.Artists.Add(art);
                        }
                    }
                    if (string.IsNullOrWhiteSpace(existing.Concert.TicketUrl) && !string.IsNullOrWhiteSpace(c.TicketUrl))
                        existing.Concert.TicketUrl = c.TicketUrl;
                }
                else
                {
                    dedup[key] = (CloneConcert(c), startUnix);
                }
            }
        }

        return dedup.Values
            .OrderBy(x => x.StartsAtUnix)
            .ThenBy(x => x.Concert.Title, StringComparer.OrdinalIgnoreCase)
            .Take(MaxOutputItems)
            .Select(x => x.Concert)
            .ToList();
    }

    public List<UpcomingRelease> UpcomingReleases()
    {
        List<CachedArtistEventsEntry> entries;
        List<UpcomingRelease> mbReleases;
        lock (_lock)
        {
            EnsureLoadedLocked();
            entries = _store.Entries.Values.ToList();
            mbReleases = _store.MbUpcoming.ToList();
        }

        long todayCutoffUnix = new DateTimeOffset(DateTime.UtcNow.Date.AddDays(-1), TimeSpan.Zero).ToUnixTimeSeconds();
        var merged = new Dictionary<string, (UpcomingRelease Release, long SortUnix)>(StringComparer.Ordinal);

        void AddRelease(UpcomingRelease r, bool allowOverwrite)
        {
            if (r == null || string.IsNullOrWhiteSpace(r.Title)) return;

            long sortUnix = long.MaxValue;
            if (!string.IsNullOrWhiteSpace(r.ReleaseDate) && TryParseReleaseDateUnix(r.ReleaseDate, out var parsedUnix, out var isPartialFutureOk))
            {
                if (!isPartialFutureOk && parsedUnix < todayCutoffUnix)
                    return;
                sortUnix = parsedUnix;
            }

            var key = $"{FoldCity(r.Title)}|{FoldCity(r.ArtistName)}";
            if (!merged.ContainsKey(key) || allowOverwrite)
                merged[key] = (CloneRelease(r), sortUnix);
        }

        // Spotify wins over MusicBrainz on identical folded title|artist
        foreach (var entry in entries)
        {
            foreach (var r in entry.Upcoming)
                AddRelease(r, allowOverwrite: false);
        }

        foreach (var r in mbReleases)
            AddRelease(r, allowOverwrite: false);

        return merged.Values
            .OrderBy(x => x.SortUnix)
            .ThenBy(x => x.Release.Title, StringComparer.OrdinalIgnoreCase)
            .Take(MaxOutputItems)
            .Select(x => x.Release)
            .ToList();
    }

    public void PutArtistEvents(string artistKey, string artistName, ArtistEventsScanResult result, long? fetchedAtUnix = null)
    {
        if (string.IsNullOrWhiteSpace(artistKey)) return;
        long now = fetchedAtUnix ?? DateTimeOffset.UtcNow.ToUnixTimeSeconds();

        lock (_lock)
        {
            EnsureLoadedLocked();
            _store.Entries[artistKey] = new CachedArtistEventsEntry
            {
                ArtistId = artistKey,
                ArtistName = artistName,
                FetchedAt = now,
                Concerts = result.Concerts.Select(CloneConcert).ToList(),
                Upcoming = result.Upcoming.Select(CloneRelease).ToList()
            };

            if (!string.IsNullOrWhiteSpace(result.DetectedCity))
            {
                _store.AutoDetectedCity = result.DetectedCity.Trim();
                if (string.IsNullOrWhiteSpace(AppSettings.Current.ConcertCities))
                {
                    AppSettings.Current.ConcertCities = _store.AutoDetectedCity;
                    AppSettings.Current.MarkDirty();
                }
            }

            EvictOldestEntriesLocked();
            SaveLocked();
        }
        OnChanged?.Invoke();
    }

    public void PutMbUpcoming(IReadOnlyList<UpcomingRelease> releases, long? fetchedAtUnix = null)
    {
        long now = fetchedAtUnix ?? DateTimeOffset.UtcNow.ToUnixTimeSeconds();
        lock (_lock)
        {
            EnsureLoadedLocked();
            _store.MbUpcoming = releases.Select(CloneRelease).ToList();
            _store.MbFetchedAt = now;
            SaveLocked();
        }
        OnChanged?.Invoke();
    }

    public async Task ScanAsync(
        IReadOnlyList<Artist> artists,
        Func<string, CancellationToken, Task<string?>>? resolveArtistUriAsync = null,
        Func<string, CancellationToken, Task<ArtistEventsScanResult?>>? fetchSpotifyArtistEventsAsync = null,
        Func<IReadOnlyList<Artist>, CancellationToken, Task<List<UpcomingRelease>>>? fetchMbUpcomingAsync = null,
        bool force = false,
        CancellationToken ct = default)
    {
        if (!AppSettings.Current.ArtistEvents) return;
        if (Interlocked.Exchange(ref _scanning, 1) != 0) return;

        try
        {
            var scanPool = (artists ?? [])
                .Where(a => a != null && (!string.IsNullOrWhiteSpace(a.Id) || !string.IsNullOrWhiteSpace(a.Name)))
                .Take(MaxScanArtists)
                .ToList();

            long now = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
            bool needGap = false;
            bool anyUpdated = false;
            bool detectedCity = !string.IsNullOrWhiteSpace(AppSettings.Current.ConcertCities);

            foreach (var artist in scanPool)
            {
                ct.ThrowIfCancellationRequested();

                var resolvedTuple = await ResolveArtistUriAsync(artist, resolveArtistUriAsync, now, needGap, ct);
                var artistUri = resolvedTuple.Uri;
                needGap = resolvedTuple.NeedGap;
                var cacheKey = !string.IsNullOrWhiteSpace(artistUri) ? artistUri : $"name:{FoldCity(artist.Name)}";
                if (string.IsNullOrWhiteSpace(cacheKey)) continue;

                bool isFresh;
                lock (_lock)
                {
                    EnsureLoadedLocked();
                    isFresh = !force &&
                              _store.Entries.TryGetValue(cacheKey, out var existing) &&
                              existing.FetchedAt > 0 &&
                              (now - existing.FetchedAt) < EntryTtlSec;
                }
                if (isFresh) continue;

                if (fetchSpotifyArtistEventsAsync != null && !string.IsNullOrWhiteSpace(artistUri))
                {
                    if (needGap) await Task.Delay(RequestGapMs, ct);
                    needGap = true;

                    ArtistEventsScanResult? res = null;
                    try
                    {
                        res = await fetchSpotifyArtistEventsAsync(artistUri, ct);
                    }
                    catch (OperationCanceledException) when (ct.IsCancellationRequested) { throw; }
                    catch (Exception ex)
                    {
                        AppLogger.Warn("ArtistEvents", $"Spotify scan failed for {artist.Name}: {ex.Message}");
                    }

                    if (res != null)
                    {
                        lock (_lock)
                        {
                            EnsureLoadedLocked();
                            _store.Entries[cacheKey] = new CachedArtistEventsEntry
                            {
                                ArtistId = artistUri,
                                ArtistName = artist.Name,
                                FetchedAt = DateTimeOffset.UtcNow.ToUnixTimeSeconds(),
                                Concerts = res.Concerts.Select(CloneConcert).ToList(),
                                Upcoming = res.Upcoming.Select(CloneRelease).ToList()
                            };

                            if (!detectedCity && !string.IsNullOrWhiteSpace(res.DetectedCity))
                            {
                                detectedCity = true;
                                _store.AutoDetectedCity = res.DetectedCity.Trim();
                                if (string.IsNullOrWhiteSpace(AppSettings.Current.ConcertCities))
                                {
                                    AppSettings.Current.ConcertCities = _store.AutoDetectedCity;
                                    AppSettings.Current.MarkDirty();
                                }
                            }

                            EvictOldestEntriesLocked();
                            SaveLocked();
                        }
                        anyUpdated = true;
                    }
                }
            }

            if (fetchMbUpcomingAsync != null && scanPool.Count > 0)
            {
                bool mbFresh;
                lock (_lock)
                {
                    EnsureLoadedLocked();
                    mbFresh = !force && _store.MbFetchedAt > 0 && (now - _store.MbFetchedAt) < EntryTtlSec;
                }

                if (!mbFresh)
                {
                    if (needGap) await Task.Delay(RequestGapMs, ct);
                    try
                    {
                        var mbList = await fetchMbUpcomingAsync(scanPool, ct);
                        lock (_lock)
                        {
                            EnsureLoadedLocked();
                            _store.MbUpcoming = mbList?.Select(CloneRelease).ToList() ?? [];
                            _store.MbFetchedAt = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
                            SaveLocked();
                        }
                        anyUpdated = true;
                    }
                    catch (OperationCanceledException) when (ct.IsCancellationRequested) { throw; }
                    catch (Exception ex)
                    {
                        AppLogger.Warn("ArtistEvents", $"MusicBrainz upcoming scan failed: {ex.Message}");
                    }
                }
            }

            if (anyUpdated)
                OnChanged?.Invoke();
        }
        finally
        {
            Interlocked.Exchange(ref _scanning, 0);
        }
    }

    private async Task<(string Uri, bool NeedGap)> ResolveArtistUriAsync(
        Artist artist,
        Func<string, CancellationToken, Task<string?>>? resolveArtistUriAsync,
        long nowUnix,
        bool needGap,
        CancellationToken ct)
    {
        if (!string.IsNullOrWhiteSpace(artist.Id) &&
            artist.Id.StartsWith("spotify:artist:", StringComparison.Ordinal))
        {
            return (artist.Id, needGap);
        }

        var foldedName = FoldCity(artist.Name);
        if (string.IsNullOrEmpty(foldedName)) return ("", needGap);

        lock (_lock)
        {
            EnsureLoadedLocked();
            if (_store.ArtistNameToUri.TryGetValue(foldedName, out var cached) &&
                cached.ResolvedAt > 0 &&
                (nowUnix - cached.ResolvedAt) < NameMapTtlSec)
            {
                return (cached.Uri, needGap);
            }
        }

        if (resolveArtistUriAsync == null) return ("", needGap);

        if (needGap) await Task.Delay(RequestGapMs, ct);
        needGap = true;

        try
        {
            var uri = await resolveArtistUriAsync(artist.Name, ct) ?? "";
            lock (_lock)
            {
                EnsureLoadedLocked();
                _store.ArtistNameToUri[foldedName] = new ArtistUriCacheItem
                {
                    Uri = uri,
                    ResolvedAt = DateTimeOffset.UtcNow.ToUnixTimeSeconds()
                };
                SaveLocked();
            }
            return (uri, needGap);
        }
        catch (OperationCanceledException) when (ct.IsCancellationRequested) { throw; }
        catch
        {
            return ("", needGap);
        }
    }

    public static async Task<ArtistEventsScanResult?> FetchSpotifyArtistEventsAsync(
        SpotifyApiClient spotify,
        string artistUri,
        CancellationToken ct = default)
    {
        ArgumentNullException.ThrowIfNull(spotify);
        if (string.IsNullOrWhiteSpace(artistUri)) return null;

        var concerts = new List<Concert>();
        var upcoming = new List<UpcomingRelease>();
        string detectedCity = "";

        using (var doc = await spotify.QueryGraphQlAsync("ArtistConcerts", new { uri = artistUri, locale = "" }, ct))
        {
            if (doc != null &&
                doc.RootElement.TryGetProperty("data", out var data) &&
                data.TryGetProperty("artistUnion", out var artistUnion))
            {
                var artistName = artistUnion.TryGetProperty("profile", out var prof) ? Str(prof, "name") : "";

                if (artistUnion.TryGetProperty("goods", out var goods) &&
                    goods.TryGetProperty("concerts", out var concertsNode))
                {
                    detectedCity = ExtractSpotifyConcerts(concertsNode, artistName, concerts);
                }
                else if (artistUnion.TryGetProperty("concerts", out var directConcerts))
                {
                    detectedCity = ExtractSpotifyConcerts(directConcerts, artistName, concerts);
                }
            }
        }

        using (var ovDoc = await spotify.QueryGraphQlAsync("queryArtistOverview", new { uri = artistUri, locale = "", preReleaseV2 = true }, ct))
        {
            if (ovDoc != null &&
                ovDoc.RootElement.TryGetProperty("data", out var data) &&
                data.TryGetProperty("artistUnion", out var artistUnion))
            {
                var artistName = artistUnion.TryGetProperty("profile", out var prof) ? Str(prof, "name") : "";
                ExtractSpotifyUpcoming(artistUnion, artistName, upcoming);
            }
        }

        return new ArtistEventsScanResult(concerts, upcoming, detectedCity);
    }

    private static string ExtractSpotifyConcerts(JsonElement concertsNode, string fallbackArtist, List<Concert> outList)
    {
        string detectedCity = "";
        if (concertsNode.ValueKind != JsonValueKind.Object) return detectedCity;

        if (concertsNode.TryGetProperty("userLocation", out var ul) && ul.ValueKind == JsonValueKind.Object)
            detectedCity = Str(ul, "name");

        void ReadItems(JsonElement container, bool isNearby)
        {
            if (container.ValueKind != JsonValueKind.Object ||
                !container.TryGetProperty("items", out var items) ||
                items.ValueKind != JsonValueKind.Array)
            {
                return;
            }

            foreach (var raw in items.EnumerateArray())
            {
                var c = raw.TryGetProperty("data", out var d) && d.ValueKind == JsonValueKind.Object ? d : raw;
                if (c.ValueKind != JsonValueKind.Object) continue;

                var id = Str(c, "uri");
                if (string.IsNullOrEmpty(id)) id = Str(c, "id");
                var title = Str(c, "title");
                var startsAt = c.TryGetProperty("startDate", out var sd)
                    ? (sd.ValueKind == JsonValueKind.String ? (sd.GetString() ?? "") : Str(sd, "isoString"))
                    : Str(c, "date");

                string city = "";
                string venue = "";
                if (c.TryGetProperty("venue", out var v) && v.ValueKind == JsonValueKind.Object)
                {
                    venue = Str(v, "name");
                    if (v.TryGetProperty("location", out var loc) && loc.ValueKind == JsonValueKind.Object)
                        city = Str(loc, "name");
                    if (string.IsNullOrEmpty(city)) city = Str(v, "city");
                }
                if (string.IsNullOrEmpty(city)) city = Str(c, "city");

                if (isNearby && string.IsNullOrEmpty(detectedCity) && !string.IsNullOrEmpty(city))
                    detectedCity = city;

                var artists = new List<string>();
                if (c.TryGetProperty("artists", out var aObj) &&
                    aObj.TryGetProperty("items", out var aItems) &&
                    aItems.ValueKind == JsonValueKind.Array)
                {
                    foreach (var ai in aItems.EnumerateArray())
                    {
                        var ad = ai.TryGetProperty("data", out var ad0) ? ad0 : ai;
                        var an = ad.TryGetProperty("profile", out var ap) ? Str(ap, "name") : Str(ad, "name");
                        if (!string.IsNullOrWhiteSpace(an)) artists.Add(an);
                    }
                }
                if (artists.Count == 0 && !string.IsNullOrWhiteSpace(fallbackArtist))
                    artists.Add(fallbackArtist);

                bool festival = c.TryGetProperty("festival", out var festEl) && festEl.ValueKind == JsonValueKind.True;
                var ticketUrl = Str(c, "url");

                if (!string.IsNullOrEmpty(title) || !string.IsNullOrEmpty(venue))
                {
                    outList.Add(new Concert
                    {
                        Id = id,
                        Title = string.IsNullOrEmpty(title) ? $"{fallbackArtist} at {venue}".Trim() : title,
                        StartsAt = startsAt,
                        City = city,
                        Venue = venue,
                        Festival = festival,
                        Artists = artists,
                        TicketUrl = ticketUrl
                    });
                }
            }
        }

        if (concertsNode.TryGetProperty("nearby", out var nearby))
            ReadItems(nearby, isNearby: true);
        if (concertsNode.TryGetProperty("nearbyConcerts", out var nearby2))
            ReadItems(nearby2, isNearby: true);
        ReadItems(concertsNode, isNearby: false);

        return detectedCity;
    }

    private static void ExtractSpotifyUpcoming(JsonElement artistUnion, string fallbackArtist, List<UpcomingRelease> outList)
    {
        void ParsePreRelease(JsonElement pre)
        {
            if (pre.ValueKind != JsonValueKind.Object) return;
            var d = pre.TryGetProperty("preReleaseContent", out var prc) && prc.ValueKind == JsonValueKind.Object ? prc
                : (pre.TryGetProperty("data", out var dt) && dt.ValueKind == JsonValueKind.Object ? dt : pre);

            var id = Str(d, "uri");
            if (string.IsNullOrEmpty(id)) id = Str(pre, "uri");
            var title = Str(d, "name");
            if (string.IsNullOrEmpty(title)) return;

            var relDate = "";
            if (pre.TryGetProperty("releaseDate", out var rd))
                relDate = rd.ValueKind == JsonValueKind.String ? (rd.GetString() ?? "") : Str(rd, "isoString");
            if (string.IsNullOrEmpty(relDate) && d.TryGetProperty("date", out var dd))
                relDate = Str(dd, "isoString");

            var imgs = new List<MediaImage>();
            if (d.TryGetProperty("coverArt", out var ca) &&
                ca.TryGetProperty("sources", out var srcs) &&
                srcs.ValueKind == JsonValueKind.Array)
            {
                foreach (var im in srcs.EnumerateArray())
                {
                    var u = Str(im, "url");
                    if (!string.IsNullOrEmpty(u))
                    {
                        imgs.Add(new MediaImage
                        {
                            Url = u,
                            Width = im.TryGetProperty("width", out var w) && w.ValueKind == JsonValueKind.Number ? w.GetInt32() : 0,
                            Height = im.TryGetProperty("height", out var h) && h.ValueKind == JsonValueKind.Number ? h.GetInt32() : 0
                        });
                    }
                }
            }

            outList.Add(new UpcomingRelease
            {
                Id = id,
                Title = title,
                ArtistName = fallbackArtist,
                ReleaseDate = relDate,
                Images = imgs
            });
        }

        if (artistUnion.TryGetProperty("preRelease", out var singlePre))
            ParsePreRelease(singlePre);

        if (artistUnion.TryGetProperty("discography", out var disc) &&
            disc.TryGetProperty("preReleases", out var preList) &&
            preList.TryGetProperty("items", out var preItems) &&
            preItems.ValueKind == JsonValueKind.Array)
        {
            foreach (var item in preItems.EnumerateArray())
                ParsePreRelease(item);
        }
    }

    private void EvictOldestEntriesLocked()
    {
        if (_store.Entries.Count <= MaxEntries) return;
        int excess = _store.Entries.Count - MaxEntries;
        foreach (var k in _store.Entries.OrderBy(kv => kv.Value.FetchedAt).Take(excess).Select(kv => kv.Key).ToList())
            _store.Entries.Remove(k);
    }

    private static bool TryParseUnix(string? isoOrDate, out long unixSeconds)
    {
        unixSeconds = 0;
        if (string.IsNullOrWhiteSpace(isoOrDate)) return false;
        if (DateTimeOffset.TryParse(isoOrDate.Trim(), CultureInfo.InvariantCulture, DateTimeStyles.AssumeUniversal, out var dto))
        {
            unixSeconds = dto.ToUnixTimeSeconds();
            return true;
        }
        return false;
    }

    private static bool TryParseReleaseDateUnix(string raw, out long unixSeconds, out bool isPartialFutureOk)
    {
        unixSeconds = 0;
        isPartialFutureOk = false;
        var s = raw.Trim();
        if (TryParseUnix(s, out unixSeconds))
            return true;

        var now = DateTimeOffset.UtcNow;
        if (s.Length == 4 && int.TryParse(s, out int yr))
        {
            isPartialFutureOk = yr >= now.Year;
            unixSeconds = new DateTimeOffset(yr, 12, 31, 0, 0, 0, TimeSpan.Zero).ToUnixTimeSeconds();
            return true;
        }
        if (s.Length == 7 && DateTimeOffset.TryParseExact(s + "-01", "yyyy-MM-dd", CultureInfo.InvariantCulture, DateTimeStyles.AssumeUniversal, out var ym))
        {
            isPartialFutureOk = ym.Year > now.Year || (ym.Year == now.Year && ym.Month >= now.Month);
            unixSeconds = ym.ToUnixTimeSeconds();
            return true;
        }
        return false;
    }

    private static Concert CloneConcert(Concert src) => new()
    {
        Id = src.Id,
        Title = src.Title,
        StartsAt = src.StartsAt,
        City = src.City,
        Venue = src.Venue,
        Festival = src.Festival,
        Artists = [.. src.Artists],
        TicketUrl = src.TicketUrl
    };

    private static UpcomingRelease CloneRelease(UpcomingRelease src) => new()
    {
        Id = src.Id,
        Title = src.Title,
        ArtistName = src.ArtistName,
        ReleaseDate = src.ReleaseDate,
        Images = src.Images.Select(i => new MediaImage { Url = i.Url, Width = i.Width, Height = i.Height }).ToList()
    };

    private static string Str(JsonElement el, string prop) =>
        el.ValueKind == JsonValueKind.Object && el.TryGetProperty(prop, out var v) && v.ValueKind == JsonValueKind.String
            ? (v.GetString() ?? "")
            : "";

    [GeneratedRegex(@"\s+")]
    private static partial Regex MultiSpaceRegex();
}
