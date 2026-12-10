using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Threading;
using System.Threading.Tasks;
using OmniTune.Core.Models;
using OmniTune.Core.Storage;

namespace OmniTune.Services.Analytics;

public sealed class SmartListsCacheData
{
    public int Version { get; set; } = 1;
    public long BuiltAtUnix { get; set; }
    public int Day { get; set; }
    public int StreamCount { get; set; }
    public int LikedCount { get; set; }
    public List<SmartMix> Mixes { get; set; } = [];
}

public sealed class SmartListsInput
{
    public IReadOnlyList<ListeningEvent> Events { get; init; } = [];
    public IReadOnlyList<Track> LikedTracks { get; init; } = [];
    public IReadOnlyList<Track>? LibraryTracks { get; init; }
    public Func<Track, bool>? IsExcluded { get; init; }
    public Func<Track, IReadOnlyList<string>, CancellationToken, Task<List<Track>>>? FetchSimilarAsync { get; init; }
}

/// <summary>
/// Builds and caches ShadeTube 0.14.5's 7 personalized SmartMix types:
/// Mix 1..3 (session co-occurrence + Efraimidis-Spirakis WeightedPick + radio fresh interleaving),
/// Month, Discoveries, Rediscover, Forgotten, Best, and Year:&lt;YYYY&gt;.
/// </summary>
public sealed class SmartListsService
{
    public const long RebuildThrottleSec = 20 * 60;

    public const int MixCount = 3;
    public const int MixMinLeadStreams = 5;
    public const int MixSessionGapSec = 30 * 60;
    public const int MixHistoryDays = 730;
    public const int MixMaxArtistsPerSession = 5;
    public const int MixMaxNeighborArtists = 4;
    public const double MixRecencyHalfLifeDays = 365.0;
    public const int MixMinFamiliar = 10;
    public const int MixMaxFamiliar = 30;
    public const int MixMaxPerArtist = 12;
    public const int MixMaxFreshFetch = 50;
    public const int MixMaxFreshInterleaved = 15;
    public const int MixFreshEveryNFamiliar = 2;

    public const int MonthDays = 30;
    public const int MonthMinStreams = 2;
    public const int MonthMaxTracks = 50;
    public const int MonthMinTracks = 8;

    public const int DiscoveriesDays = 30;
    public const int DiscoveriesMinStreams = 2;
    public const int DiscoveriesMaxTracks = 50;
    public const int DiscoveriesMinTracks = 5;

    public const int RediscoverMinStreams = 4;
    public const int RediscoverMinAgeDays = 90;
    public const int RediscoverMaxTracks = 50;
    public const int RediscoverMinTracks = 8;

    public const int ForgottenMinAgeDays = 60;
    public const int ForgottenMaxTracks = 50;
    public const int ForgottenMinTracks = 8;

    public const int BestMinStreams = 3;
    public const double BestHalfLifeDays = 365.0;
    public const int BestMaxTracks = 100;
    public const int BestMinTracks = 8;

    public const int YearMinSongs = 10;
    public const int YearMaxCount = 6;
    public const int YearMaxTracks = 50;

    private sealed class SongStats
    {
        public required string SongKey;
        public required Track Track;
        public required string ArtistKey;
        public required string ArtistDisplay;
        public required string ArtistId;
        public int TotalStreams;
        public long TotalPlayedMs;
        public long FirstPlayedUnix;
        public long LastPlayedUnix;
        public int Streams30d;
        public long PlayedMs30d;
        public double DecayedScore365;
        public List<long> StreamTimestamps = [];
        public Dictionary<int, (int Streams, long PlayedMs)> ByYear = [];
    }

    private sealed class ArtistStats
    {
        public required string ArtistKey;
        public string DisplayName = "";
        public string ArtistId = "";
        public int Streams730d;
        public double Decayed730d;
        public Dictionary<string, double> CoOccurrence = new(StringComparer.Ordinal);
        public List<SongStats> Songs = [];
    }

    private sealed class MixSkeleton
    {
        public required SmartMix Mix;
        public required List<Track> Familiar;
        public Track? SeedTrack;
        public List<string> ClusterArtists = [];
    }

    private readonly object _lock = new();
    private readonly SemaphoreSlim _buildGate = new(1, 1);
    private SmartListsCacheData _cache = new();

    public string? AccountId { get; private set; }
    public string CacheFilePath => AppPaths.AccountFile(AccountId, "smart-lists.json");
    public List<SmartMix> Mixes
    {
        get { lock (_lock) return [.. _cache.Mixes]; }
    }
    public long LastBuiltUnix
    {
        get { lock (_lock) return _cache.BuiltAtUnix; }
    }

    public event Action? OnChanged;

    public SmartListsService(string? accountId = null)
    {
        AccountId = accountId;
        LoadCache();
    }

    public void SwitchAccount(string? accountId)
    {
        lock (_lock)
        {
            AccountId = accountId;
            _cache = new SmartListsCacheData();
        }
        LoadCache();
        OnChanged?.Invoke();
    }

    public void LoadCache()
    {
        var path = CacheFilePath;
        var loaded = File.Exists(path)
            ? SafeStorage.ReadJson<SmartListsCacheData>(path)
            : new SmartListsCacheData();
        loaded.Mixes ??= [];
        lock (_lock) _cache = loaded;
    }

    public void ClearCache()
    {
        lock (_lock) _cache = new SmartListsCacheData();
        try
        {
            if (File.Exists(CacheFilePath)) File.Delete(CacheFilePath);
        }
        catch { }
        OnChanged?.Invoke();
    }

    public SmartMix? GetMix(string id)
    {
        if (string.IsNullOrWhiteSpace(id)) return null;
        lock (_lock)
            return _cache.Mixes.FirstOrDefault(m => string.Equals(m.Id, id, StringComparison.OrdinalIgnoreCase));
    }

    public bool NeedsRebuild(int currentStreamCount, int currentLikedCount, long? nowUnix = null)
    {
        long now = nowUnix ?? DateTimeOffset.UtcNow.ToUnixTimeSeconds();
        int today = GetDayNumber(now);
        lock (_lock)
        {
            if (_cache.BuiltAtUnix <= 0) return true;
            if (_cache.Day != today) return true;
            bool countsChanged = _cache.StreamCount != currentStreamCount || _cache.LikedCount != currentLikedCount;
            if (!countsChanged) return false;
            return (now - _cache.BuiltAtUnix) >= RebuildThrottleSec;
        }
    }

    public async Task<List<SmartMix>> GetOrBuildAsync(
        SmartListsInput input,
        bool force = false,
        CancellationToken ct = default)
    {
        long now = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
        var streams = FilterStreams(input.Events);
        int streamCount = streams.Count;
        int likedCount = input.LikedTracks.Count;

        if (!force && !NeedsRebuild(streamCount, likedCount, now))
            return Mixes;

        await _buildGate.WaitAsync(ct).ConfigureAwait(false);
        try
        {
            now = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
            if (!force && !NeedsRebuild(streamCount, likedCount, now))
                return Mixes;

            var (mixes, skeletons, knownIds, knownKeys) = BuildCore(streams, input, now);

            // Fetch radio/similar fresh tracks for Mix 1..3 if callback is supplied
            if (input.FetchSimilarAsync != null && skeletons.Count > 0)
            {
                foreach (var sk in skeletons)
                {
                    ct.ThrowIfCancellationRequested();
                    if (sk.SeedTrack == null) continue;
                    try
                    {
                        var candidates = await input.FetchSimilarAsync(sk.SeedTrack, sk.ClusterArtists, ct).ConfigureAwait(false);
                        if (candidates == null || candidates.Count == 0) continue;

                        var fresh = PickFreshCandidates(candidates, sk.Familiar, knownIds, knownKeys, input.IsExcluded);
                        if (fresh.Count > 0)
                            InterleaveFreshTracks(sk.Mix, sk.Familiar, fresh);
                    }
                    catch (OperationCanceledException) { throw; }
                    catch { }
                }
            }

            var newCache = new SmartListsCacheData
            {
                Version = 1,
                BuiltAtUnix = now,
                Day = GetDayNumber(now),
                StreamCount = streamCount,
                LikedCount = likedCount,
                Mixes = mixes
            };

            lock (_lock) _cache = newCache;
            SafeStorage.WriteJson(CacheFilePath, newCache);
            OnChanged?.Invoke();
            return [.. mixes];
        }
        finally
        {
            _buildGate.Release();
        }
    }

    public List<SmartMix> BuildAllSync(SmartListsInput input, long? nowUnix = null)
    {
        long now = nowUnix ?? DateTimeOffset.UtcNow.ToUnixTimeSeconds();
        var streams = FilterStreams(input.Events);
        var (mixes, _, _, _) = BuildCore(streams, input, now);
        return mixes;
    }

    // ---- Core Builders ------------------------------------------------------------------------------------

    private static List<ListeningEvent> FilterStreams(IReadOnlyList<ListeningEvent> events)
    {
        var streams = new List<ListeningEvent>(events.Count);
        foreach (var ev in events)
        {
            if (ev.StartedAtUnix <= 0 || string.IsNullOrWhiteSpace(ev.TrackName)) continue;
            if (AnalyticsService.CountsAsStream(ev.PlayedMs, ev.DurationMs))
                streams.Add(ev);
        }
        streams.Sort((a, b) => a.StartedAtUnix.CompareTo(b.StartedAtUnix));
        return streams;
    }

    private (
        List<SmartMix> Mixes,
        List<MixSkeleton> Skeletons,
        HashSet<string> KnownIds,
        HashSet<string> KnownSongKeys)
    BuildCore(List<ListeningEvent> streams, SmartListsInput input, long nowUnix)
    {
        int today = GetDayNumber(nowUnix);
        long cutoff30d = nowUnix - MonthDays * 86400L;
        long cutoff90d = nowUnix - RediscoverMinAgeDays * 86400L;
        long cutoff60d = nowUnix - ForgottenMinAgeDays * 86400L;
        long cutoff730d = nowUnix - MixHistoryDays * 86400L;

        // Index known library & liked tracks for metadata enrichment
        var libById = new Dictionary<string, Track>(StringComparer.Ordinal);
        var libBySongKey = new Dictionary<string, Track>(StringComparer.Ordinal);
        var libByArtistKey = new Dictionary<string, List<Track>>(StringComparer.Ordinal);

        void IndexKnownTrack(Track t)
        {
            if (string.IsNullOrWhiteSpace(t.Name)) return;
            var sk = RuleListsService.FoldSongKey(t.Name, RuleListsService.PrimaryArtist(t.ArtistLine));
            if (!string.IsNullOrEmpty(t.Id)) libById.TryAdd(t.Id, t);
            if (!string.IsNullOrEmpty(sk)) libBySongKey.TryAdd(sk, t);
            var ak = RuleListsService.FoldText(RuleListsService.PrimaryArtist(t.ArtistLine));
            if (!string.IsNullOrEmpty(ak))
            {
                if (!libByArtistKey.TryGetValue(ak, out var alist)) libByArtistKey[ak] = alist = [];
                if (!alist.Any(x => (!string.IsNullOrEmpty(t.Id) && x.Id == t.Id) ||
                    RuleListsService.FoldSongKey(x.Name, RuleListsService.PrimaryArtist(x.ArtistLine)) == sk))
                {
                    alist.Add(t);
                }
            }
        }

        foreach (var t in input.LikedTracks) IndexKnownTrack(t);
        if (input.LibraryTracks != null)
            foreach (var t in input.LibraryTracks) IndexKnownTrack(t);

        // Aggregate streams by song
        var songMap = new Dictionary<string, SongStats>(StringComparer.Ordinal);
        var knownIds = new HashSet<string>(StringComparer.Ordinal);
        var knownSongKeys = new HashSet<string>(StringComparer.Ordinal);
        var artistStatsMap = new Dictionary<string, ArtistStats>(StringComparer.Ordinal);

        var sessionEvents730d = new List<(long Ts, string ArtistKey, string ArtistDisplay, string ArtistId)>();

        foreach (var ev in streams)
        {
            var primaryArtist = RuleListsService.PrimaryArtist(ev.ArtistName);
            var songKey = RuleListsService.FoldSongKey(ev.TrackName, primaryArtist);
            if (string.IsNullOrEmpty(songKey)) continue;

            var artistKey = RuleListsService.FoldText(primaryArtist);
            if (!string.IsNullOrEmpty(ev.TrackId)) knownIds.Add(ev.TrackId);
            knownSongKeys.Add(songKey);

            if (!songMap.TryGetValue(songKey, out var ss))
            {
                Track? libHit = (!string.IsNullOrEmpty(ev.TrackId) && libById.TryGetValue(ev.TrackId, out var byId)) ? byId
                    : (libBySongKey.TryGetValue(songKey, out var bySk) ? bySk : null);

                Track rep = libHit != null ? libHit.Clone() : new Track
                {
                    Id = !string.IsNullOrEmpty(ev.TrackId) ? ev.TrackId : $"history:{songKey}",
                    Name = ev.TrackName,
                    Artists = [new ArtistRef { Id = ev.ArtistId, Name = ev.ArtistName }],
                    Album = new AlbumRef
                    {
                        Id = ev.AlbumId,
                        Name = ev.AlbumName,
                        Images = string.IsNullOrEmpty(ev.CoverUrl) ? [] : [new MediaImage { Url = ev.CoverUrl, Width = 300, Height = 300 }]
                    },
                    DurationMs = ev.DurationMs,
                    AddedAt = ev.StartedAtUnix
                };

                if (rep.Album.Images.Count == 0 && !string.IsNullOrEmpty(ev.CoverUrl))
                    rep.Album.Images.Add(new MediaImage { Url = ev.CoverUrl, Width = 300, Height = 300 });

                ss = new SongStats
                {
                    SongKey = songKey,
                    Track = rep,
                    ArtistKey = artistKey,
                    ArtistDisplay = string.IsNullOrWhiteSpace(primaryArtist) ? "Unknown Artist" : primaryArtist,
                    ArtistId = !string.IsNullOrEmpty(rep.Artists.FirstOrDefault()?.Id) ? rep.Artists[0].Id : ev.ArtistId
                };
                songMap[songKey] = ss;
            }
            else if (ss.Track.Album.Images.Count == 0 && !string.IsNullOrEmpty(ev.CoverUrl))
            {
                ss.Track.Album.Images.Add(new MediaImage { Url = ev.CoverUrl, Width = 300, Height = 300 });
            }

            if (input.IsExcluded != null && input.IsExcluded(ss.Track))
                continue;

            ss.TotalStreams++;
            ss.TotalPlayedMs += ev.PlayedMs;
            ss.StreamTimestamps.Add(ev.StartedAtUnix);

            if (ss.FirstPlayedUnix == 0 || ev.StartedAtUnix < ss.FirstPlayedUnix)
                ss.FirstPlayedUnix = ev.StartedAtUnix;
            if (ev.StartedAtUnix > ss.LastPlayedUnix)
                ss.LastPlayedUnix = ev.StartedAtUnix;

            if (ev.StartedAtUnix >= cutoff30d)
            {
                ss.Streams30d++;
                ss.PlayedMs30d += ev.PlayedMs;
            }

            double ageDays = Math.Max(0.0, (nowUnix - ev.StartedAtUnix) / 86400.0);
            ss.DecayedScore365 += Math.Pow(0.5, ageDays / BestHalfLifeDays);

            int localYear = DateTimeOffset.FromUnixTimeSeconds(ev.StartedAtUnix).ToLocalTime().Year;
            if (ss.ByYear.TryGetValue(localYear, out var ycur))
                ss.ByYear[localYear] = (ycur.Streams + 1, ycur.PlayedMs + ev.PlayedMs);
            else
                ss.ByYear[localYear] = (1, ev.PlayedMs);

            if (ev.StartedAtUnix >= cutoff730d && !string.IsNullOrEmpty(artistKey))
            {
                sessionEvents730d.Add((ev.StartedAtUnix, artistKey, ss.ArtistDisplay, ss.ArtistId));
            }
        }

        // Link songs to ArtistStats for Mix 1..3
        foreach (var ss in songMap.Values)
        {
            if (string.IsNullOrEmpty(ss.ArtistKey) || ss.TotalStreams == 0) continue;
            if (!artistStatsMap.TryGetValue(ss.ArtistKey, out var ast))
            {
                ast = new ArtistStats
                {
                    ArtistKey = ss.ArtistKey,
                    DisplayName = ss.ArtistDisplay,
                    ArtistId = ss.ArtistId
                };
                artistStatsMap[ss.ArtistKey] = ast;
            }
            if (string.IsNullOrEmpty(ast.ArtistId) && !string.IsNullOrEmpty(ss.ArtistId))
                ast.ArtistId = ss.ArtistId;
            ast.Songs.Add(ss);

            foreach (var ts in ss.StreamTimestamps)
            {
                if (ts >= cutoff730d)
                {
                    ast.Streams730d++;
                    double ageDays = Math.Max(0.0, (nowUnix - ts) / 86400.0);
                    ast.Decayed730d += Math.Pow(0.5, ageDays / MixRecencyHalfLifeDays);
                }
            }
        }

        // Build 30-min session co-occurrence graph across 730 days (max 5 artists/session)
        BuildSessionCoOccurrenceGraph(sessionEvents730d, artistStatsMap);

        var mixes = new List<SmartMix>();
        var skeletons = new List<MixSkeleton>();

        // 1. Mix 1..3
        var claimedArtists = new HashSet<string>(StringComparer.Ordinal);
        var leadCandidates = artistStatsMap.Values
            .Where(a => a.Streams730d >= MixMinLeadStreams)
            .OrderByDescending(a => a.Decayed730d)
            .ThenByDescending(a => a.Streams730d)
            .ToList();

        int mixNumber = 1;
        foreach (var lead in leadCandidates)
        {
            if (mixNumber > MixCount) break;
            if (claimedArtists.Contains(lead.ArtistKey)) continue;

            // Gather up to 4 disjoint neighbor artists from co-occurrence graph
            var clusterKeys = new List<string> { lead.ArtistKey };
            var neighbors = lead.CoOccurrence
                .Where(kv => !claimedArtists.Contains(kv.Key) && kv.Key != lead.ArtistKey && artistStatsMap.ContainsKey(kv.Key))
                .OrderByDescending(kv => kv.Value)
                .ThenByDescending(kv => artistStatsMap[kv.Key].Decayed730d)
                .Take(MixMaxNeighborArtists)
                .Select(kv => kv.Key)
                .ToList();
            clusterKeys.AddRange(neighbors);

            // Build familiar track candidates across cluster artists (history songs + library bonus tracks)
            var familiarPool = new List<(Track Track, string ArtistKey, double Weight, int Streams)>();
            var seenClusterSongs = new HashSet<string>(StringComparer.Ordinal);
            int totalClusterStreams = 0;

            foreach (var ak in clusterKeys)
            {
                if (!artistStatsMap.TryGetValue(ak, out var ast)) continue;
                totalClusterStreams += ast.Streams730d;
                foreach (var ss in ast.Songs)
                {
                    if (input.IsExcluded != null && input.IsExcluded(ss.Track)) continue;
                    if (seenClusterSongs.Add(ss.SongKey))
                    {
                        double w = Math.Max(0.05, ss.DecayedScore365);
                        familiarPool.Add((ss.Track.Clone(), ak, w, ss.TotalStreams));
                    }
                }
                if (libByArtistKey.TryGetValue(ak, out var extraTracks))
                {
                    foreach (var lt in extraTracks)
                    {
                        if (input.IsExcluded != null && input.IsExcluded(lt)) continue;
                        var sk = RuleListsService.FoldSongKey(lt.Name, RuleListsService.PrimaryArtist(lt.ArtistLine));
                        if (!string.IsNullOrEmpty(sk) && seenClusterSongs.Add(sk))
                            familiarPool.Add((lt.Clone(), ak, 0.25, 0));
                    }
                }
            }

            if (familiarPool.Count == 0) continue;

            var rng = CreateDailyRng(today, $"mix:{mixNumber}:{lead.ArtistKey}");
            int desiredFamiliar = Math.Clamp(familiarPool.Count, MixMinFamiliar, MixMaxFamiliar);

            // Rank all familiar tracks with Efraimidis-Spirakis WeightedPick, then enforce max 12/artist
            var rankedFamiliar = WeightedPick(
                familiarPool,
                familiarPool.Select(x => x.Weight).ToList(),
                familiarPool.Count,
                rng);

            var pickedFamiliar = new List<Track>(desiredFamiliar);
            var perArtistCounts = new Dictionary<string, int>(StringComparer.Ordinal);
            foreach (var cand in rankedFamiliar)
            {
                if (pickedFamiliar.Count >= desiredFamiliar) break;
                int curCount = perArtistCounts.GetValueOrDefault(cand.ArtistKey, 0);
                if (curCount >= MixMaxPerArtist) continue;
                perArtistCounts[cand.ArtistKey] = curCount + 1;
                pickedFamiliar.Add(cand.Track);
            }

            if (pickedFamiliar.Count < 5) continue;

            // Claim lead & selected neighbor artists so Mix 1..3 remain disjoint
            foreach (var ak in clusterKeys)
                claimedArtists.Add(ak);

            var spacedFamiliar = SpaceByArtist(pickedFamiliar);
            var artistNames = clusterKeys
                .Where(k => artistStatsMap.ContainsKey(k))
                .Select(k => artistStatsMap[k].DisplayName)
                .Distinct(StringComparer.OrdinalIgnoreCase)
                .ToList();

            var mix = new SmartMix
            {
                Id = $"mix:{mixNumber}",
                Kind = SmartMixKind.Mix,
                Number = mixNumber,
                Name = $"Daily Mix {mixNumber}",
                Subtitle = string.Join(", ", artistNames.Take(4)),
                Tracks = [.. spacedFamiliar],
                FreshFlags = Enumerable.Repeat(false, spacedFamiliar.Count).ToList(),
                Artists = artistNames,
                SeedTrackId = spacedFamiliar[0].Id,
                SeedArtistId = lead.ArtistId,
                Streams = totalClusterStreams,
                Day = today
            };

            mixes.Add(mix);
            skeletons.Add(new MixSkeleton
            {
                Mix = mix,
                Familiar = spacedFamiliar,
                SeedTrack = spacedFamiliar[0],
                ClusterArtists = artistNames
            });
            mixNumber++;
        }

        // 2. Month (Last 30 days, >= 2 streams, max 50, min 8)
        var monthSongs = songMap.Values
            .Where(s => s.Streams30d >= MonthMinStreams)
            .OrderByDescending(s => s.Streams30d)
            .ThenByDescending(s => s.PlayedMs30d)
            .ThenByDescending(s => s.LastPlayedUnix)
            .Take(MonthMaxTracks)
            .ToList();

        if (monthSongs.Count >= MonthMinTracks)
        {
            var tracks = SpaceByArtist(monthSongs.Select(s => s.Track.Clone()).ToList());
            mixes.Add(new SmartMix
            {
                Id = "month",
                Kind = SmartMixKind.Month,
                Name = "This Month",
                Subtitle = "Tracks on heavy rotation over the last 30 days",
                Tracks = tracks,
                FreshFlags = Enumerable.Repeat(false, tracks.Count).ToList(),
                Artists = tracks.Select(t => RuleListsService.PrimaryArtist(t.ArtistLine)).Distinct(StringComparer.OrdinalIgnoreCase).Take(6).ToList(),
                Streams = monthSongs.Sum(s => s.Streams30d),
                Day = today
            });
        }

        // 3. Discoveries (First played in last 30 days & >= 2 streams, max 50, min 5)
        var discSongs = songMap.Values
            .Where(s => s.FirstPlayedUnix >= cutoff30d && s.TotalStreams >= DiscoveriesMinStreams)
            .OrderByDescending(s => s.TotalStreams)
            .ThenByDescending(s => s.FirstPlayedUnix)
            .Take(DiscoveriesMaxTracks)
            .ToList();

        if (discSongs.Count >= DiscoveriesMinTracks)
        {
            var tracks = discSongs.Select(s => s.Track.Clone()).ToList();
            mixes.Add(new SmartMix
            {
                Id = "discoveries",
                Kind = SmartMixKind.Discoveries,
                Name = "Discoveries",
                Subtitle = "New favorites you first played in the last 30 days",
                Tracks = tracks,
                FreshFlags = Enumerable.Repeat(false, tracks.Count).ToList(),
                Artists = tracks.Select(t => RuleListsService.PrimaryArtist(t.ArtistLine)).Distinct(StringComparer.OrdinalIgnoreCase).Take(6).ToList(),
                Streams = discSongs.Sum(s => s.TotalStreams),
                Day = today
            });
        }

        // 4. Rediscover (>= 4 streams & last played > 90d ago, daily weighted sample up to 50, min 8)
        var rediscoverPool = songMap.Values
            .Where(s => s.TotalStreams >= RediscoverMinStreams && s.LastPlayedUnix > 0 && s.LastPlayedUnix < cutoff90d)
            .ToList();

        if (rediscoverPool.Count >= RediscoverMinTracks)
        {
            var rng = CreateDailyRng(today, "rediscover");
            var weights = rediscoverPool.Select(s => Math.Max(1.0, (double)s.TotalStreams)).ToList();
            var picked = WeightedPick(rediscoverPool, weights, Math.Min(RediscoverMaxTracks, rediscoverPool.Count), rng);
            var tracks = SpaceByArtist(picked.Select(s => s.Track.Clone()).ToList());
            mixes.Add(new SmartMix
            {
                Id = "rediscover",
                Kind = SmartMixKind.Rediscover,
                Name = "Rediscover",
                Subtitle = "Favorites you haven't played in over 90 days",
                Tracks = tracks,
                FreshFlags = Enumerable.Repeat(false, tracks.Count).ToList(),
                Artists = tracks.Select(t => RuleListsService.PrimaryArtist(t.ArtistLine)).Distinct(StringComparer.OrdinalIgnoreCase).Take(6).ToList(),
                Streams = picked.Sum(s => s.TotalStreams),
                Day = today
            });
        }

        // 5. Forgotten (Liked songs with 0 streams or 1 stream >= 60d ago, daily seeded shuffle, max 50, min 8)
        var forgottenPool = new List<Track>();
        var seenForgottenKeys = new HashSet<string>(StringComparer.Ordinal);
        var seenForgottenIds = new HashSet<string>(StringComparer.Ordinal);

        foreach (var lt in input.LikedTracks)
        {
            if (string.IsNullOrWhiteSpace(lt.Name)) continue;
            if (input.IsExcluded != null && input.IsExcluded(lt)) continue;

            var sk = RuleListsService.FoldSongKey(lt.Name, RuleListsService.PrimaryArtist(lt.ArtistLine));
            if (!string.IsNullOrEmpty(lt.Id) && !seenForgottenIds.Add(lt.Id)) continue;
            if (!string.IsNullOrEmpty(sk) && !seenForgottenKeys.Add(sk)) continue;

            int streamCount = 0;
            long lastPlayed = 0;
            if (!string.IsNullOrEmpty(sk) && songMap.TryGetValue(sk, out var ss))
            {
                streamCount = ss.TotalStreams;
                lastPlayed = ss.LastPlayedUnix;
            }

            if (streamCount == 0 || (streamCount == 1 && lastPlayed > 0 && lastPlayed <= cutoff60d))
                forgottenPool.Add(lt.Clone());
        }

        if (forgottenPool.Count >= ForgottenMinTracks)
        {
            var rng = CreateDailyRng(today, "forgotten");
            ShuffleInPlace(forgottenPool, rng);
            var tracks = forgottenPool.Take(ForgottenMaxTracks).ToList();
            mixes.Add(new SmartMix
            {
                Id = "forgotten",
                Kind = SmartMixKind.Forgotten,
                Name = "Forgotten Favorites",
                Subtitle = "Liked songs waiting to be revisited",
                Tracks = tracks,
                FreshFlags = Enumerable.Repeat(false, tracks.Count).ToList(),
                Artists = tracks.Select(t => RuleListsService.PrimaryArtist(t.ArtistLine)).Distinct(StringComparer.OrdinalIgnoreCase).Take(6).ToList(),
                Streams = tracks.Count,
                Day = today
            });
        }

        // 6. Best (>= 3 streams, 1-year half-life decayed score, max 100, min 8)
        var bestSongs = songMap.Values
            .Where(s => s.TotalStreams >= BestMinStreams)
            .OrderByDescending(s => s.DecayedScore365)
            .ThenByDescending(s => s.TotalStreams)
            .ThenByDescending(s => s.TotalPlayedMs)
            .Take(BestMaxTracks)
            .ToList();

        if (bestSongs.Count >= BestMinTracks)
        {
            var tracks = bestSongs.Select(s => s.Track.Clone()).ToList();
            mixes.Add(new SmartMix
            {
                Id = "best",
                Kind = SmartMixKind.Best,
                Name = "All-Time Best",
                Subtitle = "Your top tracks weighted by recency and play count",
                Tracks = tracks,
                FreshFlags = Enumerable.Repeat(false, tracks.Count).ToList(),
                Artists = tracks.Select(t => RuleListsService.PrimaryArtist(t.ArtistLine)).Distinct(StringComparer.OrdinalIgnoreCase).Take(6).ToList(),
                Streams = bestSongs.Sum(s => s.TotalStreams),
                Day = today
            });
        }

        // 7. Year:<YYYY> (newest up to 6 years with >= 10 songs, max 50)
        var years = songMap.Values
            .SelectMany(s => s.ByYear.Select(kv => (Year: kv.Key, Song: s, kv.Value.Streams, kv.Value.PlayedMs)))
            .GroupBy(x => x.Year)
            .Where(g => g.Count() >= YearMinSongs)
            .OrderByDescending(g => g.Key)
            .Take(YearMaxCount);

        foreach (var yg in years)
        {
            int year = yg.Key;
            var yearSongs = yg
                .OrderByDescending(x => x.Streams)
                .ThenByDescending(x => x.PlayedMs)
                .Take(YearMaxTracks)
                .ToList();

            var tracks = yearSongs.Select(x => x.Song.Track.Clone()).ToList();
            mixes.Add(new SmartMix
            {
                Id = $"year:{year}",
                Kind = SmartMixKind.Year,
                Number = year,
                Name = $"Top Songs {year}",
                Subtitle = $"Your most played songs from {year}",
                Tracks = tracks,
                FreshFlags = Enumerable.Repeat(false, tracks.Count).ToList(),
                Artists = tracks.Select(t => RuleListsService.PrimaryArtist(t.ArtistLine)).Distinct(StringComparer.OrdinalIgnoreCase).Take(6).ToList(),
                Streams = yearSongs.Sum(x => x.Streams),
                Day = today
            });
        }

        return (mixes, skeletons, knownIds, knownSongKeys);
    }

    private static void BuildSessionCoOccurrenceGraph(
        List<(long Ts, string ArtistKey, string ArtistDisplay, string ArtistId)> events730d,
        Dictionary<string, ArtistStats> artistMap)
    {
        if (events730d.Count < 2) return;

        var sessionArtists = new HashSet<string>(StringComparer.Ordinal);
        long prevTs = events730d[0].Ts;
        sessionArtists.Add(events730d[0].ArtistKey);

        void FlushSession()
        {
            if (sessionArtists.Count is >= 2 and <= MixMaxArtistsPerSession)
            {
                var list = sessionArtists.ToList();
                double edgeWeight = 1.0 / (list.Count - 1);
                for (int i = 0; i < list.Count; i++)
                {
                    if (!artistMap.TryGetValue(list[i], out var a)) continue;
                    for (int j = i + 1; j < list.Count; j++)
                    {
                        if (!artistMap.TryGetValue(list[j], out var b)) continue;
                        a.CoOccurrence[b.ArtistKey] = a.CoOccurrence.GetValueOrDefault(b.ArtistKey) + edgeWeight;
                        b.CoOccurrence[a.ArtistKey] = b.CoOccurrence.GetValueOrDefault(a.ArtistKey) + edgeWeight;
                    }
                }
            }
            sessionArtists.Clear();
        }

        for (int i = 1; i < events730d.Count; i++)
        {
            var (ts, ak, _, _) = events730d[i];
            if (ts - prevTs > MixSessionGapSec)
                FlushSession();
            sessionArtists.Add(ak);
            prevTs = ts;
        }
        FlushSession();
    }

    private static List<Track> PickFreshCandidates(
        List<Track> candidates,
        List<Track> familiar,
        HashSet<string> knownIds,
        HashSet<string> knownSongKeys,
        Func<Track, bool>? isExcluded)
    {
        var famIds = familiar.Where(t => !string.IsNullOrEmpty(t.Id)).Select(t => t.Id).ToHashSet(StringComparer.Ordinal);
        var famKeys = familiar.Select(t => RuleListsService.FoldSongKey(t.Name, RuleListsService.PrimaryArtist(t.ArtistLine))).ToHashSet(StringComparer.Ordinal);
        var seenFreshIds = new HashSet<string>(StringComparer.Ordinal);
        var seenFreshKeys = new HashSet<string>(StringComparer.Ordinal);
        var fresh = new List<Track>();

        foreach (var cand in candidates)
        {
            if (fresh.Count >= MixMaxFreshFetch) break;
            if (string.IsNullOrWhiteSpace(cand.Name)) continue;
            if (isExcluded != null && isExcluded(cand)) continue;

            var sk = RuleListsService.FoldSongKey(cand.Name, RuleListsService.PrimaryArtist(cand.ArtistLine));
            if (!string.IsNullOrEmpty(cand.Id) && (knownIds.Contains(cand.Id) || famIds.Contains(cand.Id) || !seenFreshIds.Add(cand.Id)))
                continue;
            if (!string.IsNullOrEmpty(sk) && (knownSongKeys.Contains(sk) || famKeys.Contains(sk) || !seenFreshKeys.Add(sk)))
                continue;

            fresh.Add(cand.Clone());
        }
        return SpaceByArtist(fresh);
    }

    private static void InterleaveFreshTracks(SmartMix mix, List<Track> familiar, List<Track> freshPool)
    {
        var remainingFresh = freshPool.ToList();
        var merged = new List<Track>(familiar.Count + MixMaxFreshInterleaved);
        var flags = new List<bool>(familiar.Count + MixMaxFreshInterleaved);
        int freshUsed = 0;

        for (int i = 0; i < familiar.Count; i++)
        {
            merged.Add(familiar[i]);
            flags.Add(false);

            if ((i + 1) % MixFreshEveryNFamiliar == 0 && freshUsed < MixMaxFreshInterleaved && remainingFresh.Count > 0)
            {
                string prevArtist = RuleListsService.FoldText(RuleListsService.PrimaryArtist(merged[^1].ArtistLine));
                string nextArtist = i + 1 < familiar.Count
                    ? RuleListsService.FoldText(RuleListsService.PrimaryArtist(familiar[i + 1].ArtistLine))
                    : "";

                int pickIdx = remainingFresh.FindIndex(f =>
                {
                    var fa = RuleListsService.FoldText(RuleListsService.PrimaryArtist(f.ArtistLine));
                    return fa != prevArtist && fa != nextArtist;
                });
                if (pickIdx < 0)
                {
                    pickIdx = remainingFresh.FindIndex(f =>
                        RuleListsService.FoldText(RuleListsService.PrimaryArtist(f.ArtistLine)) != prevArtist);
                }
                if (pickIdx < 0) pickIdx = 0;

                merged.Add(remainingFresh[pickIdx]);
                flags.Add(true);
                remainingFresh.RemoveAt(pickIdx);
                freshUsed++;
            }
        }

        mix.Tracks = merged;
        mix.FreshFlags = flags;
    }

    // ---- Algorithms: Efraimidis-Spirakis WeightedPick, Artist Spacing & Daily RNG --------------------------

    public static List<T> WeightedPick<T>(IReadOnlyList<T> items, IReadOnlyList<double> weights, int count, Random rng)
    {
        if (items.Count == 0 || count <= 0) return [];
        int take = Math.Min(count, items.Count);
        var scored = new List<(T Item, double Key)>(items.Count);

        for (int i = 0; i < items.Count; i++)
        {
            double w = i < weights.Count && weights[i] > 0 ? weights[i] : 1e-6;
            double u = Math.Clamp(1.0 - rng.NextDouble(), 1e-12, 1.0 - 1e-12);
            double key = Math.Log(u) / w; // log(u^(1/w)), larger (closer to 0) wins
            scored.Add((items[i], key));
        }

        scored.Sort((a, b) => b.Key.CompareTo(a.Key));
        return scored.Take(take).Select(x => x.Item).ToList();
    }

    public static List<Track> SpaceByArtist(IReadOnlyList<Track> tracks)
    {
        if (tracks.Count <= 2) return [.. tracks];

        var byArtist = new Dictionary<string, Queue<Track>>(StringComparer.Ordinal);
        var artistOrder = new List<string>();
        foreach (var t in tracks)
        {
            var ak = RuleListsService.FoldText(RuleListsService.PrimaryArtist(t.ArtistLine));
            if (!byArtist.TryGetValue(ak, out var q))
            {
                q = new Queue<Track>();
                byArtist[ak] = q;
                artistOrder.Add(ak);
            }
            q.Enqueue(t);
        }

        var result = new List<Track>(tracks.Count);
        string lastArtist = "";

        while (result.Count < tracks.Count)
        {
            string? bestArtist = null;
            int bestCount = -1;
            foreach (var ak in artistOrder)
            {
                var q = byArtist[ak];
                if (q.Count == 0) continue;
                if (ak == lastArtist) continue;
                if (q.Count > bestCount)
                {
                    bestCount = q.Count;
                    bestArtist = ak;
                }
            }

            if (bestArtist == null)
                bestArtist = artistOrder.First(ak => byArtist[ak].Count > 0);

            var chosen = byArtist[bestArtist].Dequeue();
            result.Add(chosen);
            lastArtist = bestArtist;
        }

        return result;
    }

    public static int GetDayNumber(long unixSeconds)
    {
        var localDate = DateTimeOffset.FromUnixTimeSeconds(unixSeconds).ToLocalTime().Date;
        return (int)(localDate - DateTime.UnixEpoch.Date).TotalDays;
    }

    private static Random CreateDailyRng(int day, string salt)
    {
        ulong hash = 14695981039346656037UL ^ (ulong)(uint)day;
        hash *= 1099511628211UL;
        foreach (char c in salt)
        {
            hash ^= c;
            hash *= 1099511628211UL;
        }
        // Mix bits with SplitMix64 before folding to 32-bit seed
        hash += 0x9e3779b97f4a7c15UL;
        hash = (hash ^ (hash >> 30)) * 0xbf58476d1ce4e5b9UL;
        hash = (hash ^ (hash >> 27)) * 0x94d049bb133111ebUL;
        hash ^= hash >> 31;
        return new Random(unchecked((int)(hash ^ (hash >> 32))));
    }

    private static void ShuffleInPlace<T>(List<T> list, Random rng)
    {
        for (int i = list.Count - 1; i > 0; i--)
        {
            int j = rng.Next(i + 1);
            (list[i], list[j]) = (list[j], list[i]);
        }
    }
}
