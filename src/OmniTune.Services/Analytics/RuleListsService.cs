using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text;
using System.Text.Json;
using OmniTune.Core.Models;
using OmniTune.Core.Storage;

namespace OmniTune.Services.Analytics;

public sealed class TrackFacts
{
    public int Plays { get; set; }
    public int Skips { get; set; }
    public long AddedUnix { get; set; }
    public long LikedAtUnix { get; set; }
    public long LastPlayedUnix { get; set; }
    public long FirstPlayedUnix { get; set; }
    public bool IsLiked { get; set; }
    public bool IsDownloaded { get; set; }
    public bool IsLocalFile { get; set; }
    public HashSet<string> PlaylistIds { get; } = new(StringComparer.OrdinalIgnoreCase);
    public HashSet<string> Sources { get; } = new(StringComparer.OrdinalIgnoreCase);
    public List<string> Genres { get; } = [];
    public string Catalog { get; set; } = "";
}

public sealed class PoolEntry
{
    internal readonly Dictionary<int, Track> TracksByPriority = [];

    public Track Track { get; set; } = new();
    public TrackFacts Facts { get; set; } = new();
    public string SongKey { get; set; } = "";
    public int Priority { get; set; }

    public Track ResolveTrackForSources(IReadOnlyCollection<string>? allowedSources)
    {
        if (allowedSources == null || allowedSources.Count == 0 || TracksByPriority.Count <= 1)
            return Track;

        int bestPriority = int.MaxValue;
        Track? best = null;
        foreach (var kv in TracksByPriority)
        {
            string sourceName = RuleListsService.SourceNameForPriority(kv.Key);
            if (allowedSources.Contains(sourceName, StringComparer.OrdinalIgnoreCase) && kv.Key < bestPriority)
            {
                bestPriority = kv.Key;
                best = kv.Value;
            }
        }
        return best ?? Track;
    }
}

public sealed class RulePoolInput
{
    public IEnumerable<Track>? LocalFiles { get; init; }
    public IEnumerable<Track>? Downloads { get; init; }
    public IEnumerable<Track>? Liked { get; init; }
    public IEnumerable<(string PlaylistId, IEnumerable<Track> Tracks)>? Playlists { get; init; }
    public IEnumerable<Track>? Albums { get; init; }
    public IEnumerable<ListeningEvent>? History { get; init; }
    public IReadOnlyDictionary<string, IReadOnlyList<string>>? ArtistGenres { get; init; }
}

public sealed class RuleEvaluationResult
{
    public List<Track> Tracks { get; init; } = [];
    public int MatchedTotal { get; init; }
    public long TotalMs { get; init; }
    public List<string> Covers { get; init; } = [];
}

/// <summary>
/// ShadeTube 0.14.5 compatible rule-based smart playlists engine:
/// 2-level All/Any rule groups (with legacy flat Rules fallback), 20 fields,
/// 22 operators, 15 sort modes (including Camelot key sort &amp; greedy FlowSort),
/// priority-merged track pool, per-account atomic persistence, and JSON import/export.
/// </summary>
public sealed class RuleListsService
{
    public const long AssumedMs = 210_000;
    public const int SchemaVersion = 1;

    public const int PriorityLocalFiles = 0;
    public const int PriorityDownloads = 1;
    public const int PriorityLiked = 2;
    public const int PriorityPlaylists = 3;
    public const int PriorityAlbums = 4;
    public const int PriorityHistory = 5;

    private sealed class HistoryAggregate
    {
        public int Plays;
        public int Skips;
        public long FirstPlayedUnix;
        public long LastPlayedUnix;
        public Track? Representative;
    }

    private sealed class ExportRuleDto
    {
        public string field { get; set; } = "";
        public string op { get; set; } = "";
        public string value { get; set; } = "";
        public string value2 { get; set; } = "";
    }

    private sealed class ExportGroupDto
    {
        public bool matchAny { get; set; }
        public List<ExportRuleDto> rules { get; set; } = [];
    }

    private static readonly string[] _allFields =
    [
        "title", "artist", "album", "year", "plays", "skips", "duration", "bpm",
        "added", "likedAt", "lastPlayed", "firstPlayed",
        "liked", "downloaded", "localFile", "explicit",
        "playlist", "catalog", "genre", "key"
    ];

    private static readonly string[] _allOperators =
    [
        "contains", "notContains", "is", "isNot", "startsWith",
        "eq", "ne", "lt", "gt", "between", "known", "unknown",
        "inLast", "notInLast", "before", "after", "never",
        "yes", "no", "in", "notIn", "compatible"
    ];

    private static readonly string[] _allSortModes =
    [
        "title", "artist", "album", "year", "added", "likedAt", "plays", "skips",
        "lastPlayed", "firstPlayed", "duration", "bpm", "random", "key", "flow"
    ];

    private static readonly string[] _allSources =
        ["liked", "playlists", "albums", "local", "downloads", "history"];

    private static readonly string[] _allLimitKinds =
        ["none", "songs", "minutes"];

    private static readonly string[] TextOps =
        ["contains", "notContains", "is", "isNot", "startsWith", "known", "unknown"];

    private static readonly string[] GenreOps =
        ["contains", "notContains", "is", "isNot", "startsWith", "in", "notIn", "known", "unknown"];

    private static readonly string[] NumberNullableOps =
        ["eq", "ne", "lt", "gt", "between", "known", "unknown"];

    private static readonly string[] NumberCountOps =
        ["eq", "ne", "lt", "gt", "between"];

    private static readonly string[] DateOps =
        ["inLast", "notInLast", "before", "after", "between", "never", "known"];

    private static readonly string[] BoolOps =
        ["yes", "no"];

    private static readonly string[] PlaylistOps =
        ["in", "notIn", "is", "isNot"];

    private static readonly string[] CatalogOps =
        ["is", "isNot", "in", "notIn"];

    private static readonly string[] KeyOps =
        ["compatible", "is", "isNot", "in", "notIn", "known", "unknown"];

    // Pitch-class -> Camelot (Minor A, Major B)
    // Index: 0=C, 1=C#/Db, 2=D, 3=D#/Eb, 4=E, 5=F, 6=F#/Gb, 7=G, 8=G#/Ab, 9=A, 10=A#/Bb, 11=B
    private static readonly (int Num, char Let)[] MinorCamelotByPc =
        [(5, 'A'), (12, 'A'), (7, 'A'), (2, 'A'), (9, 'A'), (4, 'A'), (11, 'A'), (6, 'A'), (1, 'A'), (8, 'A'), (3, 'A'), (10, 'A')];

    private static readonly (int Num, char Let)[] MajorCamelotByPc =
        [(8, 'B'), (3, 'B'), (10, 'B'), (5, 'B'), (12, 'B'), (7, 'B'), (2, 'B'), (9, 'B'), (4, 'B'), (11, 'B'), (6, 'B'), (1, 'B')];

    private static readonly Dictionary<string, int> PitchClassMap = new(StringComparer.OrdinalIgnoreCase)
    {
        ["c"] = 0, ["b#"] = 0,
        ["c#"] = 1, ["db"] = 1,
        ["d"] = 2,
        ["d#"] = 3, ["eb"] = 3,
        ["e"] = 4, ["fb"] = 4,
        ["f"] = 5, ["e#"] = 5,
        ["f#"] = 6, ["gb"] = 6,
        ["g"] = 7,
        ["g#"] = 8, ["ab"] = 8,
        ["a"] = 9,
        ["a#"] = 10, ["bb"] = 10,
        ["b"] = 11, ["cb"] = 11
    };

    private static readonly JsonSerializerOptions ExportJsonOpts = new() { WriteIndented = true };

    private readonly object _lock = new();

    public static IReadOnlyList<string> AllFields => _allFields;
    public static IReadOnlyList<string> AllOperators => _allOperators;
    public static IReadOnlyList<string> AllSortModes => _allSortModes;
    public static IReadOnlyList<string> AllSources => _allSources;
    public static IReadOnlyList<string> AllLimitKinds => _allLimitKinds;

    public string? AccountId { get; private set; }
    public string FilePath => AppPaths.AccountFile(AccountId, "rule-lists.json");
    public List<SmartRuleList> Lists { get; private set; } = [];

    public event Action? OnChanged;

    public RuleListsService(string? accountId = null)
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
            var path = FilePath;
            var loaded = File.Exists(path)
                ? SafeStorage.ReadJson<List<SmartRuleList>>(path)
                : CreateDefaultPresets();
            foreach (var item in loaded)
                NormalizeListInPlace(item);
            Lists = loaded;
        }
    }

    public void Save()
    {
        List<SmartRuleList> snapshot;
        string path;
        lock (_lock)
        {
            snapshot = [.. Lists];
            path = FilePath;
        }
        SafeStorage.WriteJson(path, snapshot);
    }

    public SmartRuleList? Get(string id)
    {
        lock (_lock) return Lists.FirstOrDefault(l => string.Equals(l.Id, id, StringComparison.Ordinal));
    }

    public SmartRuleList Add(SmartRuleList list)
    {
        NormalizeListInPlace(list);
        if (string.IsNullOrWhiteSpace(list.Id))
            list.Id = Guid.NewGuid().ToString("N")[..8];
        long now = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
        if (list.CreatedUnix <= 0) list.CreatedUnix = now;
        list.UpdatedUnix = now;

        lock (_lock)
        {
            Lists.Add(list);
        }
        Save();
        OnChanged?.Invoke();
        return list;
    }

    public void Upsert(SmartRuleList list)
    {
        NormalizeListInPlace(list);
        long now = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
        if (string.IsNullOrWhiteSpace(list.Id))
            list.Id = Guid.NewGuid().ToString("N")[..8];
        if (list.CreatedUnix <= 0) list.CreatedUnix = now;
        list.UpdatedUnix = now;

        lock (_lock)
        {
            int idx = Lists.FindIndex(l => string.Equals(l.Id, list.Id, StringComparison.Ordinal));
            if (idx >= 0) Lists[idx] = list;
            else Lists.Add(list);
        }
        Save();
        OnChanged?.Invoke();
    }

    public bool Remove(string id)
    {
        bool removed;
        lock (_lock)
            removed = Lists.RemoveAll(l => string.Equals(l.Id, id, StringComparison.Ordinal)) > 0;
        if (removed)
        {
            Save();
            OnChanged?.Invoke();
        }
        return removed;
    }

    public SmartRuleList? Duplicate(string id)
    {
        SmartRuleList? src;
        lock (_lock) src = Lists.FirstOrDefault(l => string.Equals(l.Id, id, StringComparison.Ordinal));
        if (src == null) return null;

        var copyJson = ExportJson(src);
        var (dup, _) = ImportJson(copyJson);
        if (dup == null) return null;
        dup.Name = $"{src.Name} (Copy)";
        return Add(dup);
    }

    public static List<SmartRuleList> CreateDefaultPresets() =>
    [
        new()
        {
            Name = "High-Energy Workout (140-175 BPM)",
            MatchAll = true,
            SortBy = "bpm",
            Descending = false,
            Groups =
            [
                new SmartRuleGroup
                {
                    MatchAny = false,
                    Rules = [new SmartRule { Field = "bpm", Operator = "between", Value1 = "140", Value2 = "175" }]
                }
            ]
        },
        new()
        {
            Name = "Hidden Gems (Liked · <10 Plays)",
            MatchAll = true,
            SortBy = "added",
            Descending = true,
            Groups =
            [
                new SmartRuleGroup
                {
                    MatchAny = false,
                    Rules =
                    [
                        new SmartRule { Field = "liked", Operator = "yes", Value1 = "true" },
                        new SmartRule { Field = "plays", Operator = "lt", Value1 = "10" }
                    ]
                }
            ]
        }
    ];

    // ---- Field & Operator Metadata ------------------------------------------------------------------------

    public static IReadOnlyList<string> OpsForField(string field) => NormalizeField(field) switch
    {
        "title" or "artist" or "album" => TextOps,
        "genre" => GenreOps,
        "year" or "bpm" or "duration" => NumberNullableOps,
        "plays" or "skips" => NumberCountOps,
        "added" or "likedAt" or "lastPlayed" or "firstPlayed" => DateOps,
        "liked" or "downloaded" or "localFile" or "explicit" => BoolOps,
        "playlist" => PlaylistOps,
        "catalog" => CatalogOps,
        "key" => KeyOps,
        _ => TextOps
    };

    public static string DefaultOpForField(string field) => NormalizeField(field) switch
    {
        "title" or "artist" or "album" or "genre" => "contains",
        "year" or "bpm" => "between",
        "plays" or "skips" or "duration" => "lt",
        "added" or "likedAt" or "lastPlayed" or "firstPlayed" => "inLast",
        "liked" or "downloaded" or "localFile" or "explicit" => "yes",
        "playlist" => "in",
        "catalog" => "is",
        "key" => "compatible",
        _ => "contains"
    };

    public static string NormalizeField(string? field) => (field ?? "").Trim() switch
    {
        var f when f.Equals("addedAt", StringComparison.OrdinalIgnoreCase) => "added",
        var f when f.Equals("liked_at", StringComparison.OrdinalIgnoreCase) => "likedAt",
        var f when f.Equals("last_played", StringComparison.OrdinalIgnoreCase) => "lastPlayed",
        var f when f.Equals("first_played", StringComparison.OrdinalIgnoreCase) => "firstPlayed",
        var f when f.Equals("local", StringComparison.OrdinalIgnoreCase) => "localFile",
        var f when f.Equals("local_file", StringComparison.OrdinalIgnoreCase) => "localFile",
        var f => _allFields.FirstOrDefault(x => x.Equals(f, StringComparison.OrdinalIgnoreCase)) ?? f
    };

    public static string NormalizeSortMode(string? sortBy)
    {
        var s = (sortBy ?? "added").Trim();
        if (s.Equals("addedAt", StringComparison.OrdinalIgnoreCase)) return "added";
        if (s.Equals("liked_at", StringComparison.OrdinalIgnoreCase)) return "likedAt";
        if (s.Equals("last_played", StringComparison.OrdinalIgnoreCase)) return "lastPlayed";
        if (s.Equals("first_played", StringComparison.OrdinalIgnoreCase)) return "firstPlayed";
        var hit = _allSortModes.FirstOrDefault(x => x.Equals(s, StringComparison.OrdinalIgnoreCase));
        return hit ?? "added";
    }

    internal static string SourceNameForPriority(int priority) => priority switch
    {
        PriorityLocalFiles => "local",
        PriorityDownloads => "downloads",
        PriorityLiked => "liked",
        PriorityPlaylists => "playlists",
        PriorityAlbums => "albums",
        _ => "history"
    };

    public static List<SmartRuleGroup> EffectiveGroups(SmartRuleList list)
    {
        if (list.Groups.Count > 0)
            return list.Groups;
        if (list.Rules.Count > 0)
            return [new SmartRuleGroup { MatchAny = !list.MatchAll, Rules = list.Rules }];
        return [];
    }

    // ---- Pool Priority Merging ---------------------------------------------------------------------------

    public static List<PoolEntry> BuildPool(RulePoolInput input)
    {
        var pool = new List<PoolEntry>();
        var byId = new Dictionary<string, PoolEntry>(StringComparer.Ordinal);
        var bySongKey = new Dictionary<string, PoolEntry>(StringComparer.Ordinal);

        PoolEntry MergeTrack(Track src, int priority, string sourceName, Action<PoolEntry>? extraFacts = null)
        {
            var id = (src.Id ?? "").Trim();
            var songKey = FoldSongKey(src.Name, PrimaryArtist(src.ArtistLine));

            PoolEntry? entry = null;
            if (!string.IsNullOrEmpty(id) && byId.TryGetValue(id, out var hitById))
                entry = hitById;
            else if (!string.IsNullOrEmpty(songKey) && bySongKey.TryGetValue(songKey, out var hitByKey))
                entry = hitByKey;

            if (entry == null)
            {
                var cloned = src.Clone();
                entry = new PoolEntry
                {
                    Track = cloned,
                    SongKey = songKey,
                    Priority = priority,
                    Facts = new TrackFacts
                    {
                        Catalog = DetectCatalog(cloned),
                        AddedUnix = cloned.AddedAt
                    }
                };
                entry.TracksByPriority[priority] = cloned;
                MergeGenresInto(entry.Facts.Genres, cloned.Genres);
                pool.Add(entry);
            }
            else
            {
                var copy = src.Clone();
                entry.TracksByPriority.TryAdd(priority, copy);
                if (priority < entry.Priority)
                {
                    // Higher priority source replaces primary Track while preserving complementary metadata
                    EnrichTrackMetadata(copy, entry.Track);
                    entry.Track = copy;
                    entry.Priority = priority;
                    entry.Facts.Catalog = DetectCatalog(copy);
                }
                else
                {
                    EnrichTrackMetadata(entry.Track, copy);
                }
                MergeGenresInto(entry.Facts.Genres, src.Genres);
                if (src.AddedAt > 0 && (entry.Facts.AddedUnix == 0 || src.AddedAt < entry.Facts.AddedUnix))
                    entry.Facts.AddedUnix = src.AddedAt;
            }

            if (!string.IsNullOrEmpty(id)) byId[id] = entry;
            if (!string.IsNullOrEmpty(songKey)) bySongKey.TryAdd(songKey, entry);

            entry.Facts.Sources.Add(sourceName);
            if (priority == PriorityLocalFiles) entry.Facts.IsLocalFile = true;
            if (priority == PriorityDownloads) entry.Facts.IsDownloaded = true;
            if (priority == PriorityLiked)
            {
                entry.Facts.IsLiked = true;
                if (src.AddedAt > 0 && (entry.Facts.LikedAtUnix == 0 || src.AddedAt < entry.Facts.LikedAtUnix))
                    entry.Facts.LikedAtUnix = src.AddedAt;
            }
            extraFacts?.Invoke(entry);
            return entry;
        }

        // Priority order: LocalFiles (0) < Downloads (1) < Liked (2) < Playlists (3) < Albums (4) < History (5)
        if (input.LocalFiles != null)
        {
            foreach (var t in input.LocalFiles)
                if (!string.IsNullOrWhiteSpace(t.Name))
                    MergeTrack(t, PriorityLocalFiles, "local");
        }

        if (input.Downloads != null)
        {
            foreach (var t in input.Downloads)
                if (!string.IsNullOrWhiteSpace(t.Name))
                    MergeTrack(t, PriorityDownloads, "downloads");
        }

        if (input.Liked != null)
        {
            foreach (var t in input.Liked)
                if (!string.IsNullOrWhiteSpace(t.Name))
                    MergeTrack(t, PriorityLiked, "liked");
        }

        if (input.Playlists != null)
        {
            foreach (var (playlistId, tracks) in input.Playlists)
            {
                if (string.IsNullOrWhiteSpace(playlistId) || tracks == null) continue;
                var normPid = NormalizePlaylistId(playlistId);
                foreach (var t in tracks)
                {
                    if (string.IsNullOrWhiteSpace(t.Name)) continue;
                    MergeTrack(t, PriorityPlaylists, "playlists", e =>
                    {
                        e.Facts.PlaylistIds.Add(playlistId);
                        e.Facts.PlaylistIds.Add(normPid);
                    });
                }
            }
        }

        if (input.Albums != null)
        {
            foreach (var t in input.Albums)
                if (!string.IsNullOrWhiteSpace(t.Name))
                    MergeTrack(t, PriorityAlbums, "albums");
        }

        // Aggregate listening history once without double-counting any event
        if (input.History != null)
        {
            var aggByKey = new Dictionary<string, HistoryAggregate>(StringComparer.Ordinal);
            var idToKey = new Dictionary<string, string>(StringComparer.Ordinal);

            foreach (var ev in input.History)
            {
                if (ev.StartedAtUnix <= 0 && ev.PlayedMs <= 0) continue;
                var sk = FoldSongKey(ev.TrackName, PrimaryArtist(ev.ArtistName));
                string key = !string.IsNullOrEmpty(sk) ? "sk:" + sk
                    : (!string.IsNullOrEmpty(ev.TrackId) ? "id:" + ev.TrackId : "");
                if (string.IsNullOrEmpty(key)) continue;

                if (!aggByKey.TryGetValue(key, out var agg))
                {
                    agg = new HistoryAggregate();
                    aggByKey[key] = agg;
                }

                if (!string.IsNullOrEmpty(ev.TrackId))
                    idToKey.TryAdd(ev.TrackId, key);

                bool isStream = AnalyticsService.CountsAsStream(ev.PlayedMs, ev.DurationMs);
                if (isStream)
                {
                    agg.Plays++;
                    if (ev.StartedAtUnix > 0)
                    {
                        if (agg.FirstPlayedUnix == 0 || ev.StartedAtUnix < agg.FirstPlayedUnix)
                            agg.FirstPlayedUnix = ev.StartedAtUnix;
                        if (ev.StartedAtUnix > agg.LastPlayedUnix)
                            agg.LastPlayedUnix = ev.StartedAtUnix;
                    }
                }
                else if (ev.PlayedMs > 0)
                {
                    agg.Skips++;
                }

                if (agg.Representative == null && !string.IsNullOrWhiteSpace(ev.TrackName))
                {
                    agg.Representative = new Track
                    {
                        Id = !string.IsNullOrEmpty(ev.TrackId) ? ev.TrackId : $"history:{sk}",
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
                }
                else if (agg.Representative != null)
                {
                    if (agg.Representative.DurationMs <= 0 && ev.DurationMs > 0)
                        agg.Representative.DurationMs = ev.DurationMs;
                    if (agg.Representative.Album.Images.Count == 0 && !string.IsNullOrEmpty(ev.CoverUrl))
                        agg.Representative.Album.Images.Add(new MediaImage { Url = ev.CoverUrl, Width = 300, Height = 300 });
                    if (ev.StartedAtUnix > 0 && (agg.Representative.AddedAt == 0 || ev.StartedAtUnix < agg.Representative.AddedAt))
                        agg.Representative.AddedAt = ev.StartedAtUnix;
                }
            }

            // First ensure every history track with >= 1 stream (or play) exists in the pool
            foreach (var kv in aggByKey)
            {
                var agg = kv.Value;
                if (agg.Representative == null) continue;
                var rep = agg.Representative;
                var sk = FoldSongKey(rep.Name, PrimaryArtist(rep.ArtistLine));
                bool exists = (!string.IsNullOrEmpty(rep.Id) && byId.ContainsKey(rep.Id))
                           || (!string.IsNullOrEmpty(sk) && bySongKey.ContainsKey(sk));
                if (!exists)
                {
                    MergeTrack(rep, PriorityHistory, "history");
                }
                else
                {
                    var existing = (!string.IsNullOrEmpty(rep.Id) && byId.TryGetValue(rep.Id, out var e1)) ? e1
                        : bySongKey[sk];
                    existing.Facts.Sources.Add("history");
                    EnrichTrackMetadata(existing.Track, rep);
                }
            }

            // Credit aggregated history facts once per unique PoolEntry
            foreach (var entry in pool)
            {
                HistoryAggregate? hit = null;
                if (!string.IsNullOrEmpty(entry.SongKey) && aggByKey.TryGetValue("sk:" + entry.SongKey, out var a1))
                    hit = a1;
                else if (!string.IsNullOrEmpty(entry.Track.Id) && idToKey.TryGetValue(entry.Track.Id, out var mappedKey) && aggByKey.TryGetValue(mappedKey, out var a2))
                    hit = a2;

                if (hit != null)
                {
                    entry.Facts.Plays += hit.Plays;
                    entry.Facts.Skips += hit.Skips;
                    if (hit.FirstPlayedUnix > 0 && (entry.Facts.FirstPlayedUnix == 0 || hit.FirstPlayedUnix < entry.Facts.FirstPlayedUnix))
                        entry.Facts.FirstPlayedUnix = hit.FirstPlayedUnix;
                    if (hit.LastPlayedUnix > entry.Facts.LastPlayedUnix)
                        entry.Facts.LastPlayedUnix = hit.LastPlayedUnix;
                    if (entry.Facts.AddedUnix == 0 && hit.FirstPlayedUnix > 0)
                        entry.Facts.AddedUnix = hit.FirstPlayedUnix;
                }
            }
        }

        // Attach artist genres if supplied
        if (input.ArtistGenres is { Count: > 0 })
        {
            foreach (var entry in pool)
            {
                foreach (var ar in entry.Track.Artists)
                {
                    if (!string.IsNullOrEmpty(ar.Id) && input.ArtistGenres.TryGetValue(ar.Id, out var gById))
                        MergeGenresInto(entry.Facts.Genres, gById);
                    var foldedArtist = FoldText(ar.Name);
                    if (!string.IsNullOrEmpty(foldedArtist) && input.ArtistGenres.TryGetValue(foldedArtist, out var gByName))
                        MergeGenresInto(entry.Facts.Genres, gByName);
                }
            }
        }

        return pool;
    }

    private static void EnrichTrackMetadata(Track target, Track donor)
    {
        target.ExplicitContent |= donor.ExplicitContent;
        if (target.Year <= 0 && donor.Year > 0) target.Year = donor.Year;
        if (target.DurationMs <= 0 && donor.DurationMs > 0) target.DurationMs = donor.DurationMs;
        if ((!target.Bpm.HasValue || target.Bpm <= 0) && donor.Bpm is > 0) target.Bpm = donor.Bpm;
        if (string.IsNullOrWhiteSpace(target.CamelotKey) && !string.IsNullOrWhiteSpace(donor.CamelotKey))
            target.CamelotKey = donor.CamelotKey;
        if (string.IsNullOrWhiteSpace(target.MusicalKey) && !string.IsNullOrWhiteSpace(donor.MusicalKey))
            target.MusicalKey = donor.MusicalKey;
        if (string.IsNullOrWhiteSpace(target.LocalPath) && !string.IsNullOrWhiteSpace(donor.LocalPath))
            target.LocalPath = donor.LocalPath;
        if (string.IsNullOrWhiteSpace(target.VideoId) && !string.IsNullOrWhiteSpace(donor.VideoId))
            target.VideoId = donor.VideoId;
        if (target.Album.Images.Count == 0 && donor.Album.Images.Count > 0)
            target.Album.Images = [.. donor.Album.Images];
        if (string.IsNullOrWhiteSpace(target.Album.Name) && !string.IsNullOrWhiteSpace(donor.Album.Name))
            target.Album.Name = donor.Album.Name;
        if (target.AddedAt <= 0 && donor.AddedAt > 0) target.AddedAt = donor.AddedAt;
        if (donor.Genres.Count > 0)
            MergeGenresInto(target.Genres, donor.Genres);
    }

    private static void MergeGenresInto(List<string> dest, IEnumerable<string> incoming)
    {
        foreach (var g in incoming)
        {
            var trimmed = g?.Trim();
            if (!string.IsNullOrEmpty(trimmed) && !dest.Any(x => x.Equals(trimmed, StringComparison.OrdinalIgnoreCase)))
                dest.Add(trimmed);
        }
    }

    // ---- Rule Evaluation, Sorting & Limiting -------------------------------------------------------------

    public static List<Track> EvaluateTracks(SmartRuleList list, IReadOnlyList<PoolEntry> pool, long? nowUnix = null, int? randomSeed = null) =>
        Evaluate(list, pool, nowUnix, randomSeed).Tracks;

    public static RuleEvaluationResult Evaluate(SmartRuleList list, IReadOnlyList<PoolEntry> pool, long? nowUnix = null, int? randomSeed = null)
    {
        long now = nowUnix ?? DateTimeOffset.UtcNow.ToUnixTimeSeconds();
        var allowedSources = list.Sources?.Where(s => !string.IsNullOrWhiteSpace(s)).ToHashSet(StringComparer.OrdinalIgnoreCase);

        var matched = new List<(PoolEntry Entry, Track Resolved)>();
        foreach (var entry in pool)
        {
            if (allowedSources != null)
            {
                if (allowedSources.Count == 0) continue;
                bool inSource = false;
                foreach (var src in entry.Facts.Sources)
                {
                    if (allowedSources.Contains(src)) { inSource = true; break; }
                }
                if (!inSource) continue;
            }

            if (Matches(list, entry, now))
                matched.Add((entry, entry.ResolveTrackForSources(allowedSources)));
        }

        int totalMatched = matched.Count;
        var sorted = SortMatched(matched, NormalizeSortMode(list.SortBy), list.Descending, randomSeed);
        var limited = ApplyLimit(sorted, list.LimitKind, list.Limit);

        long totalMs = 0;
        var covers = new List<string>(4);
        var seenCovers = new HashSet<string>(StringComparer.Ordinal);
        foreach (var tr in limited)
        {
            totalMs += tr.DurationMs > 0 ? tr.DurationMs : AssumedMs;
            if (covers.Count < 4)
            {
                var url = MediaImage.Pick(tr.Album.Images, 250)?.Url;
                if (!string.IsNullOrEmpty(url) && seenCovers.Add(url))
                    covers.Add(url);
            }
        }

        list.LastCount = limited.Count;
        list.LastMs = totalMs;
        list.LastCovers = covers;

        return new RuleEvaluationResult
        {
            Tracks = limited,
            MatchedTotal = totalMatched,
            TotalMs = totalMs,
            Covers = covers
        };
    }

    public static bool Matches(SmartRuleList list, PoolEntry entry, long nowUnix)
    {
        var groups = EffectiveGroups(list);
        var nonEmpty = groups.Where(g => g.Rules.Count > 0).ToList();
        if (nonEmpty.Count == 0) return true;

        bool topMatchAny = !list.MatchAll;
        if (topMatchAny)
        {
            foreach (var g in nonEmpty)
                if (MatchesGroup(g, entry, nowUnix)) return true;
            return false;
        }
        else
        {
            foreach (var g in nonEmpty)
                if (!MatchesGroup(g, entry, nowUnix)) return false;
            return true;
        }
    }

    private static bool MatchesGroup(SmartRuleGroup group, PoolEntry entry, long nowUnix)
    {
        if (group.Rules.Count == 0) return true;
        if (group.MatchAny)
        {
            foreach (var r in group.Rules)
                if (MatchesRule(r, entry, nowUnix)) return true;
            return false;
        }
        else
        {
            foreach (var r in group.Rules)
                if (!MatchesRule(r, entry, nowUnix)) return false;
            return true;
        }
    }

    public static bool MatchesRule(SmartRule rule, PoolEntry entry, long nowUnix)
    {
        string field = NormalizeField(rule.Field);
        string op = string.IsNullOrWhiteSpace(rule.Operator) ? DefaultOpForField(field) : rule.Operator.Trim();
        string v1 = rule.Value1 ?? "";
        string v2 = rule.Value2 ?? "";
        var tr = entry.Track;
        var f = entry.Facts;

        switch (field)
        {
            case "title":
                return EvalText(tr.Name, op, v1);

            case "artist":
                return EvalArtist(tr, op, v1);

            case "album":
                return EvalText(tr.Album.Name, op, v1);

            case "year":
                return EvalNumber(tr.Year, op, v1, v2, zeroIsUnknown: true);

            case "plays":
                return EvalNumber(f.Plays, op, v1, v2, zeroIsUnknown: false);

            case "skips":
                return EvalNumber(f.Skips, op, v1, v2, zeroIsUnknown: false);

            case "duration":
            {
                double sec = tr.DurationMs > 0 ? tr.DurationMs / 1000.0 : 0.0;
                return EvalDuration(sec, op, v1, v2);
            }

            case "bpm":
                return EvalNumber(tr.Bpm ?? 0.0, op, v1, v2, zeroIsUnknown: true);

            case "added":
                return EvalDate(f.AddedUnix > 0 ? f.AddedUnix : tr.AddedAt, op, v1, v2, nowUnix, zeroMeansNever: false);

            case "likedAt":
                return EvalDate(f.LikedAtUnix, op, v1, v2, nowUnix, zeroMeansNever: false);

            case "lastPlayed":
                return EvalDate(f.LastPlayedUnix, op, v1, v2, nowUnix, zeroMeansNever: true);

            case "firstPlayed":
                return EvalDate(f.FirstPlayedUnix, op, v1, v2, nowUnix, zeroMeansNever: true);

            case "liked":
                return EvalBool(f.IsLiked, op, v1);

            case "downloaded":
            {
                bool isDl = f.IsDownloaded || (!f.IsLocalFile && !string.IsNullOrEmpty(tr.LocalPath));
                return EvalBool(isDl, op, v1);
            }

            case "localFile":
            {
                bool isLoc = f.IsLocalFile || (tr.Id ?? "").StartsWith("local:", StringComparison.OrdinalIgnoreCase);
                return EvalBool(isLoc, op, v1);
            }

            case "explicit":
                return EvalBool(tr.ExplicitContent, op, v1);

            case "playlist":
                return EvalPlaylist(f.PlaylistIds, op, v1);

            case "catalog":
                return EvalCatalog(string.IsNullOrEmpty(f.Catalog) ? DetectCatalog(tr) : f.Catalog, op, v1);

            case "genre":
            {
                var genres = f.Genres.Count > 0 ? f.Genres : tr.Genres;
                return EvalStringList(genres, op, v1);
            }

            case "key":
                return EvalKey(tr, op, v1);

            default:
                return true;
        }
    }

    private static bool EvalText(string? fieldText, string op, string val)
    {
        var ff = FoldText(fieldText);
        var fv = FoldText(val);
        return op switch
        {
            "known" => !string.IsNullOrEmpty(ff),
            "unknown" => string.IsNullOrEmpty(ff),
            "contains" => !string.IsNullOrEmpty(fv) && ff.Contains(fv, StringComparison.Ordinal),
            "notContains" => string.IsNullOrEmpty(fv) || !ff.Contains(fv, StringComparison.Ordinal),
            "is" or "eq" => ff == fv,
            "isNot" or "ne" => ff != fv,
            "startsWith" => !string.IsNullOrEmpty(fv) && ff.StartsWith(fv, StringComparison.Ordinal),
            "in" => SplitTokens(val).Any(t => ff == FoldText(t)),
            "notIn" => !SplitTokens(val).Any(t => ff == FoldText(t)),
            _ => true
        };
    }

    private static bool EvalArtist(Track tr, string op, string val)
    {
        var lineFold = FoldText(tr.ArtistLine);
        var names = tr.Artists.Select(a => FoldText(a.Name)).Where(n => n.Length > 0).ToList();
        if (names.Count == 0 && !string.IsNullOrEmpty(lineFold)) names.Add(lineFold);
        var fv = FoldText(val);

        return op switch
        {
            "known" => names.Count > 0 && !lineFold.Equals("unknown artist", StringComparison.Ordinal),
            "unknown" => names.Count == 0 || lineFold.Equals("unknown artist", StringComparison.Ordinal),
            "contains" => !string.IsNullOrEmpty(fv) && (lineFold.Contains(fv, StringComparison.Ordinal) || names.Any(n => n.Contains(fv, StringComparison.Ordinal))),
            "notContains" => string.IsNullOrEmpty(fv) || (!lineFold.Contains(fv, StringComparison.Ordinal) && !names.Any(n => n.Contains(fv, StringComparison.Ordinal))),
            "is" or "eq" => lineFold == fv || names.Any(n => n == fv),
            "isNot" or "ne" => lineFold != fv && !names.Any(n => n == fv),
            "startsWith" => !string.IsNullOrEmpty(fv) && (lineFold.StartsWith(fv, StringComparison.Ordinal) || names.Any(n => n.StartsWith(fv, StringComparison.Ordinal))),
            "in" => SplitTokens(val).Select(FoldText).Any(t => t == lineFold || names.Contains(t)),
            "notIn" => !SplitTokens(val).Select(FoldText).Any(t => t == lineFold || names.Contains(t)),
            _ => true
        };
    }

    private static bool EvalStringList(IReadOnlyList<string> values, string op, string val)
    {
        var folded = values.Select(FoldText).Where(s => s.Length > 0).ToList();
        var fv = FoldText(val);
        return op switch
        {
            "known" => folded.Count > 0,
            "unknown" => folded.Count == 0,
            "contains" => !string.IsNullOrEmpty(fv) && folded.Any(g => g.Contains(fv, StringComparison.Ordinal)),
            "notContains" => string.IsNullOrEmpty(fv) || !folded.Any(g => g.Contains(fv, StringComparison.Ordinal)),
            "is" or "eq" => folded.Any(g => g == fv),
            "isNot" or "ne" => !folded.Any(g => g == fv),
            "startsWith" => !string.IsNullOrEmpty(fv) && folded.Any(g => g.StartsWith(fv, StringComparison.Ordinal)),
            "in" => SplitTokens(val).Select(FoldText).Any(t => folded.Any(g => g == t || g.Contains(t, StringComparison.Ordinal))),
            "notIn" => !SplitTokens(val).Select(FoldText).Any(t => folded.Any(g => g == t || g.Contains(t, StringComparison.Ordinal))),
            _ => true
        };
    }

    private static bool EvalNumber(double value, string op, string v1, string v2, bool zeroIsUnknown)
    {
        bool isKnown = !zeroIsUnknown || value > 0.0;
        if (op == "known") return isKnown;
        if (op == "unknown") return !isKnown;
        if (!isKnown) return false;

        bool has1 = double.TryParse(v1, NumberStyles.Float, CultureInfo.InvariantCulture, out double n1);
        bool has2 = double.TryParse(v2, NumberStyles.Float, CultureInfo.InvariantCulture, out double n2);
        const double eps = 1e-4;

        return op switch
        {
            "eq" or "is" => has1 && Math.Abs(value - n1) <= eps,
            "ne" or "isNot" => has1 && Math.Abs(value - n1) > eps,
            "lt" => has1 && value < n1,
            "gt" => has1 && value > n1,
            "between" => has1 && has2 && value >= Math.Min(n1, n2) - eps && value <= Math.Max(n1, n2) + eps,
            _ => true
        };
    }

    private static bool EvalDuration(double sec, string op, string v1, string v2)
    {
        if (op == "known") return sec > 0;
        if (op == "unknown") return sec <= 0;
        if (sec <= 0) return false;

        bool has1 = TryParseDurationSec(v1, out double n1);
        bool has2 = TryParseDurationSec(v2, out double n2);
        const double eps = 0.5;

        return op switch
        {
            "eq" or "is" => has1 && Math.Abs(sec - n1) <= eps,
            "ne" or "isNot" => has1 && Math.Abs(sec - n1) > eps,
            "lt" => has1 && sec < n1,
            "gt" => has1 && sec > n1,
            "between" => has1 && has2 && sec >= Math.Min(n1, n2) - eps && sec <= Math.Max(n1, n2) + eps,
            _ => true
        };
    }

    private static bool EvalDate(long unixTs, string op, string v1, string v2, long nowUnix, bool zeroMeansNever)
    {
        switch (op)
        {
            case "never":
            case "unknown":
                return unixTs <= 0;
            case "known":
                return unixTs > 0;
            case "inLast":
            {
                if (unixTs <= 0 || !TryParseSpanSeconds(v1, out long spanSec)) return false;
                return unixTs >= nowUnix - spanSec;
            }
            case "notInLast":
            {
                if (!TryParseSpanSeconds(v1, out long spanSec)) return false;
                if (unixTs <= 0) return zeroMeansNever;
                return unixTs < nowUnix - spanSec;
            }
            case "before":
            {
                if (unixTs <= 0 || !TryParseDateBound(v1, endOfDay: false, out long bound)) return false;
                return unixTs < bound;
            }
            case "after":
            {
                if (unixTs <= 0 || !TryParseDateBound(v1, endOfDay: true, out long bound)) return false;
                return unixTs > bound;
            }
            case "between":
            {
                if (unixTs <= 0 || !TryParseDateBound(v1, endOfDay: false, out long b1) || !TryParseDateBound(v2, endOfDay: true, out long b2))
                    return false;
                long lo = Math.Min(b1, b2);
                long hi = Math.Max(b1, b2);
                return unixTs >= lo && unixTs <= hi;
            }
            default:
                return true;
        }
    }

    private static bool EvalBool(bool actual, string op, string v1)
    {
        return op switch
        {
            "yes" => actual,
            "no" => !actual,
            "is" or "eq" => actual == ParseBoolValue(v1, defaultValue: true),
            "isNot" or "ne" => actual != ParseBoolValue(v1, defaultValue: true),
            _ => actual
        };
    }

    private static bool EvalPlaylist(HashSet<string> playlistIds, string op, string v1)
    {
        var targets = SplitTokens(v1).Select(NormalizePlaylistId).Where(s => s.Length > 0).ToList();
        bool anyMatch = targets.Any(t => playlistIds.Contains(t));
        return op switch
        {
            "in" or "is" => anyMatch,
            "notIn" or "isNot" => !anyMatch,
            "known" => playlistIds.Count > 0,
            "unknown" => playlistIds.Count == 0,
            _ => true
        };
    }

    private static bool EvalCatalog(string actualCatalog, string op, string v1)
    {
        var normActual = NormalizeCatalogName(actualCatalog);
        var tokens = SplitTokens(v1).Select(NormalizeCatalogName).Where(s => s.Length > 0).ToList();
        return op switch
        {
            "is" or "eq" => tokens.Count > 0 && normActual == tokens[0],
            "isNot" or "ne" => tokens.Count == 0 || normActual != tokens[0],
            "in" => tokens.Contains(normActual, StringComparer.OrdinalIgnoreCase),
            "notIn" => !tokens.Contains(normActual, StringComparer.OrdinalIgnoreCase),
            "known" => !string.IsNullOrEmpty(normActual),
            "unknown" => string.IsNullOrEmpty(normActual),
            _ => true
        };
    }

    private static bool EvalKey(Track tr, string op, string v1)
    {
        string? trackCam = ToCamelotString(!string.IsNullOrWhiteSpace(tr.CamelotKey) ? tr.CamelotKey : tr.MusicalKey);
        string rawTrackKey = !string.IsNullOrWhiteSpace(tr.CamelotKey) ? tr.CamelotKey! : (tr.MusicalKey ?? "");
        bool known = !string.IsNullOrEmpty(trackCam) || !string.IsNullOrWhiteSpace(rawTrackKey);

        if (op == "known") return known;
        if (op == "unknown") return !known;
        if (!known) return false;

        if (op == "compatible")
        {
            var targets = SplitTokens(v1);
            return targets.Any(t => IsKeyCompatible(trackCam ?? rawTrackKey, t));
        }

        bool MatchesSingleKey(string target)
        {
            var targetCam = ToCamelotString(target);
            if (trackCam != null && targetCam != null)
                return string.Equals(trackCam, targetCam, StringComparison.OrdinalIgnoreCase);
            return FoldText(rawTrackKey) == FoldText(target);
        }

        return op switch
        {
            "is" or "eq" => MatchesSingleKey(v1),
            "isNot" or "ne" => !MatchesSingleKey(v1),
            "in" => SplitTokens(v1).Any(MatchesSingleKey),
            "notIn" => !SplitTokens(v1).Any(MatchesSingleKey),
            _ => true
        };
    }

    // ---- Sorting & FlowSort ------------------------------------------------------------------------------

    private static List<Track> SortMatched(
        List<(PoolEntry Entry, Track Resolved)> items, string sortBy, bool descending, int? randomSeed)
    {
        if (items.Count <= 1) return items.Select(x => x.Resolved).ToList();

        if (sortBy == "random")
        {
            var list = items.Select(x => x.Resolved).ToList();
            var rng = randomSeed.HasValue ? new Random(randomSeed.Value) : Random.Shared;
            for (int i = list.Count - 1; i > 0; i--)
            {
                int j = rng.Next(i + 1);
                (list[i], list[j]) = (list[j], list[i]);
            }
            return list;
        }

        if (sortBy == "flow")
            return FlowSort(items.Select(x => x.Resolved), descending);

        int dir = descending ? -1 : 1;
        items.Sort((a, b) =>
        {
            int cmp = sortBy switch
            {
                "title" => string.Compare(FoldText(a.Resolved.Name), FoldText(b.Resolved.Name), StringComparison.Ordinal),
                "artist" => string.Compare(FoldText(a.Resolved.ArtistLine), FoldText(b.Resolved.ArtistLine), StringComparison.Ordinal),
                "album" => CompareAlbum(a.Resolved, b.Resolved),
                "year" => CompareNullablePositive(a.Resolved.Year, b.Resolved.Year, descending),
                "added" => CompareNullablePositive(
                    a.Entry.Facts.AddedUnix > 0 ? a.Entry.Facts.AddedUnix : a.Resolved.AddedAt,
                    b.Entry.Facts.AddedUnix > 0 ? b.Entry.Facts.AddedUnix : b.Resolved.AddedAt,
                    descending),
                "likedAt" => CompareNullablePositive(a.Entry.Facts.LikedAtUnix, b.Entry.Facts.LikedAtUnix, descending),
                "plays" => a.Entry.Facts.Plays.CompareTo(b.Entry.Facts.Plays) * dir,
                "skips" => a.Entry.Facts.Skips.CompareTo(b.Entry.Facts.Skips) * dir,
                "lastPlayed" => CompareNullablePositive(a.Entry.Facts.LastPlayedUnix, b.Entry.Facts.LastPlayedUnix, descending),
                "firstPlayed" => CompareNullablePositive(a.Entry.Facts.FirstPlayedUnix, b.Entry.Facts.FirstPlayedUnix, descending),
                "duration" => CompareNullablePositive(a.Resolved.DurationMs, b.Resolved.DurationMs, descending),
                "bpm" => CompareNullablePositive(a.Resolved.Bpm ?? 0, b.Resolved.Bpm ?? 0, descending),
                "key" => CompareCamelot(a.Resolved, b.Resolved, descending),
                _ => 0
            };
            if (sortBy is "title" or "artist" or "album") cmp *= dir;
            return cmp != 0
                ? cmp
                : string.Compare(FoldText(a.Resolved.Name), FoldText(b.Resolved.Name), StringComparison.Ordinal);
        });

        return items.Select(x => x.Resolved).ToList();

        static int CompareAlbum(Track a, Track b)
        {
            int c = string.Compare(FoldText(a.Album.Name), FoldText(b.Album.Name), StringComparison.Ordinal);
            if (c != 0) return c;
            c = a.DiscNumber.CompareTo(b.DiscNumber);
            if (c != 0) return c;
            return a.TrackNumber.CompareTo(b.TrackNumber);
        }

        static int CompareNullablePositive(double a, double b, bool desc)
        {
            bool ka = a > 0, kb = b > 0;
            if (!ka && !kb) return 0;
            if (!ka) return 1; // unknowns always last
            if (!kb) return -1;
            return desc ? b.CompareTo(a) : a.CompareTo(b);
        }

        static int CompareCamelot(Track a, Track b, bool desc)
        {
            bool ka = TryParseCamelot(!string.IsNullOrWhiteSpace(a.CamelotKey) ? a.CamelotKey : a.MusicalKey, out int na, out char la);
            bool kb = TryParseCamelot(!string.IsNullOrWhiteSpace(b.CamelotKey) ? b.CamelotKey : b.MusicalKey, out int nb, out char lb);
            if (!ka && !kb) return 0;
            if (!ka) return 1;
            if (!kb) return -1;
            int rankA = na * 2 + (la == 'B' ? 1 : 0);
            int rankB = nb * 2 + (lb == 'B' ? 1 : 0);
            return desc ? rankB.CompareTo(rankA) : rankA.CompareTo(rankB);
        }
    }

    public static List<Track> FlowSort(IEnumerable<Track> tracks, bool descending = false)
    {
        var list = tracks.ToList();
        if (list.Count <= 2) return list;
        var reordered = SmartOrderService.Reorder(list);
        if (descending) reordered.Reverse();
        return reordered;
    }

    private static List<Track> ApplyLimit(List<Track> tracks, string? limitKind, int limit)
    {
        var kind = (limitKind ?? "none").Trim().ToLowerInvariant();
        if (kind == "none" || limit <= 0) return tracks;
        if (kind == "songs") return tracks.Take(limit).ToList();

        if (kind == "minutes")
        {
            long maxMs = limit * 60_000L;
            long usedMs = 0;
            var outList = new List<Track>();
            foreach (var t in tracks)
            {
                long dur = t.DurationMs > 0 ? t.DurationMs : AssumedMs;
                if (outList.Count > 0 && usedMs + dur > maxMs) break;
                outList.Add(t);
                usedMs += dur;
            }
            return outList;
        }

        return tracks;
    }

    // ---- Camelot Key Helpers -----------------------------------------------------------------------------

    public static bool TryParseCamelot(string? raw, out int number, out char letter)
    {
        number = 0;
        letter = '\0';
        if (string.IsNullOrWhiteSpace(raw)) return false;

        var s = raw.Trim();
        // Direct Camelot format: 1A..12A, 1B..12B
        if (s.Length is 2 or 3)
        {
            char last = char.ToUpperInvariant(s[^1]);
            if (last is 'A' or 'B' && int.TryParse(s[..^1], NumberStyles.None, CultureInfo.InvariantCulture, out int num) && num is >= 1 and <= 12)
            {
                number = num;
                letter = last;
                return true;
            }
        }

        // Musical key format: "A min", "C maj", "F# minor", "Bb major", "Am", "C", "Eb", etc.
        var lower = s.ToLowerInvariant()
            .Replace("♯", "#", StringComparison.Ordinal)
            .Replace("♭", "b", StringComparison.Ordinal);

        bool isMinor = false;
        string root = lower;

        if (lower.EndsWith(" minor", StringComparison.Ordinal)) { isMinor = true; root = lower[..^6].Trim(); }
        else if (lower.EndsWith(" min", StringComparison.Ordinal)) { isMinor = true; root = lower[..^4].Trim(); }
        else if (lower.EndsWith(" major", StringComparison.Ordinal)) { isMinor = false; root = lower[..^6].Trim(); }
        else if (lower.EndsWith(" maj", StringComparison.Ordinal)) { isMinor = false; root = lower[..^4].Trim(); }
        else if (lower.EndsWith("m", StringComparison.Ordinal) && lower.Length >= 2 && lower[^2] != 'a' && lower[^2] != 'i')
        {
            isMinor = true;
            root = lower[..^1].Trim();
        }

        if (PitchClassMap.TryGetValue(root, out int pc))
        {
            (number, letter) = isMinor ? MinorCamelotByPc[pc] : MajorCamelotByPc[pc];
            return true;
        }
        return false;
    }

    public static string? ToCamelotString(string? raw) =>
        TryParseCamelot(raw, out int num, out char let) ? $"{num}{let}" : null;

    public static bool IsKeyCompatible(string? keyA, string? keyB)
    {
        if (!TryParseCamelot(keyA, out int numA, out char letA)) return false;
        if (!TryParseCamelot(keyB, out int numB, out char letB)) return false;

        if (numA == numB && letA == letB) return true; // exact match
        if (numA == numB && letA != letB) return true; // relative major/minor (A <-> B)
        if (letA == letB && (numB == (numA % 12) + 1 || numA == (numB % 12) + 1)) return true; // +/- 1 on wheel
        return false;
    }

    // ---- JSON Import / Export ("shadetube.rulelist": 1 schema) --------------------------------------------

    public static string ExportJson(SmartRuleList list)
    {
        var groups = EffectiveGroups(list).Select(g => new ExportGroupDto
        {
            matchAny = g.MatchAny,
            rules = g.Rules.Select(r => new ExportRuleDto
            {
                field = NormalizeField(r.Field),
                op = string.IsNullOrWhiteSpace(r.Operator) ? DefaultOpForField(r.Field) : r.Operator,
                value = r.Value1 ?? "",
                value2 = r.Value2 ?? ""
            }).ToList()
        }).ToList();

        var payload = new Dictionary<string, object?>
        {
            ["shadetube.rulelist"] = SchemaVersion,
            ["name"] = list.Name,
            ["matchAny"] = !list.MatchAll,
            ["limitKind"] = string.IsNullOrWhiteSpace(list.LimitKind) ? "none" : list.LimitKind,
            ["limit"] = list.Limit,
            ["sortBy"] = NormalizeSortMode(list.SortBy),
            ["descending"] = list.Descending,
            ["sources"] = list.Sources?.ToList() ?? [.. _allSources],
            ["groups"] = groups
        };

        return JsonSerializer.Serialize(payload, ExportJsonOpts);
    }

    public static (SmartRuleList? List, string? Error) ImportJson(string json)
    {
        if (string.IsNullOrWhiteSpace(json))
            return (null, "Empty rule list JSON.");

        try
        {
            using var doc = JsonDocument.Parse(json);
            var root = doc.RootElement;
            if (root.ValueKind != JsonValueKind.Object)
                return (null, "Rule list JSON must be an object.");

            if (root.TryGetProperty("shadetube.rulelist", out var verEl))
            {
                if (verEl.ValueKind != JsonValueKind.Number || verEl.GetInt32() > SchemaVersion || verEl.GetInt32() < 1)
                    return (null, "Unsupported ShadeTube rule list schema version.");
            }
            else if (!root.TryGetProperty("groups", out _) && !root.TryGetProperty("rules", out _))
            {
                return (null, "Missing shadetube.rulelist header or rule groups.");
            }

            long now = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
            var list = new SmartRuleList
            {
                Id = Guid.NewGuid().ToString("N")[..8],
                Name = ReadStr(root, "name") is { Length: > 0 } nm ? nm : "Imported Rule Playlist",
                MatchAll = ReadBool(root, "matchAny", out bool matchAny) ? !matchAny
                    : (ReadBool(root, "matchAll", out bool matchAll) ? matchAll : true),
                LimitKind = NormalizeLimitKind(ReadStr(root, "limitKind")),
                Limit = ReadInt(root, "limit", 100),
                SortBy = NormalizeSortMode(ReadStr(root, "sortBy") ?? ReadStr(root, "sort") ?? "added"),
                Descending = ReadBool(root, "descending", out bool desc) ? desc
                    : (!ReadBool(root, "sortDesc", out bool sdesc) || sdesc),
                CreatedUnix = now,
                UpdatedUnix = now
            };

            if (root.TryGetProperty("sources", out var srcArr) && srcArr.ValueKind == JsonValueKind.Array)
            {
                var parsedSources = srcArr.EnumerateArray()
                    .Where(e => e.ValueKind == JsonValueKind.String)
                    .Select(e => e.GetString() ?? "")
                    .Where(s => _allSources.Contains(s, StringComparer.OrdinalIgnoreCase))
                    .Distinct(StringComparer.OrdinalIgnoreCase)
                    .ToList();
                list.Sources = parsedSources;
            }
            else
            {
                list.Sources = [.. _allSources];
            }

            if (root.TryGetProperty("groups", out var grpArr) && grpArr.ValueKind == JsonValueKind.Array)
            {
                foreach (var gEl in grpArr.EnumerateArray())
                {
                    if (gEl.ValueKind != JsonValueKind.Object) continue;
                    var grp = new SmartRuleGroup
                    {
                        MatchAny = ReadBool(gEl, "matchAny", out bool gAny) && gAny
                    };
                    if (gEl.TryGetProperty("rules", out var rArr) && rArr.ValueKind == JsonValueKind.Array)
                    {
                        foreach (var rEl in rArr.EnumerateArray())
                        {
                            var r = ParseRuleElement(rEl);
                            if (r != null) grp.Rules.Add(r);
                        }
                    }
                    list.Groups.Add(grp);
                }
            }
            else if (root.TryGetProperty("rules", out var flatArr) && flatArr.ValueKind == JsonValueKind.Array)
            {
                var grp = new SmartRuleGroup { MatchAny = !list.MatchAll };
                foreach (var rEl in flatArr.EnumerateArray())
                {
                    var r = ParseRuleElement(rEl);
                    if (r != null) grp.Rules.Add(r);
                }
                if (grp.Rules.Count > 0) list.Groups.Add(grp);
            }

            NormalizeListInPlace(list);
            return (list, null);
        }
        catch (Exception ex)
        {
            return (null, $"Invalid rule list JSON: {ex.Message}");
        }
    }

    private static SmartRule? ParseRuleElement(JsonElement el)
    {
        if (el.ValueKind != JsonValueKind.Object) return null;
        string field = NormalizeField(ReadStr(el, "field"));
        if (string.IsNullOrEmpty(field)) return null;

        string? opRaw = ReadStr(el, "op") ?? ReadStr(el, "operator");
        string op = string.IsNullOrWhiteSpace(opRaw) ? DefaultOpForField(field) : opRaw.Trim();
        string v1 = ReadStr(el, "value") ?? ReadStr(el, "value1") ?? ReadStr(el, "v1") ?? "";
        string v2 = ReadStr(el, "value2") ?? ReadStr(el, "v2") ?? "";

        return new SmartRule
        {
            Field = field,
            Operator = op,
            Value1 = v1,
            Value2 = v2
        };
    }

    private static void NormalizeListInPlace(SmartRuleList list)
    {
        list.SortBy = NormalizeSortMode(list.SortBy);
        list.LimitKind = NormalizeLimitKind(list.LimitKind);
        if (list.Groups.Count == 0 && list.Rules.Count > 0)
        {
            list.Groups.Add(new SmartRuleGroup
            {
                MatchAny = !list.MatchAll,
                Rules = list.Rules.Select(r => new SmartRule
                {
                    Field = NormalizeField(r.Field),
                    Operator = r.Operator,
                    Value1 = r.Value1,
                    Value2 = r.Value2
                }).ToList()
            });
        }
        else
        {
            foreach (var g in list.Groups)
                foreach (var r in g.Rules)
                    r.Field = NormalizeField(r.Field);
        }
    }

    private static string NormalizeLimitKind(string? kind) => (kind ?? "songs").Trim().ToLowerInvariant() switch
    {
        "none" => "none",
        "minutes" => "minutes",
        _ => "songs"
    };

    // ---- Text, Date, Catalog & Token Helpers -------------------------------------------------------------

    public static string FoldText(string? s)
    {
        if (string.IsNullOrWhiteSpace(s)) return "";
        var replaced = s.Replace('ı', 'i').Replace('İ', 'i');
        var norm = replaced.Normalize(NormalizationForm.FormKD);
        var sb = new StringBuilder(norm.Length);
        bool prevSpace = true;
        foreach (char c in norm)
        {
            if (CharUnicodeInfo.GetUnicodeCategory(c) == UnicodeCategory.NonSpacingMark) continue;
            if (char.IsWhiteSpace(c))
            {
                if (!prevSpace) { sb.Append(' '); prevSpace = true; }
                continue;
            }
            sb.Append(char.ToLowerInvariant(c));
            prevSpace = false;
        }
        return sb.ToString().Trim();
    }

    public static string PrimaryArtist(string? artistLine)
    {
        if (string.IsNullOrWhiteSpace(artistLine)) return "";
        int comma = artistLine.IndexOf(',');
        return (comma >= 0 ? artistLine[..comma] : artistLine).Trim();
    }

    public static string FoldSongKey(string? title, string? artist)
    {
        var ft = FoldText(title);
        var fa = FoldText(artist);
        if (string.IsNullOrEmpty(ft) && string.IsNullOrEmpty(fa)) return "";
        return $"{ft}|{fa}";
    }

    public static string DetectCatalog(Track track)
    {
        var id = track.Id ?? "";
        if (id.StartsWith("spotify:", StringComparison.OrdinalIgnoreCase)) return "spotify";
        if (id.StartsWith("yt:", StringComparison.OrdinalIgnoreCase) || id.StartsWith("ytm:", StringComparison.OrdinalIgnoreCase)) return "youtube";
        if (id.StartsWith("local:", StringComparison.OrdinalIgnoreCase)) return "local";
        if (id.StartsWith("sc:", StringComparison.OrdinalIgnoreCase) || id.StartsWith("soundcloud:", StringComparison.OrdinalIgnoreCase)) return "soundcloud";
        if (track.IsPodcast || id.StartsWith("podcast:", StringComparison.OrdinalIgnoreCase)) return "podcast";
        if (track.IsRadio || id.StartsWith("radio:", StringComparison.OrdinalIgnoreCase)) return "radio";
        if (id.StartsWith("import:", StringComparison.OrdinalIgnoreCase)) return "import";
        if (!string.IsNullOrWhiteSpace(track.LocalPath)) return "local";
        if (!string.IsNullOrWhiteSpace(track.VideoId)) return "youtube";
        return "other";
    }

    private static string NormalizeCatalogName(string? raw) => FoldText(raw) switch
    {
        "sp" or "spotify" => "spotify",
        "yt" or "ytm" or "youtube" or "youtube music" or "ytmusic" => "youtube",
        "local" or "local file" or "local files" => "local",
        "sc" or "soundcloud" => "soundcloud",
        "podcast" or "podcasts" => "podcast",
        "radio" => "radio",
        "import" or "imported" => "import",
        var other => other
    };

    private static string NormalizePlaylistId(string raw)
    {
        var s = raw.Trim();
        const string prefix = "spotify:playlist:";
        return s.StartsWith(prefix, StringComparison.OrdinalIgnoreCase) ? s[prefix.Length..] : s;
    }

    private static List<string> SplitTokens(string? raw)
    {
        if (string.IsNullOrWhiteSpace(raw)) return [];
        var trimmed = raw.Trim();
        if (trimmed.StartsWith('['))
        {
            try
            {
                using var doc = JsonDocument.Parse(trimmed);
                if (doc.RootElement.ValueKind == JsonValueKind.Array)
                {
                    return doc.RootElement.EnumerateArray()
                        .Where(e => e.ValueKind == JsonValueKind.String)
                        .Select(e => e.GetString()?.Trim() ?? "")
                        .Where(s => s.Length > 0)
                        .ToList();
                }
            }
            catch { }
        }
        return trimmed.Split([',', ';', '\n', '\r'], StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries).ToList();
    }

    private static bool ParseBoolValue(string? val, bool defaultValue)
    {
        if (string.IsNullOrWhiteSpace(val)) return defaultValue;
        var s = val.Trim().ToLowerInvariant();
        if (s is "true" or "1" or "yes" or "y") return true;
        if (s is "false" or "0" or "no" or "n") return false;
        return defaultValue;
    }

    private static bool TryParseDurationSec(string? raw, out double seconds)
    {
        seconds = 0;
        if (string.IsNullOrWhiteSpace(raw)) return false;
        var s = raw.Trim();
        if (s.Contains(':'))
        {
            var parts = s.Split(':');
            if (parts.Length == 2 && double.TryParse(parts[0], NumberStyles.Float, CultureInfo.InvariantCulture, out double m) &&
                double.TryParse(parts[1], NumberStyles.Float, CultureInfo.InvariantCulture, out double sec))
            {
                seconds = m * 60.0 + sec;
                return true;
            }
            if (parts.Length == 3 && double.TryParse(parts[0], NumberStyles.Float, CultureInfo.InvariantCulture, out double h) &&
                double.TryParse(parts[1], NumberStyles.Float, CultureInfo.InvariantCulture, out double m2) &&
                double.TryParse(parts[2], NumberStyles.Float, CultureInfo.InvariantCulture, out double sec2))
            {
                seconds = h * 3600.0 + m2 * 60.0 + sec2;
                return true;
            }
        }
        return double.TryParse(s, NumberStyles.Float, CultureInfo.InvariantCulture, out seconds);
    }

    private static bool TryParseSpanSeconds(string? raw, out long seconds)
    {
        seconds = 0;
        if (string.IsNullOrWhiteSpace(raw)) return false;
        var s = raw.Trim().ToLowerInvariant();
        long mult = 86400; // default unit: days
        if (s.EndsWith('d')) { s = s[..^1]; mult = 86400; }
        else if (s.EndsWith('w')) { s = s[..^1]; mult = 7 * 86400; }
        else if (s.EndsWith('m')) { s = s[..^1]; mult = 30 * 86400; }
        else if (s.EndsWith('y')) { s = s[..^1]; mult = 365 * 86400; }
        else if (s.EndsWith('h')) { s = s[..^1]; mult = 3600; }
        if (double.TryParse(s.Trim(), NumberStyles.Float, CultureInfo.InvariantCulture, out double num) && num >= 0)
        {
            seconds = (long)Math.Round(num * mult);
            return true;
        }
        return false;
    }

    private static bool TryParseDateBound(string? raw, bool endOfDay, out long unix)
    {
        unix = 0;
        if (string.IsNullOrWhiteSpace(raw)) return false;
        var s = raw.Trim();
        if (long.TryParse(s, NumberStyles.Integer, CultureInfo.InvariantCulture, out long num))
        {
            if (num is >= 1900 and <= 2200) // year literal
            {
                var dtYear = endOfDay
                    ? new DateTimeOffset(new DateTime((int)num, 12, 31, 23, 59, 59), TimeSpan.Zero)
                    : new DateTimeOffset(new DateTime((int)num, 1, 1, 0, 0, 0), TimeSpan.Zero);
                unix = dtYear.ToUnixTimeSeconds();
                return true;
            }
            unix = num;
            return true;
        }
        if (DateTimeOffset.TryParse(s, CultureInfo.InvariantCulture, DateTimeStyles.AssumeLocal, out var dto))
        {
            if (endOfDay && !s.Contains(':'))
                dto = new DateTimeOffset(dto.Date.AddDays(1).AddSeconds(-1), dto.Offset);
            unix = dto.ToUnixTimeSeconds();
            return true;
        }
        return false;
    }

    private static string? ReadStr(JsonElement el, string prop) =>
        el.TryGetProperty(prop, out var v) && v.ValueKind == JsonValueKind.String ? v.GetString() : null;

    private static int ReadInt(JsonElement el, string prop, int fallback) =>
        el.TryGetProperty(prop, out var v) && v.ValueKind == JsonValueKind.Number && v.TryGetInt32(out int val) ? val : fallback;

    private static bool ReadBool(JsonElement el, string prop, out bool value)
    {
        value = false;
        if (!el.TryGetProperty(prop, out var v)) return false;
        if (v.ValueKind == JsonValueKind.True) { value = true; return true; }
        if (v.ValueKind == JsonValueKind.False) { value = false; return true; }
        return false;
    }
}
