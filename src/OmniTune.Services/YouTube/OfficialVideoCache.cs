using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text;
using System.Text.Json;
using System.Text.Json.Serialization;
using System.Text.RegularExpressions;
using OmniTune.Core.Models;
using OmniTune.Core.Storage;

namespace OmniTune.Services.YouTube;

public sealed record OfficialVideoCandidate(
    string VideoId,
    string Title,
    string Channel,
    string ThumbnailUrl,
    int DurationSec,
    bool IsOmv,
    bool IsUgc,
    double RankScore);

public sealed record OfficialVideoSegment(
    double AudioStart,
    double AudioEnd,
    double VideoStart,
    double Slope,
    double Score);

public sealed class OfficialVideoEntry
{
    public string A { get; set; } = "";
    public string V { get; set; } = "";
    public string T { get; set; } = "";
    public string C { get; set; } = "";
    public string Th { get; set; } = "";
    public int D { get; set; }
    public double S { get; set; }
    public double Cov { get; set; }
    public string Why { get; set; } = "";
    public bool M { get; set; }
    public int Ver { get; set; } = 1;
    public long At { get; set; }
    public List<OfficialVideoSegment> Seg { get; set; } = [];
    public List<string> Rej { get; set; } = [];
    public Dictionary<string, string> Tried { get; set; } = new(StringComparer.Ordinal);

    [JsonIgnore]
    public bool HasMatch => !string.IsNullOrEmpty(V);
}

public sealed partial class OfficialVideoCache
{
    public const int CurrentVersion = 1;
    public const int MaxEntries = 3000;
    public const long AutoNoneExpirySec = 30L * 86400;
    public const long NoCandidatesExpirySec = 7L * 86400;

    private static readonly string[] NonStudioKeywords =
    [
        "live", "concert", "tour", "festival", "performance",
        "session", "sessions", "unplugged", "acoustic", "stripped",
        "tiny desk", "kexp", "live lounge", "rehearsal", "soundcheck",
        "cover", "karaoke", "instrumental", "acapella", "a cappella",
        "remix", "bootleg", "mashup", "nightcore", "slowed",
        "reverb", "sped up", "8d", "bass boosted", "extended",
        "1 hour", "tribute", "parody", "lyric", "lyrics",
        "lyric video", "official audio", "audio only", "visualizer", "visualiser",
        "reaction", "review", "interview", "behind the scenes", "making of",
        "teaser", "trailer", "snippet", "tutorial", "fan made",
        "fan video", "unofficial"
    ];

    private sealed class StoreDto
    {
        public int Ver { get; set; } = CurrentVersion;
        public Dictionary<string, OfficialVideoEntry> Entries { get; set; } = new(StringComparer.Ordinal);
    }

    public static OfficialVideoCache Instance { get; } = new();

    private readonly string _cachePath;
    private readonly object _lock = new();
    private Dictionary<string, OfficialVideoEntry> _entries = new(StringComparer.Ordinal);
    private bool _loaded;

    public OfficialVideoCache() : this(null) { }

    public OfficialVideoCache(string? cacheFilePath)
    {
        _cachePath = string.IsNullOrWhiteSpace(cacheFilePath)
            ? AppPaths.OfficialVideosCacheFile
            : cacheFilePath;
    }

    private void EnsureLoadedLocked()
    {
        if (_loaded) return;
        _loaded = true;
        _entries = new Dictionary<string, OfficialVideoEntry>(StringComparer.Ordinal);

        if (!File.Exists(_cachePath)) return;
        try
        {
            var json = File.ReadAllText(_cachePath, Encoding.UTF8);
            if (string.IsNullOrWhiteSpace(json)) return;

            var store = JsonSerializer.Deserialize<StoreDto>(json, SafeStorage.JsonOpts);
            if (store is { Ver: CurrentVersion, Entries.Count: > 0 })
            {
                foreach (var kv in store.Entries)
                {
                    if (!string.IsNullOrEmpty(kv.Key) && kv.Value != null)
                        _entries[kv.Key] = NormalizeEntry(kv.Value);
                }
                return;
            }

            if (store is { Ver: CurrentVersion })
                return;

            // Fallback if file was stored as a flat dictionary
            var flat = JsonSerializer.Deserialize<Dictionary<string, OfficialVideoEntry>>(json, SafeStorage.JsonOpts);
            if (flat != null)
            {
                foreach (var kv in flat)
                {
                    if (!string.IsNullOrEmpty(kv.Key) && kv.Value != null && kv.Value.Ver == CurrentVersion)
                        _entries[kv.Key] = NormalizeEntry(kv.Value);
                }
            }
        }
        catch
        {
            _entries.Clear();
        }
    }

    private static OfficialVideoEntry NormalizeEntry(OfficialVideoEntry e)
    {
        e.Seg ??= [];
        e.Rej ??= [];
        e.Tried = e.Tried != null
            ? new Dictionary<string, string>(e.Tried, StringComparer.Ordinal)
            : new Dictionary<string, string>(StringComparer.Ordinal);
        return e;
    }

    private void SaveLocked()
    {
        var dto = new StoreDto
        {
            Ver = CurrentVersion,
            Entries = _entries
        };
        SafeStorage.WriteJson(_cachePath, dto);
    }

    public static bool IsExpired(OfficialVideoEntry entry, string? currentAudioVideoId = null, long? nowUnix = null)
    {
        if (entry.Ver != CurrentVersion) return true;
        if (!string.IsNullOrEmpty(currentAudioVideoId) &&
            !string.IsNullOrEmpty(entry.A) &&
            !string.Equals(entry.A, currentAudioVideoId, StringComparison.Ordinal))
        {
            return true;
        }

        if (entry.M) return false;
        if (!string.IsNullOrEmpty(entry.V)) return false;

        long now = nowUnix ?? DateTimeOffset.UtcNow.ToUnixTimeSeconds();
        long age = now - entry.At;
        if (age < 0) return true;

        bool isNoCandidates = entry.Why.Equals("no-candidates", StringComparison.OrdinalIgnoreCase) ||
                              entry.Why.Equals("no candidates", StringComparison.OrdinalIgnoreCase);
        long ttl = isNoCandidates ? NoCandidatesExpirySec : AutoNoneExpirySec;
        return age >= ttl;
    }

    public OfficialVideoEntry? Get(string trackKey, string? currentAudioVideoId = null)
    {
        if (string.IsNullOrWhiteSpace(trackKey)) return null;
        lock (_lock)
        {
            EnsureLoadedLocked();
            if (!_entries.TryGetValue(trackKey, out var entry)) return null;
            if (IsExpired(entry, currentAudioVideoId)) return null;
            return CloneEntry(entry);
        }
    }

    public OfficialVideoEntry? GetRaw(string trackKey)
    {
        if (string.IsNullOrWhiteSpace(trackKey)) return null;
        lock (_lock)
        {
            EnsureLoadedLocked();
            return _entries.TryGetValue(trackKey, out var entry) ? CloneEntry(entry) : null;
        }
    }

    public void Put(string trackKey, OfficialVideoEntry entry)
    {
        if (string.IsNullOrWhiteSpace(trackKey)) return;
        lock (_lock)
        {
            EnsureLoadedLocked();
            var copy = CloneEntry(entry);
            copy.Ver = CurrentVersion;
            if (copy.At <= 0)
                copy.At = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
            _entries[trackKey] = copy;
            EvictIfNeededLocked();
            SaveLocked();
        }
    }

    public void SetManual(
        string trackKey,
        string audioVideoId,
        OfficialVideoCandidate candidate,
        IReadOnlyList<OfficialVideoSegment>? segments = null,
        double score = 1.0,
        double coverage = 1.0)
    {
        var existing = GetRaw(trackKey);
        var entry = new OfficialVideoEntry
        {
            A = audioVideoId,
            V = candidate.VideoId,
            T = candidate.Title,
            C = candidate.Channel,
            Th = candidate.ThumbnailUrl,
            D = candidate.DurationSec,
            S = score,
            Cov = coverage,
            Why = "manual",
            M = true,
            Ver = CurrentVersion,
            At = DateTimeOffset.UtcNow.ToUnixTimeSeconds(),
            Seg = segments?.ToList() ?? [],
            Rej = existing?.Rej.Where(id => id != candidate.VideoId).Distinct(StringComparer.Ordinal).ToList() ?? [],
            Tried = existing?.Tried ?? new Dictionary<string, string>(StringComparer.Ordinal)
        };
        Put(trackKey, entry);
    }

    public void SetManualNone(string trackKey, string audioVideoId)
    {
        var existing = GetRaw(trackKey);
        var entry = new OfficialVideoEntry
        {
            A = audioVideoId,
            V = "",
            Why = "manual-none",
            M = true,
            Ver = CurrentVersion,
            At = DateTimeOffset.UtcNow.ToUnixTimeSeconds(),
            Rej = existing?.Rej.ToList() ?? [],
            Tried = existing?.Tried ?? new Dictionary<string, string>(StringComparer.Ordinal)
        };
        Put(trackKey, entry);
    }

    public void Reject(string trackKey, string videoId, string? audioVideoId = null)
    {
        if (string.IsNullOrWhiteSpace(trackKey) || string.IsNullOrWhiteSpace(videoId)) return;
        lock (_lock)
        {
            EnsureLoadedLocked();
            if (!_entries.TryGetValue(trackKey, out var entry))
            {
                entry = new OfficialVideoEntry
                {
                    A = audioVideoId ?? "",
                    Why = "none",
                    Ver = CurrentVersion,
                    At = DateTimeOffset.UtcNow.ToUnixTimeSeconds()
                };
                _entries[trackKey] = entry;
            }

            if (!entry.Rej.Contains(videoId, StringComparer.Ordinal))
                entry.Rej.Add(videoId);
            entry.Tried[videoId] = "rejected";

            if (string.Equals(entry.V, videoId, StringComparison.Ordinal))
            {
                entry.V = "";
                entry.T = "";
                entry.C = "";
                entry.Th = "";
                entry.D = 0;
                entry.S = 0;
                entry.Cov = 0;
                entry.M = false;
                entry.Why = "none";
                entry.Seg.Clear();
            }

            entry.At = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
            EvictIfNeededLocked();
            SaveLocked();
        }
    }

    public bool Remove(string trackKey)
    {
        if (string.IsNullOrWhiteSpace(trackKey)) return false;
        lock (_lock)
        {
            EnsureLoadedLocked();
            if (!_entries.Remove(trackKey)) return false;
            SaveLocked();
            return true;
        }
    }

    public void Clear()
    {
        lock (_lock)
        {
            _loaded = true;
            _entries.Clear();
            SaveLocked();
        }
    }

    public int Count
    {
        get
        {
            lock (_lock)
            {
                EnsureLoadedLocked();
                return _entries.Count;
            }
        }
    }

    private void EvictIfNeededLocked()
    {
        if (_entries.Count <= MaxEntries) return;
        int excess = _entries.Count - MaxEntries;
        foreach (var key in _entries.OrderBy(kv => kv.Value.At).Take(excess).Select(kv => kv.Key).ToList())
            _entries.Remove(key);
    }

    private static OfficialVideoEntry CloneEntry(OfficialVideoEntry src) => new()
    {
        A = src.A,
        V = src.V,
        T = src.T,
        C = src.C,
        Th = src.Th,
        D = src.D,
        S = src.S,
        Cov = src.Cov,
        Why = src.Why,
        M = src.M,
        Ver = src.Ver,
        At = src.At,
        Seg = [.. src.Seg],
        Rej = [.. src.Rej],
        Tried = new Dictionary<string, string>(src.Tried, StringComparer.Ordinal)
    };

    // ---- Ranking & Text Normalization (ShadeTube heuristics) ----------------------------------------

    public static string Normalize(string? text)
    {
        if (string.IsNullOrWhiteSpace(text)) return "";

        var decomposed = text.Normalize(NormalizationForm.FormD);
        var noMarks = new StringBuilder(decomposed.Length);
        foreach (char ch in decomposed)
        {
            if (CharUnicodeInfo.GetUnicodeCategory(ch) != UnicodeCategory.NonSpacingMark)
                noMarks.Append(ch);
        }

        var folded = noMarks.ToString().Normalize(NormalizationForm.FormC).ToLowerInvariant();
        var sb = new StringBuilder(folded.Length);
        foreach (char ch in folded)
        {
            if (ch is '\'' or '\u2019' or '\u2018' or '`')
                continue;
            sb.Append(char.IsLetterOrDigit(ch) ? ch : ' ');
        }

        return MultiSpaceRegex().Replace(sb.ToString(), " ").Trim();
    }

    public static string CoreTitle(string? title)
    {
        if (string.IsNullOrWhiteSpace(title)) return "";
        var s = ParenRegex().Replace(title, " ");
        s = BracketRegex().Replace(s, " ");
        s = FeatRegex().Replace(s, " ");
        s = TrailingDashRegex().Replace(s, "");
        s = MultiSpaceRegex().Replace(s, " ").Trim(' ', '-', '\u2013', '\u2014');
        return string.IsNullOrWhiteSpace(s) ? title.Trim() : s;
    }

    public static List<OfficialVideoCandidate> RankOfficialVideos(
        Track track,
        IReadOnlyList<OfficialVideoCandidate>? candidates)
    {
        if (candidates == null || candidates.Count == 0) return [];

        var coreTitle = CoreTitle(track.Name);
        var normTitle = Normalize(coreTitle);
        if (string.IsNullOrEmpty(normTitle)) normTitle = Normalize(track.Name);
        var titleWords = normTitle.Split(' ', StringSplitOptions.RemoveEmptyEntries);
        if (titleWords.Length == 0) return [];

        var primaryArtist = track.Artists.FirstOrDefault()?.Name ?? "";
        if (string.IsNullOrWhiteSpace(primaryArtist))
            primaryArtist = track.AlbumArtist;
        if (string.IsNullOrWhiteSpace(primaryArtist) && !string.Equals(track.ArtistLine, "Unknown Artist", StringComparison.OrdinalIgnoreCase))
            primaryArtist = track.ArtistLine.Split(',')[0].Trim();

        var normArtist = Normalize(primaryArtist);
        var noSpaceArtist = normArtist.Replace(" ", "", StringComparison.Ordinal);
        var artistWords = normArtist.Split(' ', StringSplitOptions.RemoveEmptyEntries);

        var catalogText = $" {Normalize($"{track.Name} {track.Album.Name}")} ";
        double durSec = track.DurationMs > 0 ? track.DurationMs / 1000.0 : 0;
        double minDur = durSec > 0 ? durSec - Math.Max(20.0, durSec * 0.12) : 0;
        double maxDur = durSec > 0 ? durSec + Math.Max(180.0, durSec * 0.75) : double.MaxValue;

        var bestById = new Dictionary<string, (OfficialVideoCandidate Candidate, double DurDiff)>(StringComparer.Ordinal);

        foreach (var cand in candidates)
        {
            if (string.IsNullOrWhiteSpace(cand.VideoId) || string.IsNullOrWhiteSpace(cand.Title))
                continue;

            var trimmedChannel = cand.Channel.Trim();
            if (trimmedChannel.EndsWith("- Topic", StringComparison.OrdinalIgnoreCase))
                continue;

            if (durSec > 0 && cand.DurationSec > 0 && (cand.DurationSec < minDur || cand.DurationSec > maxDur))
                continue;

            var normCand = Normalize(cand.Title);
            if (string.IsNullOrEmpty(normCand)) continue;
            var candPadded = $" {normCand} ";

            // Reject non-studio keywords unless present in the catalog title or album
            bool hasRejectedKeyword = false;
            foreach (var kw in NonStudioKeywords)
            {
                var kwPadded = $" {kw} ";
                if (candPadded.Contains(kwPadded, StringComparison.Ordinal) &&
                    !catalogText.Contains(kwPadded, StringComparison.Ordinal))
                {
                    hasRejectedKeyword = true;
                    break;
                }
            }
            if (hasRejectedKeyword) continue;

            var candTokens = normCand.Split(' ', StringSplitOptions.RemoveEmptyEntries).ToHashSet(StringComparer.Ordinal);
            var noSpaceCand = normCand.Replace(" ", "", StringComparison.Ordinal);

            int matchedTitleWords = 0;
            foreach (var w in titleWords)
            {
                if (candTokens.Contains(w) || (w.Length >= 4 && noSpaceCand.Contains(w, StringComparison.Ordinal)))
                    matchedTitleWords++;
            }
            if ((double)matchedTitleWords / titleWords.Length < 0.80)
                continue;

            var normChan = Normalize(trimmedChannel);
            var noSpaceChan = normChan.Replace(" ", "", StringComparison.Ordinal);
            var chanTokens = normChan.Split(' ', StringSplitOptions.RemoveEmptyEntries).ToHashSet(StringComparer.Ordinal);

            if (!string.IsNullOrEmpty(normArtist))
            {
                bool artistMatch =
                    normCand.Contains(normArtist, StringComparison.Ordinal) ||
                    normChan.Contains(normArtist, StringComparison.Ordinal) ||
                    (noSpaceArtist.Length >= 3 &&
                     (noSpaceCand.Contains(noSpaceArtist, StringComparison.Ordinal) ||
                      noSpaceChan.Contains(noSpaceArtist, StringComparison.Ordinal))) ||
                    (artistWords.Length > 1 &&
                     (artistWords.All(w => candTokens.Contains(w)) || artistWords.All(w => chanTokens.Contains(w))));

                if (!artistMatch) continue;
            }

            double score = 0;
            if (cand.IsOmv) score += 40.0;
            if (cand.IsUgc) score -= 15.0;

            bool exactChannel = !string.IsNullOrEmpty(normArtist) &&
                                (normChan == normArtist || noSpaceChan == noSpaceArtist);
            bool vevoChannel = !string.IsNullOrEmpty(noSpaceArtist) &&
                               noSpaceChan.Contains("vevo", StringComparison.Ordinal) &&
                               noSpaceChan.Contains(noSpaceArtist, StringComparison.Ordinal);
            if (exactChannel || vevoChannel)
                score += 20.0;

            bool artistRun = !string.IsNullOrEmpty(normArtist) &&
                             (normCand.Contains(normArtist, StringComparison.Ordinal) ||
                              (noSpaceArtist.Length >= 3 && noSpaceCand.Contains(noSpaceArtist, StringComparison.Ordinal)) ||
                              (!exactChannel && !vevoChannel && normChan.Contains(normArtist, StringComparison.Ordinal)));
            if (artistRun)
                score += 10.0;

            if (candPadded.Contains(" official music video ", StringComparison.Ordinal) ||
                candPadded.Contains(" official video ", StringComparison.Ordinal) ||
                candPadded.Contains(" official mv ", StringComparison.Ordinal) ||
                candPadded.Contains(" music video ", StringComparison.Ordinal) ||
                candPadded.Contains(" m v ", StringComparison.Ordinal))
            {
                score += 10.0;
            }

            double durDiff = (durSec > 0 && cand.DurationSec > 0) ? Math.Abs(cand.DurationSec - durSec) : 0.0;
            if (durDiff > 5.0)
                score -= Math.Min(25.0, (durDiff - 5.0) * 0.25);

            if (cand.RankScore > 0)
                score += Math.Clamp(cand.RankScore, 0.0, 20.0);

            if (score < 20.0) continue;

            var scored = cand with { RankScore = score };
            if (!bestById.TryGetValue(cand.VideoId, out var prev) || score > prev.Candidate.RankScore)
                bestById[cand.VideoId] = (scored, durDiff);
        }

        return bestById.Values
            .OrderByDescending(x => x.Candidate.RankScore)
            .ThenBy(x => x.DurDiff)
            .Take(4)
            .Select(x => x.Candidate)
            .ToList();
    }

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
