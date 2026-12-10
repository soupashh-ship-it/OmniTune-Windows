using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using System.Threading.Tasks;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Core.Storage;
using OmniTune.Services.MusicBrainz;

namespace OmniTune.Services.Radio;

public sealed class StationMixSources
{
    public IReadOnlyList<Track> LikedTracks { get; init; } = [];
    public IReadOnlyList<Track> LocalTracks { get; init; } = [];
    public IReadOnlyList<Track> HistoryTracks { get; init; } = [];
    public string ListenBrainzUserToken { get; init; } = "";
    public IReadOnlySet<string>? ExcludeTrackKeys { get; init; }
    public Func<string, CancellationToken, Task<string?>>? SearchArtistMbidAsync { get; init; }
    public Func<Track, CancellationToken, Task<Track?>>? ResolveTrackAsync { get; init; }
    public Func<StationSeed, CancellationToken, Task<List<Track>>>? FallbackDiscoveryAsync { get; init; }
}

public sealed partial class StationMixService
{
    public const int MaxStations = 50;
    public const int MaxSeeds = 5;
    public const int MaxPerArtist = 3;
    private const int ExploreMinHits = 10;

    public static IReadOnlyList<string> Moods { get; } =
    [
        "chill", "happy", "energetic", "melancholic", "romantic",
        "dark", "uplifting", "dreamy", "party"
    ];

    public static IReadOnlyList<string> Genres { get; } =
    [
        "pop", "rock", "indie", "electronic", "hip hop", "jazz",
        "soul", "house", "ambient", "metal", "folk", "classical",
        "r&b", "techno", "trip hop", "punk", "reggae", "blues"
    ];

    private static readonly Dictionary<string, string[]> MoodTagExpansion = new(StringComparer.OrdinalIgnoreCase)
    {
        ["chill"] = ["chillout", "ambient", "downtempo"],
        ["happy"] = ["happy", "pop", "upbeat"],
        ["energetic"] = ["energetic", "dance", "electronic"],
        ["melancholic"] = ["melancholic", "sad", "indie"],
        ["romantic"] = ["romantic", "soul", "r&b"],
        ["dark"] = ["dark", "darkwave", "industrial"],
        ["uplifting"] = ["uplifting", "indie pop", "electronic"],
        ["dreamy"] = ["dream pop", "shoegaze", "ambient"],
        ["party"] = ["party", "dance", "house"]
    };

    private sealed class StationsStoreDto
    {
        public int v { get; set; } = 1;
        public List<CustomStation> stations { get; set; } = [];
    }

    private readonly LbRadioService _lbRadio;
    private readonly object _storeLock = new();
    private readonly ConcurrentDictionary<string, string> _artistMbidCache = new(StringComparer.OrdinalIgnoreCase);

    private string? _accountId;
    private string _stationsFile;
    private List<CustomStation> _stations = [];
    private bool _loaded;

    public event Action? OnChanged;

    public StationMixService() : this(null, null) { }

    public StationMixService(LbRadioService? lbRadio, string? accountId = null)
    {
        _lbRadio = lbRadio ?? new LbRadioService();
        _accountId = accountId;
        _stationsFile = AppPaths.AccountFile(_accountId, "stations.json");
    }

    public IReadOnlyList<CustomStation> Stations
    {
        get
        {
            lock (_storeLock)
            {
                EnsureLoadedLocked();
                return _stations.Select(CloneStation).ToList();
            }
        }
    }

    public void SwitchAccount(string? accountId)
    {
        lock (_storeLock)
        {
            _accountId = accountId;
            _stationsFile = AppPaths.AccountFile(_accountId, "stations.json");
            _loaded = false;
            EnsureLoadedLocked();
        }
        OnChanged?.Invoke();
    }

    private void EnsureLoadedLocked()
    {
        if (_loaded) return;
        _loaded = true;
        _stations = [];

        if (!File.Exists(_stationsFile)) return;
        try
        {
            var dto = SafeStorage.ReadJson<StationsStoreDto>(_stationsFile);
            if (dto.stations is { Count: > 0 })
            {
                _stations = dto.stations.Take(MaxStations).Select(NormalizeStation).ToList();
                return;
            }

            // Fallback if stored as a direct JSON array
            var direct = SafeStorage.ReadJson<List<CustomStation>>(_stationsFile);
            if (direct.Count > 0)
                _stations = direct.Take(MaxStations).Select(NormalizeStation).ToList();
        }
        catch
        {
            _stations = [];
        }
    }

    private void SaveLocked()
    {
        var dto = new StationsStoreDto
        {
            v = 1,
            stations = _stations
        };
        SafeStorage.WriteJson(_stationsFile, dto);
    }

    public CustomStation? GetStation(string id)
    {
        if (string.IsNullOrWhiteSpace(id)) return null;
        lock (_storeLock)
        {
            EnsureLoadedLocked();
            var s = _stations.FirstOrDefault(x => string.Equals(x.Id, id, StringComparison.Ordinal));
            return s != null ? CloneStation(s) : null;
        }
    }

    public CustomStation SaveStation(CustomStation station)
    {
        ArgumentNullException.ThrowIfNull(station);
        var copy = NormalizeStation(CloneStation(station));
        long now = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
        if (copy.CreatedUnix <= 0) copy.CreatedUnix = now;
        copy.UpdatedUnix = now;

        lock (_storeLock)
        {
            EnsureLoadedLocked();
            int idx = _stations.FindIndex(x => string.Equals(x.Id, copy.Id, StringComparison.Ordinal));
            if (idx >= 0)
            {
                copy.CreatedUnix = _stations[idx].CreatedUnix > 0 ? _stations[idx].CreatedUnix : copy.CreatedUnix;
                _stations[idx] = copy;
            }
            else
            {
                _stations.Insert(0, copy);
                while (_stations.Count > MaxStations)
                {
                    var oldest = _stations.OrderBy(s => s.UpdatedUnix).First();
                    _stations.Remove(oldest);
                }
            }
            SaveLocked();
        }

        OnChanged?.Invoke();
        return CloneStation(copy);
    }

    public bool DeleteStation(string id)
    {
        if (string.IsNullOrWhiteSpace(id)) return false;
        bool removed;
        lock (_storeLock)
        {
            EnsureLoadedLocked();
            removed = _stations.RemoveAll(x => string.Equals(x.Id, id, StringComparison.Ordinal)) > 0;
            if (removed) SaveLocked();
        }
        if (removed) OnChanged?.Invoke();
        return removed;
    }

    public bool RenameStation(string id, string newName)
    {
        if (string.IsNullOrWhiteSpace(id) || string.IsNullOrWhiteSpace(newName)) return false;
        lock (_storeLock)
        {
            EnsureLoadedLocked();
            var st = _stations.FirstOrDefault(x => string.Equals(x.Id, id, StringComparison.Ordinal));
            if (st == null) return false;
            st.Name = newName.Trim();
            st.UpdatedUnix = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
            SaveLocked();
        }
        OnChanged?.Invoke();
        return true;
    }

    public static double FamiliarShare(double discovery) =>
        0.75 * (1.0 - Math.Clamp(discovery, 0.0, 1.0));

    public static bool MatchesEra(int trackYear, int eraFrom, int eraTo)
    {
        if (eraFrom <= 0 && eraTo <= 0) return true;
        if (trackYear <= 0) return true;
        if (eraFrom > 0 && trackYear < eraFrom) return false;
        if (eraTo > 0 && trackYear > eraTo) return false;
        return true;
    }

    public static List<Track> FilterByEra(IEnumerable<Track> tracks, int eraFrom, int eraTo) =>
        tracks.Where(t => t != null && MatchesEra(t.Year, eraFrom, eraTo)).ToList();

    public static (List<Track> Familiar, List<Track> Discovery) DeduplicateKeepingFamiliar(
        IReadOnlyList<Track> familiar,
        IReadOnlyList<Track> discovery)
    {
        var seenKeys = new HashSet<string>(StringComparer.Ordinal);
        var seenIds = new HashSet<string>(StringComparer.Ordinal);
        var famOut = new List<Track>();
        var discOut = new List<Track>();

        foreach (var t in familiar)
        {
            if (t == null || string.IsNullOrWhiteSpace(t.Name)) continue;
            var k = TrackDedupKey(t);
            bool idOk = string.IsNullOrEmpty(t.Id) || seenIds.Add(t.Id);
            if (seenKeys.Add(k) && idOk)
                famOut.Add(t);
        }

        foreach (var t in discovery)
        {
            if (t == null || string.IsNullOrWhiteSpace(t.Name)) continue;
            var k = TrackDedupKey(t);
            bool idOk = string.IsNullOrEmpty(t.Id) || seenIds.Add(t.Id);
            if (seenKeys.Add(k) && idOk)
                discOut.Add(t);
        }

        return (famOut, discOut);
    }

    public static List<Track> LightShuffle(IReadOnlyList<Track> tracks, Random? rng = null)
    {
        if (tracks.Count <= 1) return [.. tracks];
        rng ??= Random.Shared;

        return tracks
            .Select((track, idx) => (Track: track, Key: idx + rng.Next(0, 7), Tie: rng.Next()))
            .OrderBy(x => x.Key)
            .ThenBy(x => x.Tie)
            .Select(x => x.Track)
            .ToList();
    }

    public static List<Track> InterleaveMix(
        IReadOnlyList<Track> familiar,
        IReadOnlyList<Track> discovery,
        double familiarShare,
        int targetCount,
        IReadOnlyList<Track>? seedTracks = null)
    {
        if (targetCount <= 0) return [];

        var output = new List<Track>(targetCount);
        var emittedKeys = new HashSet<string>(StringComparer.Ordinal);
        var artistCounts = new Dictionary<string, int>(StringComparer.Ordinal);
        string lastArtist = "";

        void RecordEmitted(Track t)
        {
            output.Add(t);
            emittedKeys.Add(TrackDedupKey(t));
            var ak = PrimaryArtistKey(t);
            if (!string.IsNullOrEmpty(ak))
            {
                artistCounts[ak] = artistCounts.GetValueOrDefault(ak) + 1;
                lastArtist = ak;
            }
        }

        // Place Track seed(s) first when starting the station
        if (seedTracks != null)
        {
            foreach (var st in seedTracks)
            {
                if (output.Count >= targetCount) break;
                if (st == null || string.IsNullOrWhiteSpace(st.Name)) continue;
                var k = TrackDedupKey(st);
                if (!emittedKeys.Contains(k))
                    RecordEmitted(st);
            }
        }

        int lockedPrefixCount = output.Count;
        var famPool = familiar.Where(t => t != null && !string.IsNullOrWhiteSpace(t.Name)).ToList();
        var discPool = discovery.Where(t => t != null && !string.IsNullOrWhiteSpace(t.Name)).ToList();

        bool TryPopFromPool(List<Track> pool, bool allowAdjacentSameArtist, out Track? picked)
        {
            for (int i = 0; i < pool.Count; i++)
            {
                var cand = pool[i];
                var key = TrackDedupKey(cand);
                if (emittedKeys.Contains(key))
                {
                    pool.RemoveAt(i--);
                    continue;
                }

                var ak = PrimaryArtistKey(cand);
                if (!string.IsNullOrEmpty(ak) && artistCounts.GetValueOrDefault(ak) >= MaxPerArtist)
                    continue;

                if (!allowAdjacentSameArtist && !string.IsNullOrEmpty(ak) && ak == lastArtist)
                    continue;

                pool.RemoveAt(i);
                picked = cand;
                return true;
            }
            picked = null;
            return false;
        }

        double share = Math.Clamp(familiarShare, 0.0, 1.0);
        double err = 0.5;

        while (output.Count < targetCount && (famPool.Count > 0 || discPool.Count > 0))
        {
            err += share;
            bool wantFamiliar = err >= 1.0;
            if (wantFamiliar) err -= 1.0;

            var primary = wantFamiliar ? famPool : discPool;
            var secondary = wantFamiliar ? discPool : famPool;

            if (TryPopFromPool(primary, allowAdjacentSameArtist: false, out var picked) && picked != null)
            {
                RecordEmitted(picked);
                continue;
            }
            if (TryPopFromPool(secondary, allowAdjacentSameArtist: false, out picked) && picked != null)
            {
                RecordEmitted(picked);
                continue;
            }
            if (TryPopFromPool(primary, allowAdjacentSameArtist: true, out picked) && picked != null)
            {
                RecordEmitted(picked);
                continue;
            }
            if (TryPopFromPool(secondary, allowAdjacentSameArtist: true, out picked) && picked != null)
            {
                RecordEmitted(picked);
                continue;
            }

            break;
        }

        // Second pass: repair any remaining adjacent same-artist pairs by swapping with non-conflicting slots
        for (int i = Math.Max(1, lockedPrefixCount); i < output.Count; i++)
        {
            var curArt = PrimaryArtistKey(output[i]);
            if (string.IsNullOrEmpty(curArt) || curArt != PrimaryArtistKey(output[i - 1]))
                continue;

            for (int j = lockedPrefixCount; j < output.Count; j++)
            {
                if (j == i || j == i - 1 || j == i + 1) continue;
                var candArt = PrimaryArtistKey(output[j]);
                if (candArt == curArt) continue;

                bool okAtI = candArt != PrimaryArtistKey(output[i - 1]) &&
                             (i + 1 >= output.Count || candArt != PrimaryArtistKey(output[i + 1]));
                bool okAtJ = (j == 0 || curArt != PrimaryArtistKey(output[j - 1])) &&
                             (j + 1 >= output.Count || curArt != PrimaryArtistKey(output[j + 1]));

                if (okAtI && okAtJ)
                {
                    (output[i], output[j]) = (output[j], output[i]);
                    break;
                }
            }
        }

        return output;
    }

    public async Task<List<Track>> GenerateBatchAsync(
        CustomStation station,
        StationMixSources sources,
        int batchSize = 30,
        bool isStarting = true,
        CancellationToken ct = default)
    {
        ArgumentNullException.ThrowIfNull(station);
        ArgumentNullException.ThrowIfNull(sources);

        var seeds = station.Seeds.Take(MaxSeeds).ToList();
        if (seeds.Count == 0 || batchSize <= 0) return [];

        var artistSeeds = seeds.Where(s => s.Kind == StationSeedKind.Artist).ToList();
        var trackSeeds = seeds.Where(s => s.Kind == StationSeedKind.Track).ToList();
        var tagSeeds = seeds.Where(s => s.Kind == StationSeedKind.Tag).ToList();
        var moodSeeds = seeds.Where(s => s.Kind == StationSeedKind.Mood).ToList();

        // Resolve MusicBrainz artist MBIDs for Artist and Track seeds
        var artistMbids = new List<string>();
        var promptArtists = new List<string>();

        foreach (var s in artistSeeds)
        {
            if (!string.IsNullOrWhiteSpace(s.Name)) promptArtists.Add(s.Name.Trim());
            var mbid = await ResolveSeedArtistMbidAsync(s.Mbid, s.Name, sources.SearchArtistMbidAsync, ct);
            if (!string.IsNullOrEmpty(mbid) && !artistMbids.Contains(mbid, StringComparer.OrdinalIgnoreCase))
                artistMbids.Add(mbid);
        }

        foreach (var s in trackSeeds)
        {
            var artName = !string.IsNullOrWhiteSpace(s.ArtistName) ? s.ArtistName.Trim() : "";
            if (!string.IsNullOrEmpty(artName))
            {
                promptArtists.Add(artName);
                var mbid = await ResolveSeedArtistMbidAsync("", artName, sources.SearchArtistMbidAsync, ct);
                if (!string.IsNullOrEmpty(mbid) && !artistMbids.Contains(mbid, StringComparer.OrdinalIgnoreCase))
                    artistMbids.Add(mbid);
            }
        }

        var rawTags = tagSeeds
            .Select(s => s.Name.Trim())
            .Where(t => !string.IsNullOrEmpty(t))
            .Distinct(StringComparer.OrdinalIgnoreCase)
            .ToList();

        var expandedMoodTags = new List<string>();
        foreach (var m in moodSeeds)
        {
            var mName = m.Name.Trim().ToLowerInvariant();
            if (string.IsNullOrEmpty(mName)) continue;
            if (MoodTagExpansion.TryGetValue(mName, out var expanded))
                expandedMoodTags.AddRange(expanded);
            else
                expandedMoodTags.Add(mName);
        }

        var allTags = rawTags
            .Concat(expandedMoodTags)
            .Distinct(StringComparer.OrdinalIgnoreCase)
            .ToList();

        // 1) Discovery pool via ListenBrainz (explore when token present + >= 10 hits, else artist/tag radio + hydrate)
        var mode = LbRadioService.ModeFor(station.Discovery);
        List<Track> rawDiscovery = [];

        if (!string.IsNullOrWhiteSpace(sources.ListenBrainzUserToken))
        {
            var prompt = LbRadioService.BuildPrompt(
                promptArtists.Distinct(StringComparer.OrdinalIgnoreCase).ToList(),
                allTags);

            if (!string.IsNullOrWhiteSpace(prompt))
            {
                var exploreHits = await _lbRadio.ExploreAsync(prompt, mode, sources.ListenBrainzUserToken, ct);
                if (exploreHits.Count >= ExploreMinHits)
                {
                    var unhydratedMbids = exploreHits
                        .Where(r => string.IsNullOrWhiteSpace(r.Title) && !string.IsNullOrEmpty(r.RecordingMbid))
                        .Select(r => r.RecordingMbid)
                        .ToList();
                    if (unhydratedMbids.Count > 0)
                        exploreHits = await _lbRadio.HydrateAsync(exploreHits, ct);

                    rawDiscovery = exploreHits
                        .Where(r => !string.IsNullOrWhiteSpace(r.Title))
                        .Select(r => r.ToTrack())
                        .ToList();
                }
            }
        }

        if (rawDiscovery.Count < ExploreMinHits)
        {
            var artistBuckets = new List<List<LbRecording>>();
            foreach (var mbid in artistMbids)
            {
                var recs = await _lbRadio.ArtistRadioAsync(mbid, mode, maxSimilar: 10, perArtist: 10, ct);
                if (recs.Count > 0) artistBuckets.Add(recs);
            }

            List<LbRecording> tagRecs = [];
            if (allTags.Count > 0)
            {
                bool matchAll = rawTags.Count > 0 && rawTags.Count <= 2 && moodSeeds.Count == 0;
                tagRecs = await _lbRadio.TagRadioAsync(allTags, matchAll, station.Discovery, count: 150, ct);
            }

            var combinedLb = new List<LbRecording>();
            var seenMbids = new HashSet<string>(StringComparer.OrdinalIgnoreCase);

            // Round-robin across artist buckets and tag radio
            int maxLen = Math.Max(
                artistBuckets.Count > 0 ? artistBuckets.Max(b => b.Count) : 0,
                tagRecs.Count);
            for (int i = 0; i < maxLen && combinedLb.Count < 100; i++)
            {
                foreach (var bucket in artistBuckets)
                {
                    if (i < bucket.Count && seenMbids.Add(bucket[i].RecordingMbid))
                        combinedLb.Add(bucket[i]);
                }
                if (i < tagRecs.Count && seenMbids.Add(tagRecs[i].RecordingMbid))
                    combinedLb.Add(tagRecs[i]);
            }

            if (combinedLb.Count > 0)
            {
                var hydrated = await _lbRadio.HydrateAsync(combinedLb, ct);
                foreach (var rec in hydrated)
                {
                    if (!string.IsNullOrWhiteSpace(rec.Title))
                        rawDiscovery.Add(rec.ToTrack());
                }
            }
        }

        if (rawDiscovery.Count < batchSize && sources.FallbackDiscoveryAsync != null)
        {
            foreach (var seed in seeds)
            {
                try
                {
                    var extra = await sources.FallbackDiscoveryAsync(seed, ct);
                    if (extra != null) rawDiscovery.AddRange(extra);
                }
                catch (OperationCanceledException) when (ct.IsCancellationRequested) { throw; }
                catch { }
            }
        }

        // Resolve discovery tracks into playable catalog tracks when resolver callback is provided
        var resolvedDiscovery = await ResolveTracksAsync(rawDiscovery, sources.ResolveTrackAsync, Math.Max(batchSize * 2, 40), ct);

        // 2) Familiar pool from Liked / Local / History
        var familiarCandidates = BuildFamiliarPool(
            sources,
            promptArtists,
            allTags,
            resolvedDiscovery);

        // 3) Era filtering & exclusions
        var famFiltered = FilterByEra(familiarCandidates, station.EraFrom, station.EraTo);
        var discFiltered = FilterByEra(resolvedDiscovery, station.EraFrom, station.EraTo);

        if (sources.ExcludeTrackKeys is { Count: > 0 } excluded)
        {
            famFiltered = famFiltered.Where(t => !IsExcluded(t, excluded)).ToList();
            discFiltered = discFiltered.Where(t => !IsExcluded(t, excluded)).ToList();
        }

        // 4) Dedup keeping familiar over discovery, then LightShuffle
        var (famDeduped, discDeduped) = DeduplicateKeepingFamiliar(famFiltered, discFiltered);
        var famShuffled = LightShuffle(famDeduped);
        var discShuffled = LightShuffle(discDeduped);

        // 5) Seed tracks first when starting
        List<Track>? startingSeeds = null;
        if (isStarting && trackSeeds.Count > 0)
        {
            startingSeeds = [];
            foreach (var ts in trackSeeds)
            {
                var seedTrack = new Track
                {
                    Id = ts.Id,
                    Name = ts.Name,
                    Artists = string.IsNullOrWhiteSpace(ts.ArtistName) ? [] : [new ArtistRef { Name = ts.ArtistName }],
                    Album = string.IsNullOrWhiteSpace(ts.ImageUrl)
                        ? new AlbumRef()
                        : new AlbumRef { Images = [new MediaImage { Url = ts.ImageUrl, Width = 300, Height = 300 }] }
                };

                if (sources.ResolveTrackAsync != null)
                {
                    try
                    {
                        var resolved = await sources.ResolveTrackAsync(seedTrack, ct);
                        if (resolved != null) seedTrack = resolved;
                    }
                    catch (OperationCanceledException) when (ct.IsCancellationRequested) { throw; }
                    catch { }
                }

                if (!string.IsNullOrWhiteSpace(seedTrack.Name))
                    startingSeeds.Add(seedTrack);
            }
        }

        // 6) Bresenham interleave respecting MaxPerArtist = 3 & two-pass non-adjacent spacing
        double famShare = FamiliarShare(station.Discovery);
        var batch = InterleaveMix(famShuffled, discShuffled, famShare, batchSize, startingSeeds);

        if (station.Covers.Count == 0 && batch.Count > 0)
        {
            var covers = batch
                .Select(t => MediaImage.Pick(t.Album.Images, 250)?.Url ?? "")
                .Where(u => !string.IsNullOrEmpty(u))
                .Distinct(StringComparer.Ordinal)
                .Take(4)
                .ToList();
            if (covers.Count > 0)
            {
                station.Covers = covers;
                lock (_storeLock)
                {
                    EnsureLoadedLocked();
                    var saved = _stations.FirstOrDefault(x => string.Equals(x.Id, station.Id, StringComparison.Ordinal));
                    if (saved != null && saved.Covers.Count == 0)
                    {
                        saved.Covers = [.. covers];
                        SaveLocked();
                    }
                }
            }
        }

        return batch;
    }

    private async Task<string> ResolveSeedArtistMbidAsync(
        string? existingMbid,
        string? artistName,
        Func<string, CancellationToken, Task<string?>>? searchArtistMbidAsync,
        CancellationToken ct)
    {
        if (!string.IsNullOrWhiteSpace(existingMbid) && Guid.TryParse(existingMbid.Trim(), out var parsed))
            return parsed.ToString("D");

        if (string.IsNullOrWhiteSpace(artistName)) return "";
        var cleanName = artistName.Trim();

        if (_artistMbidCache.TryGetValue(cleanName, out var cached))
            return cached;

        if (searchArtistMbidAsync == null) return "";

        try
        {
            var found = (await searchArtistMbidAsync(cleanName, ct))?.Trim() ?? "";
            if (Guid.TryParse(found, out var g))
            {
                var norm = g.ToString("D");
                _artistMbidCache[cleanName] = norm;
                return norm;
            }
        }
        catch (OperationCanceledException) when (ct.IsCancellationRequested) { throw; }
        catch { }

        return "";
    }

    private static async Task<List<Track>> ResolveTracksAsync(
        IReadOnlyList<Track> raw,
        Func<Track, CancellationToken, Task<Track?>>? resolveTrackAsync,
        int maxToResolve,
        CancellationToken ct)
    {
        if (raw.Count == 0) return [];
        if (resolveTrackAsync == null) return raw.ToList();

        var subset = raw.Take(maxToResolve).ToList();
        var results = new Track?[subset.Count];
        using var gate = new SemaphoreSlim(4, 4);

        var tasks = subset.Select(async (track, idx) =>
        {
            await gate.WaitAsync(ct);
            try
            {
                var resolved = await resolveTrackAsync(track, ct);
                if (resolved != null)
                {
                    if (resolved.Year <= 0 && track.Year > 0)
                        resolved.Year = track.Year;
                    results[idx] = resolved;
                }
            }
            catch (OperationCanceledException) when (ct.IsCancellationRequested) { throw; }
            catch { }
            finally
            {
                gate.Release();
            }
        });

        await Task.WhenAll(tasks);
        return results.Where(r => r != null).Cast<Track>().ToList();
    }

    private static List<Track> BuildFamiliarPool(
        StationMixSources sources,
        IReadOnlyList<string> seedArtists,
        IReadOnlyList<string> seedTags,
        IReadOnlyList<Track> discoveryTracks)
    {
        var seedArtistSet = seedArtists
            .Select(NormalizeText)
            .Where(s => !string.IsNullOrEmpty(s))
            .ToHashSet(StringComparer.Ordinal);

        var discArtistSet = discoveryTracks
            .Select(PrimaryArtistKey)
            .Where(s => !string.IsNullOrEmpty(s))
            .ToHashSet(StringComparer.Ordinal);

        var seedTagSet = seedTags
            .Select(t => t.Trim().ToLowerInvariant())
            .Where(t => !string.IsNullOrEmpty(t))
            .ToHashSet(StringComparer.Ordinal);

        var scored = new List<(Track Track, int Priority, int Order)>();
        int order = 0;

        void Ingest(IReadOnlyList<Track> list, int sourceBonus)
        {
            foreach (var t in list)
            {
                if (t == null || string.IsNullOrWhiteSpace(t.Name) || t.IsPodcast || t.IsRadio)
                    continue;

                var ak = PrimaryArtistKey(t);
                int score = sourceBonus;

                if (seedArtistSet.Contains(ak))
                    score += 50;
                else if (discArtistSet.Contains(ak))
                    score += 30;

                if (t.Genres.Any(g => seedTagSet.Contains(g.Trim().ToLowerInvariant())))
                    score += 25;

                // If station has artist/tag seeds, keep relevant matches first and allow general familiar fallback
                scored.Add((t, score, order++));
            }
        }

        Ingest(sources.LikedTracks, 10);
        Ingest(sources.LocalTracks, 8);
        Ingest(sources.HistoryTracks, 6);

        return scored
            .OrderByDescending(x => x.Priority)
            .ThenBy(x => x.Order)
            .Select(x => x.Track)
            .ToList();
    }

    private static bool IsExcluded(Track t, IReadOnlySet<string> excluded) =>
        (!string.IsNullOrEmpty(t.Id) && excluded.Contains(t.Id)) ||
        excluded.Contains(TrackDedupKey(t));

    public static string TrackDedupKey(Track t) =>
        $"{NormalizeText(CoreTitle(t.Name))}|{PrimaryArtistKey(t)}";

    private static string PrimaryArtistKey(Track t)
    {
        var first = t.Artists.FirstOrDefault()?.Name;
        if (string.IsNullOrWhiteSpace(first))
            first = t.AlbumArtist;
        if (string.IsNullOrWhiteSpace(first) &&
            !string.Equals(t.ArtistLine, "Unknown Artist", StringComparison.OrdinalIgnoreCase))
        {
            first = t.ArtistLine.Split(',')[0];
        }
        return NormalizeText(first);
    }

    private static string CoreTitle(string? title)
    {
        if (string.IsNullOrWhiteSpace(title)) return "";
        var s = ParenRegex().Replace(title, " ");
        s = BracketRegex().Replace(s, " ");
        s = FeatRegex().Replace(s, " ");
        s = TrailingDashRegex().Replace(s, "");
        s = MultiSpaceRegex().Replace(s, " ").Trim();
        return string.IsNullOrWhiteSpace(s) ? title.Trim() : s;
    }

    private static string NormalizeText(string? text)
    {
        if (string.IsNullOrWhiteSpace(text)) return "";
        var decomposed = text.Normalize(NormalizationForm.FormD);
        var noMarks = new StringBuilder(decomposed.Length);
        foreach (char c in decomposed)
        {
            if (CharUnicodeInfo.GetUnicodeCategory(c) != UnicodeCategory.NonSpacingMark)
                noMarks.Append(c);
        }

        var folded = noMarks.ToString().Normalize(NormalizationForm.FormC).ToLowerInvariant();
        var sb = new StringBuilder(folded.Length);
        foreach (char c in folded)
        {
            if (c is '\'' or '\u2019' or '\u2018' or '`') continue;
            sb.Append(char.IsLetterOrDigit(c) ? c : ' ');
        }
        return MultiSpaceRegex().Replace(sb.ToString(), " ").Trim();
    }

    private static CustomStation NormalizeStation(CustomStation s)
    {
        if (string.IsNullOrWhiteSpace(s.Id))
            s.Id = Guid.NewGuid().ToString("N")[..8];
        s.Name = (s.Name ?? "").Trim();
        s.Discovery = Math.Clamp(s.Discovery, 0.0, 1.0);
        s.Seeds = (s.Seeds ?? []).Take(MaxSeeds).ToList();
        s.Covers = (s.Covers ?? []).Where(c => !string.IsNullOrWhiteSpace(c)).Take(4).ToList();
        return s;
    }

    private static CustomStation CloneStation(CustomStation src) => new()
    {
        Id = src.Id,
        Name = src.Name,
        Seeds = src.Seeds.Select(s => new StationSeed
        {
            Kind = s.Kind,
            Id = s.Id,
            Mbid = s.Mbid,
            Name = s.Name,
            ArtistName = s.ArtistName,
            ImageUrl = s.ImageUrl
        }).ToList(),
        Discovery = src.Discovery,
        EraFrom = src.EraFrom,
        EraTo = src.EraTo,
        CreatedUnix = src.CreatedUnix,
        UpdatedUnix = src.UpdatedUnix,
        Covers = [.. src.Covers]
    };

    [GeneratedRegex(@"\s+")]
    private static partial Regex MultiSpaceRegex();

    [GeneratedRegex(@"\([^)]*\)")]
    private static partial Regex ParenRegex();

    [GeneratedRegex(@"\[[^\]]*\]")]
    private static partial Regex BracketRegex();

    [GeneratedRegex(@"\b(?:feat\.?|ft\.?|featuring)\b.*$", RegexOptions.IgnoreCase)]
    private static partial Regex FeatRegex();

    [GeneratedRegex(@"\s+[-\u2013\u2014]\s+.*$")]
    private static partial Regex TrailingDashRegex();
}
