using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Net.Http;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;
using System.Threading;
using System.Threading.Tasks;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Core.Storage;

namespace OmniTune.Services.Lyrics;

public sealed partial class SongFactsService
{
    public const int MemoryCacheCapacity = 32;
    public const long HitTtlSec = 30L * 86400;
    public const long MissTtlSec = 3L * 86400;
    public const int MaxSongsPerRelation = 12;
    private const int CacheVersion = 1;

    private static readonly (string Key, SongRelationKind Kind, string Label)[] RelationMap =
    [
        ("samples", SongRelationKind.Samples, "Samples"),
        ("sampled_in", SongRelationKind.SampledIn, "Sampled in"),
        ("interpolates", SongRelationKind.Interpolates, "Interpolates"),
        ("interpolated_by", SongRelationKind.InterpolatedBy, "Interpolated by"),
        ("cover_of", SongRelationKind.CoverOf, "Cover of"),
        ("covered_by", SongRelationKind.CoveredBy, "Covered by"),
        ("remix_of", SongRelationKind.RemixOf, "Remix of"),
        ("remixed_by", SongRelationKind.RemixedBy, "Remixed by"),
        ("live_version_of", SongRelationKind.LiveVersionOf, "Live version of"),
        ("performed_live_as", SongRelationKind.PerformedLiveAs, "Performed live as")
    ];

    private sealed class CacheEntry
    {
        public string Key { get; init; } = "";
        public bool Found { get; init; }
        public long CachedAtUnix { get; init; }
        public SongInfoData? Info { get; init; }
    }

    private sealed class DiskDto
    {
        public int v { get; set; } = CacheVersion;
        public bool found { get; set; }
        public long at { get; set; }
        public SongInfoData? info { get; set; }
    }

    private readonly string _cacheDir;
    private readonly object _memLock = new();
    private readonly Dictionary<string, LinkedListNode<CacheEntry>> _lruMap = new(StringComparer.Ordinal);
    private readonly LinkedList<CacheEntry> _lruList = new();

    public SongFactsService() : this(null) { }

    public SongFactsService(string? cacheDir)
    {
        _cacheDir = string.IsNullOrWhiteSpace(cacheDir) ? AppPaths.SongInfoCacheDir : cacheDir;
    }

    public Task<SongInfoData?> GetSongFactsAsync(
        Track track,
        Func<string, string, CancellationToken, Task<List<SongRelationGroup>>>? fetchMbRelations = null,
        CancellationToken ct = default) =>
        GetSongInfoAsync(track, fetchMbRelations, ct);

    public async Task<SongInfoData?> GetSongInfoAsync(
        Track track,
        Func<string, string, CancellationToken, Task<List<SongRelationGroup>>>? fetchMbRelations = null,
        CancellationToken ct = default)
    {
        ArgumentNullException.ThrowIfNull(track);
        var artist0 = ExtractPrimaryArtist(track);
        var cleanTitle = CleanTitle(track.Name);
        if (string.IsNullOrWhiteSpace(cleanTitle)) return null;

        var cacheKey = BuildCacheKey(artist0, cleanTitle);
        if (TryGetCached(cacheKey, out var cached))
            return cached;

        bool transientError = false;
        SongInfoData? info = null;

        try
        {
            var songId = await SearchGeniusSongIdAsync(artist0, cleanTitle, track.Name, ct);
            if (songId > 0)
                info = await FetchGeniusSongAsync(songId, ct);
        }
        catch (OperationCanceledException) when (ct.IsCancellationRequested) { throw; }
        catch (GeniusBlockedException)
        {
            transientError = true;
        }
        catch
        {
            transientError = true;
        }

        if (fetchMbRelations != null && (info == null || info.Relations.Count == 0))
        {
            try
            {
                var mbRelations = await fetchMbRelations(artist0, cleanTitle, ct);
                if (mbRelations is { Count: > 0 })
                {
                    if (info == null)
                    {
                        info = new SongInfoData
                        {
                            Source = "MusicBrainz",
                            Title = cleanTitle,
                            Artist = artist0
                        };
                    }
                    else if (!info.Source.Contains("MusicBrainz", StringComparison.OrdinalIgnoreCase))
                    {
                        info.Source = string.IsNullOrEmpty(info.Source) ? "MusicBrainz" : $"{info.Source} + MusicBrainz";
                    }

                    MergeRelations(info.Relations, mbRelations);
                }
            }
            catch (OperationCanceledException) when (ct.IsCancellationRequested) { throw; }
            catch { }
        }

        bool hasData = info != null && (!string.IsNullOrWhiteSpace(info.Description) || info.Relations.Count > 0 || !string.IsNullOrWhiteSpace(info.Url));
        if (hasData && info != null)
        {
            StoreCache(cacheKey, found: true, info);
            return CloneInfo(info);
        }

        if (!transientError)
            StoreCache(cacheKey, found: false, info: null);

        return null;
    }

    private static async Task<long> SearchGeniusSongIdAsync(string artist0, string cleanTitle, string rawTitle, CancellationToken ct)
    {
        var query = string.IsNullOrWhiteSpace(artist0) ? cleanTitle : $"{artist0} {cleanTitle}";
        var qEncoded = Uri.EscapeDataString(query.Trim()).Replace("%20", "+");
        var url = $"https://genius.com/api/search/song?q={qEncoded}&per_page=10";

        using var doc = await GetGeniusJsonAsync(url, ct);
        if (doc == null) return 0;

        if (!doc.RootElement.TryGetProperty("response", out var response))
            return 0;

        var candidates = new List<JsonElement>();
        if (response.TryGetProperty("sections", out var sections) && sections.ValueKind == JsonValueKind.Array)
        {
            foreach (var sec in sections.EnumerateArray())
            {
                if (sec.TryGetProperty("hits", out var hits) && hits.ValueKind == JsonValueKind.Array)
                {
                    foreach (var hit in hits.EnumerateArray())
                    {
                        if (hit.TryGetProperty("result", out var res) && res.ValueKind == JsonValueKind.Object)
                            candidates.Add(res);
                    }
                }
            }
        }
        else if (response.TryGetProperty("hits", out var hits) && hits.ValueKind == JsonValueKind.Array)
        {
            foreach (var hit in hits.EnumerateArray())
            {
                if (hit.TryGetProperty("result", out var res) && res.ValueKind == JsonValueKind.Object)
                    candidates.Add(res);
            }
        }

        if (candidates.Count == 0) return 0;

        var normTitle = Normalize(cleanTitle);
        var titleTokens = Tokenize(normTitle);
        var normArtist = Normalize(artist0);
        var artistTokens = Tokenize(normArtist);
        bool wantsTranslation = rawTitle.Contains("translat", StringComparison.OrdinalIgnoreCase) ||
                                rawTitle.Contains("traduc", StringComparison.OrdinalIgnoreCase) ||
                                rawTitle.Contains("romaniz", StringComparison.OrdinalIgnoreCase);

        long bestId = 0;
        double bestScore = 0;

        foreach (var res in candidates)
        {
            long id = res.TryGetProperty("id", out var idEl) && idEl.ValueKind == JsonValueKind.Number ? idEl.GetInt64() : 0;
            if (id <= 0) continue;

            var candTitle = Str(res, "title");
            var candTitleFeat = Str(res, "title_with_featured");
            var candArtistNames = Str(res, "artist_names");
            var primaryArtist = res.TryGetProperty("primary_artist", out var pa) ? Str(pa, "name") : "";
            var candUrl = Str(res, "url");

            if (IsTranslationResult(primaryArtist, candArtistNames, candTitle, candUrl, artist0, wantsTranslation))
                continue;

            var normCandTitle = Normalize(CleanTitle(candTitle));
            if (string.IsNullOrEmpty(normCandTitle)) normCandTitle = Normalize(candTitle);
            var normCandFeat = Normalize(CleanTitle(candTitleFeat));

            double titleScore = ScoreTitle(normTitle, titleTokens, normCandTitle, normCandFeat);
            if (titleScore <= 0) continue;

            double artistScore = ScoreArtist(normArtist, artistTokens, Normalize(primaryArtist), Normalize(candArtistNames));
            if (!string.IsNullOrEmpty(normArtist) && artistScore <= 0) continue;

            double total = titleScore + artistScore;
            if (total > bestScore)
            {
                bestScore = total;
                bestId = id;
            }
        }

        return bestScore >= 60.0 ? bestId : 0;
    }

    private static async Task<SongInfoData?> FetchGeniusSongAsync(long songId, CancellationToken ct)
    {
        var url = $"https://genius.com/api/songs/{songId}?text_format=plain";
        using var doc = await GetGeniusJsonAsync(url, ct);
        if (doc == null) return null;

        if (!doc.RootElement.TryGetProperty("response", out var resp) ||
            !resp.TryGetProperty("song", out var song) ||
            song.ValueKind != JsonValueKind.Object)
        {
            return null;
        }

        var rawDesc = "";
        if (song.TryGetProperty("description", out var descEl))
        {
            if (descEl.ValueKind == JsonValueKind.Object)
                rawDesc = Str(descEl, "plain");
            else if (descEl.ValueKind == JsonValueKind.String)
                rawDesc = descEl.GetString() ?? "";
        }

        var primaryArtist = song.TryGetProperty("primary_artist", out var pa) ? Str(pa, "name") : "";
        var artistNames = Str(song, "artist_names");

        var info = new SongInfoData
        {
            Source = "Genius",
            Title = !string.IsNullOrEmpty(Str(song, "title")) ? Str(song, "title") : Str(song, "title_with_featured"),
            Artist = !string.IsNullOrEmpty(artistNames) ? artistNames : primaryArtist,
            Url = Str(song, "url"),
            Description = FormatDescription(rawDesc),
            Relations = ExtractGeniusRelations(song)
        };

        return info;
    }

    private static async Task<JsonDocument?> GetGeniusJsonAsync(string url, CancellationToken ct)
    {
        using var req = new HttpRequestMessage(HttpMethod.Get, url);
        req.Headers.TryAddWithoutValidation("Accept", "application/json, text/plain, */*");
        req.Headers.TryAddWithoutValidation("Referer", "https://genius.com/");

        using var resp = await HttpHelper.Client.SendAsync(req, ct);
        var contentType = resp.Content.Headers.ContentType?.MediaType ?? "";
        var body = await resp.Content.ReadAsStringAsync(ct);
        var trimmed = body.TrimStart();

        if (trimmed.StartsWith('<') || contentType.Contains("html", StringComparison.OrdinalIgnoreCase))
            throw new GeniusBlockedException("Genius returned HTML bot check");

        if ((int)resp.StatusCode is 403 or 429 or >= 500)
            throw new GeniusBlockedException($"Genius HTTP {(int)resp.StatusCode}");

        if (!resp.IsSuccessStatusCode || string.IsNullOrWhiteSpace(trimmed))
            return null;

        return JsonDocument.Parse(trimmed);
    }

    public static string FormatDescription(string? raw)
    {
        if (string.IsNullOrWhiteSpace(raw)) return "";

        var text = raw.Replace('\u00A0', ' ')
                      .Replace("\r\n", "\n", StringComparison.Ordinal)
                      .Replace('\r', '\n');

        var lines = text.Split('\n');
        var kept = new List<string>(lines.Length);
        bool lastBlank = true;

        foreach (var rawLine in lines)
        {
            var line = MultiInlineSpaceRegex().Replace(rawLine.Trim(), " ");
            if (string.IsNullOrEmpty(line))
            {
                if (!lastBlank)
                {
                    kept.Add("");
                    lastBlank = true;
                }
                continue;
            }

            if (IsStandaloneUrlLine(line))
                continue;

            kept.Add(line);
            lastBlank = false;
        }

        while (kept.Count > 0 && string.IsNullOrEmpty(kept[^1]))
            kept.RemoveAt(kept.Count - 1);

        var formatted = string.Join("\n", kept).Trim();
        if (string.IsNullOrEmpty(formatted) || formatted == "?")
            return "";

        return formatted;
    }

    private static bool IsStandaloneUrlLine(string line)
    {
        if (line.IndexOfAny([' ', '\t']) >= 0) return false;
        return line.StartsWith("http://", StringComparison.OrdinalIgnoreCase) ||
               line.StartsWith("https://", StringComparison.OrdinalIgnoreCase) ||
               line.StartsWith("www.", StringComparison.OrdinalIgnoreCase);
    }

    private static List<SongRelationGroup> ExtractGeniusRelations(JsonElement song)
    {
        var groups = new List<SongRelationGroup>();
        if (!song.TryGetProperty("song_relationships", out var rels) || rels.ValueKind != JsonValueKind.Array)
            return groups;

        var byKind = new Dictionary<SongRelationKind, SongRelationGroup>();

        foreach (var rel in rels.EnumerateArray())
        {
            var relType = Str(rel, "relationship_type");
            if (string.IsNullOrEmpty(relType)) relType = Str(rel, "type");
            if (string.IsNullOrEmpty(relType)) continue;

            var match = RelationMap.FirstOrDefault(m => string.Equals(m.Key, relType, StringComparison.OrdinalIgnoreCase));
            if (string.IsNullOrEmpty(match.Key)) continue;

            if (!rel.TryGetProperty("songs", out var songsArr) || songsArr.ValueKind != JsonValueKind.Array)
                continue;

            if (!byKind.TryGetValue(match.Kind, out var group))
            {
                group = new SongRelationGroup
                {
                    Kind = match.Kind,
                    Label = match.Label
                };
                byKind[match.Kind] = group;
            }

            var seen = group.Songs
                .Select(s => $"{Normalize(s.Title)}|{Normalize(s.MainArtist)}")
                .ToHashSet(StringComparer.Ordinal);

            foreach (var s in songsArr.EnumerateArray())
            {
                if (group.Songs.Count >= MaxSongsPerRelation) break;
                if (s.ValueKind != JsonValueKind.Object) continue;

                var title = Str(s, "title");
                if (string.IsNullOrEmpty(title)) title = Str(s, "full_title");
                if (string.IsNullOrEmpty(title)) continue;

                var mainArtist = s.TryGetProperty("primary_artist", out var pa) ? Str(pa, "name") : "";
                var artist = Str(s, "artist_names");
                if (string.IsNullOrEmpty(artist)) artist = mainArtist;
                if (string.IsNullOrEmpty(mainArtist)) mainArtist = artist;

                var key = $"{Normalize(title)}|{Normalize(mainArtist)}";
                if (!seen.Add(key)) continue;

                var image = Str(s, "song_art_image_thumbnail_url");
                if (string.IsNullOrEmpty(image)) image = Str(s, "header_image_thumbnail_url");
                if (string.IsNullOrEmpty(image)) image = Str(s, "song_art_image_url");

                int year = 0;
                if (s.TryGetProperty("release_date_components", out var rdc) &&
                    rdc.ValueKind == JsonValueKind.Object &&
                    rdc.TryGetProperty("year", out var yrEl) &&
                    yrEl.ValueKind == JsonValueKind.Number)
                {
                    year = yrEl.GetInt32();
                }
                else
                {
                    var disp = Str(s, "release_date_for_display");
                    var ym = YearRegex().Match(disp);
                    if (ym.Success) int.TryParse(ym.Value, out year);
                }

                group.Songs.Add(new RelatedSong
                {
                    Title = title,
                    Artist = artist,
                    MainArtist = mainArtist,
                    ImageUrl = image,
                    Year = year,
                    Url = Str(s, "url")
                });
            }
        }

        foreach (var (_, kind, _) in RelationMap)
        {
            if (byKind.TryGetValue(kind, out var g) && g.Songs.Count > 0)
                groups.Add(g);
        }

        return groups;
    }

    public static void MergeRelations(List<SongRelationGroup> target, IEnumerable<SongRelationGroup>? incoming)
    {
        if (incoming == null) return;

        foreach (var srcGroup in incoming)
        {
            if (srcGroup?.Songs == null || srcGroup.Songs.Count == 0) continue;

            var existing = target.FirstOrDefault(g => g.Kind == srcGroup.Kind);
            if (existing == null)
            {
                var mappedLabel = RelationMap.FirstOrDefault(m => m.Kind == srcGroup.Kind).Label;
                var label = !string.IsNullOrWhiteSpace(srcGroup.Label)
                    ? srcGroup.Label
                    : (!string.IsNullOrWhiteSpace(mappedLabel) ? mappedLabel : srcGroup.Kind.ToString());
                existing = new SongRelationGroup { Kind = srcGroup.Kind, Label = label };
                target.Add(existing);
            }

            var seen = existing.Songs
                .Select(s => $"{Normalize(s.Title)}|{Normalize(string.IsNullOrEmpty(s.MainArtist) ? s.Artist : s.MainArtist)}")
                .ToHashSet(StringComparer.Ordinal);

            foreach (var song in srcGroup.Songs)
            {
                if (existing.Songs.Count >= MaxSongsPerRelation) break;
                if (song == null || string.IsNullOrWhiteSpace(song.Title)) continue;

                var main = string.IsNullOrEmpty(song.MainArtist) ? song.Artist : song.MainArtist;
                var key = $"{Normalize(song.Title)}|{Normalize(main)}";
                if (!seen.Add(key)) continue;

                existing.Songs.Add(new RelatedSong
                {
                    Title = song.Title,
                    Artist = song.Artist,
                    MainArtist = song.MainArtist,
                    ImageUrl = song.ImageUrl,
                    Year = song.Year,
                    Url = song.Url
                });
            }
        }

        target.RemoveAll(g => g.Songs.Count == 0);
        target.Sort((a, b) => a.Kind.CompareTo(b.Kind));
    }

    private static bool IsTranslationResult(
        string primaryArtist,
        string artistNames,
        string title,
        string url,
        string expectedArtist,
        bool wantsTranslation)
    {
        if (wantsTranslation) return false;

        var combinedArtist = $"{primaryArtist} {artistNames}".ToLowerInvariant();
        if (!expectedArtist.Contains("genius", StringComparison.OrdinalIgnoreCase) &&
            (combinedArtist.Contains("genius", StringComparison.Ordinal) ||
             url.Contains("genius-english-translations", StringComparison.OrdinalIgnoreCase) ||
             url.Contains("genius-traduc", StringComparison.OrdinalIgnoreCase) ||
             url.Contains("genius-translations", StringComparison.OrdinalIgnoreCase)))
        {
            if (combinedArtist.Contains("translat", StringComparison.Ordinal) ||
                combinedArtist.Contains("traduc", StringComparison.Ordinal) ||
                combinedArtist.Contains("traduç", StringComparison.Ordinal) ||
                combinedArtist.Contains("übersetz", StringComparison.Ordinal) ||
                combinedArtist.Contains("romaniz", StringComparison.Ordinal) ||
                combinedArtist.Contains("tłumacz", StringComparison.Ordinal) ||
                combinedArtist.Contains("türkiye", StringComparison.Ordinal) ||
                combinedArtist.StartsWith("genius ", StringComparison.Ordinal))
            {
                return true;
            }
        }

        var lowerTitle = title.ToLowerInvariant();
        return lowerTitle.Contains("(english translation)", StringComparison.Ordinal) ||
               lowerTitle.Contains("(traduction", StringComparison.Ordinal) ||
               lowerTitle.Contains("(traducción", StringComparison.Ordinal) ||
               lowerTitle.Contains("(romanized)", StringComparison.Ordinal);
    }

    private static double ScoreTitle(string normTitle, HashSet<string> titleTokens, string normCand, string normCandFeat)
    {
        if (string.IsNullOrEmpty(normTitle) || string.IsNullOrEmpty(normCand)) return 0;

        double best = 0;
        foreach (var cand in new[] { normCand, normCandFeat })
        {
            if (string.IsNullOrEmpty(cand)) continue;
            if (cand == normTitle)
            {
                best = Math.Max(best, 55.0);
                continue;
            }
            if (cand.Contains(normTitle, StringComparison.Ordinal) || normTitle.Contains(cand, StringComparison.Ordinal))
                best = Math.Max(best, 40.0);

            if (titleTokens.Count > 0)
            {
                var candTokens = Tokenize(cand);
                int overlap = titleTokens.Count(t => candTokens.Contains(t));
                double ratio = (double)overlap / titleTokens.Count;
                if (ratio >= 0.7)
                    best = Math.Max(best, 38.0 * ratio);
            }
        }
        return best;
    }

    private static double ScoreArtist(string normArtist, HashSet<string> artistTokens, string normPrimary, string normAllArtists)
    {
        if (string.IsNullOrEmpty(normArtist)) return 20.0;

        double best = 0;
        foreach (var cand in new[] { normPrimary, normAllArtists })
        {
            if (string.IsNullOrEmpty(cand)) continue;
            if (cand == normArtist)
            {
                best = Math.Max(best, 45.0);
                continue;
            }
            if (normArtist.Length >= 3 && (cand.Contains(normArtist, StringComparison.Ordinal) || normArtist.Contains(cand, StringComparison.Ordinal)))
                best = Math.Max(best, 32.0);

            if (artistTokens.Count > 0)
            {
                var candTokens = Tokenize(cand);
                int overlap = artistTokens.Count(t => candTokens.Contains(t));
                if (overlap > 0)
                    best = Math.Max(best, 28.0 * overlap / artistTokens.Count);
            }
        }
        return best;
    }

    public static string CleanTitle(string? title)
    {
        if (string.IsNullOrWhiteSpace(title)) return "";
        var s = ParenRegex().Replace(title, " ");
        s = BracketRegex().Replace(s, " ");
        s = FeatRegex().Replace(s, " ");
        s = TrailingDashRegex().Replace(s, "");
        s = MultiInlineSpaceRegex().Replace(s, " ").Trim(' ', '-', '\u2013', '\u2014');
        return string.IsNullOrWhiteSpace(s) ? title.Trim() : s;
    }

    private static string ExtractPrimaryArtist(Track track)
    {
        var first = track.Artists.FirstOrDefault()?.Name;
        if (!string.IsNullOrWhiteSpace(first)) return first.Trim();
        if (!string.IsNullOrWhiteSpace(track.AlbumArtist)) return track.AlbumArtist.Trim();
        if (!string.IsNullOrWhiteSpace(track.ArtistLine) &&
            !string.Equals(track.ArtistLine, "Unknown Artist", StringComparison.OrdinalIgnoreCase))
        {
            return track.ArtistLine.Split(',')[0].Trim();
        }
        return "";
    }

    private static string BuildCacheKey(string artist0, string cleanTitle) =>
        $"{Normalize(artist0)}|{Normalize(cleanTitle)}";

    private string DiskFilePath(string key)
    {
        bool safe = key.Length is > 0 and <= 80 &&
                    key.All(c => char.IsAsciiLetterOrDigit(c) || c == '-' || c == '_');
        var fileName = safe ? $"{key}.json" : $"n{Fnv1a64(key):x16}.json";
        return Path.Combine(_cacheDir, fileName);
    }

    public static ulong Fnv1a64(string text)
    {
        ulong hash = 14695981039346656037UL;
        foreach (byte b in Encoding.UTF8.GetBytes(text))
        {
            hash ^= b;
            hash *= 1099511628211UL;
        }
        return hash;
    }

    private bool TryGetCached(string key, out SongInfoData? info)
    {
        long now = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
        lock (_memLock)
        {
            if (_lruMap.TryGetValue(key, out var node))
            {
                if (!IsExpired(node.Value.Found, node.Value.CachedAtUnix, now))
                {
                    _lruList.Remove(node);
                    _lruList.AddFirst(node);
                    info = node.Value.Found && node.Value.Info != null ? CloneInfo(node.Value.Info) : null;
                    return true;
                }
                _lruList.Remove(node);
                _lruMap.Remove(key);
            }
        }

        var path = DiskFilePath(key);
        if (!File.Exists(path))
        {
            info = null;
            return false;
        }

        var dto = SafeStorage.ReadJson<DiskDto>(path);
        if (dto.v != CacheVersion || dto.at <= 0 || IsExpired(dto.found, dto.at, now))
        {
            info = null;
            return false;
        }

        var cloned = dto.found && dto.info != null ? CloneInfo(dto.info) : null;
        PutMemory(new CacheEntry
        {
            Key = key,
            Found = dto.found && cloned != null,
            CachedAtUnix = dto.at,
            Info = cloned
        });

        info = cloned != null ? CloneInfo(cloned) : null;
        return true;
    }

    private void StoreCache(string key, bool found, SongInfoData? info)
    {
        long now = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
        var memEntry = new CacheEntry
        {
            Key = key,
            Found = found && info != null,
            CachedAtUnix = now,
            Info = info != null ? CloneInfo(info) : null
        };
        PutMemory(memEntry);

        try
        {
            var dto = new DiskDto
            {
                v = CacheVersion,
                found = memEntry.Found,
                at = now,
                info = memEntry.Info
            };
            SafeStorage.WriteJson(DiskFilePath(key), dto);
        }
        catch { }
    }

    private void PutMemory(CacheEntry entry)
    {
        lock (_memLock)
        {
            if (_lruMap.TryGetValue(entry.Key, out var existing))
            {
                _lruList.Remove(existing);
                _lruMap.Remove(entry.Key);
            }

            var node = new LinkedListNode<CacheEntry>(entry);
            _lruList.AddFirst(node);
            _lruMap[entry.Key] = node;

            while (_lruList.Count > MemoryCacheCapacity && _lruList.Last is { } tail)
            {
                _lruMap.Remove(tail.Value.Key);
                _lruList.RemoveLast();
            }
        }
    }

    private static bool IsExpired(bool found, long cachedAtUnix, long nowUnix)
    {
        long age = nowUnix - cachedAtUnix;
        if (age < 0) return true;
        return age >= (found ? HitTtlSec : MissTtlSec);
    }

    public void ClearMemoryCache()
    {
        lock (_memLock)
        {
            _lruMap.Clear();
            _lruList.Clear();
        }
    }

    private static SongInfoData CloneInfo(SongInfoData src) => new()
    {
        Source = src.Source,
        Title = src.Title,
        Artist = src.Artist,
        Url = src.Url,
        Description = src.Description,
        Relations = src.Relations.Select(g => new SongRelationGroup
        {
            Kind = g.Kind,
            Label = g.Label,
            Songs = g.Songs.Select(s => new RelatedSong
            {
                Title = s.Title,
                Artist = s.Artist,
                MainArtist = s.MainArtist,
                ImageUrl = s.ImageUrl,
                Year = s.Year,
                Url = s.Url
            }).ToList()
        }).ToList()
    };

    private static string Normalize(string? text)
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
        return MultiInlineSpaceRegex().Replace(sb.ToString(), " ").Trim();
    }

    private static HashSet<string> Tokenize(string norm) =>
        norm.Split(' ', StringSplitOptions.RemoveEmptyEntries).ToHashSet(StringComparer.Ordinal);

    private static string Str(JsonElement el, string prop) =>
        el.ValueKind == JsonValueKind.Object && el.TryGetProperty(prop, out var v) && v.ValueKind == JsonValueKind.String
            ? (v.GetString() ?? "")
            : "";

    private sealed class GeniusBlockedException(string message) : Exception(message);

    [GeneratedRegex(@"\s+")]
    private static partial Regex MultiInlineSpaceRegex();

    [GeneratedRegex(@"\([^)]*\)")]
    private static partial Regex ParenRegex();

    [GeneratedRegex(@"\[[^\]]*\]")]
    private static partial Regex BracketRegex();

    [GeneratedRegex(@"\b(?:feat\.?|ft\.?|featuring)\b.*$", RegexOptions.IgnoreCase)]
    private static partial Regex FeatRegex();

    [GeneratedRegex(@"\s+[-\u2013\u2014]\s+.*$")]
    private static partial Regex TrailingDashRegex();

    [GeneratedRegex(@"\b(19|20)\d{2}\b")]
    private static partial Regex YearRegex();
}
