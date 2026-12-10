using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Net.Http;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Threading;
using System.Threading.Tasks;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Core.Storage;

namespace OmniTune.Services.MusicBrainz;

public sealed class ArtistGenreCacheEntry
{
    public List<string> Genres { get; set; } = [];
    public long FetchedUnix { get; set; }
    public string Mbid { get; set; } = "";
}

public sealed class ArtistGenresStore
{
    private readonly object _lock = new();
    private Dictionary<string, ArtistGenreCacheEntry> _entries = new(StringComparer.OrdinalIgnoreCase);
    private bool _loaded;

    public void EnsureLoaded()
    {
        if (_loaded) return;
        lock (_lock)
        {
            if (_loaded) return;
            _entries = SafeStorage.ReadJson<Dictionary<string, ArtistGenreCacheEntry>>(AppPaths.ArtistGenresFile);
            _entries = new Dictionary<string, ArtistGenreCacheEntry>(_entries, StringComparer.OrdinalIgnoreCase);
            _loaded = true;
        }
    }

    public IReadOnlyList<string> GetCached(string artistName)
    {
        EnsureLoaded();
        lock (_lock)
        {
            return _entries.TryGetValue(artistName.Trim(), out var e) ? e.Genres : [];
        }
    }

    public Dictionary<string, IReadOnlyList<string>> GetSnapshot()
    {
        EnsureLoaded();
        lock (_lock)
        {
            var dict = new Dictionary<string, IReadOnlyList<string>>(StringComparer.OrdinalIgnoreCase);
            foreach (var kv in _entries)
                if (kv.Value.Genres.Count > 0)
                    dict[kv.Key] = [.. kv.Value.Genres];
            return dict;
        }
    }

    public bool NeedsRefresh(string artistName)
    {
        EnsureLoaded();
        lock (_lock)
        {
            if (!_entries.TryGetValue(artistName.Trim(), out var e)) return true;
            long age = DateTimeOffset.UtcNow.ToUnixTimeSeconds() - e.FetchedUnix;
            return e.Genres.Count > 0 ? age > 180L * 86400L : age > 30L * 86400L;
        }
    }

    public void Set(string artistName, IReadOnlyList<string> genres, string mbid = "")
    {
        EnsureLoaded();
        lock (_lock)
        {
            _entries[artistName.Trim()] = new ArtistGenreCacheEntry
            {
                Genres = [.. genres],
                FetchedUnix = DateTimeOffset.UtcNow.ToUnixTimeSeconds(),
                Mbid = mbid
            };
            SafeStorage.WriteJson(AppPaths.ArtistGenresFile, _entries);
        }
    }
}

public sealed class MusicBrainzClient
{
    private const string MbBase = "https://musicbrainz.org/ws/2";
    private DateTime _lastReqUtc = DateTime.MinValue;
    private readonly SemaphoreSlim _rateGate = new(1, 1);
    private readonly ConcurrentDictionary<string, string> _memCache = new(StringComparer.Ordinal);
    public ArtistGenresStore GenresStore { get; } = new();

    private static string DiskCacheDir => Path.Combine(AppPaths.CacheDir, "mb");

    private async Task<JsonDocument?> GetMbAsync(string path, CancellationToken ct)
    {
        if (_memCache.TryGetValue(path, out var hit))
            return JsonDocument.Parse(hit);

        string diskPath = Path.Combine(DiskCacheDir, Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(path))).ToLowerInvariant()[..16] + ".json");
        try
        {
            if (File.Exists(diskPath) && DateTime.UtcNow - File.GetLastWriteTimeUtc(diskPath) < TimeSpan.FromDays(14))
            {
                var txt = await File.ReadAllTextAsync(diskPath, ct);
                if (!string.IsNullOrWhiteSpace(txt))
                {
                    if (_memCache.Count > 120) _memCache.Clear();
                    _memCache[path] = txt;
                    return JsonDocument.Parse(txt);
                }
            }
        }
        catch { }

        await _rateGate.WaitAsync(ct);
        try
        {
            var elapsed = (DateTime.UtcNow - _lastReqUtc).TotalMilliseconds;
            if (elapsed < 1050) await Task.Delay((int)(1050 - elapsed), ct);
            _lastReqUtc = DateTime.UtcNow;

            string sep = path.Contains('?') ? "&" : "?";
            using var req = new HttpRequestMessage(HttpMethod.Get, $"{MbBase}/{path}{sep}fmt=json");
            req.Headers.UserAgent.ParseAdd("OmniTune/0.2.0 (https://github.com/soupashh-ship-it/OmniTune-Windows)");
            using var resp = await HttpHelper.NeutralClient.SendAsync(req, ct);
            if (!resp.IsSuccessStatusCode) return null;
            var json = await resp.Content.ReadAsStringAsync(ct);
            if (string.IsNullOrWhiteSpace(json)) return null;

            if (_memCache.Count > 120) _memCache.Clear();
            _memCache[path] = json;
            try
            {
                Directory.CreateDirectory(DiskCacheDir);
                await File.WriteAllTextAsync(diskPath, json, ct);
            }
            catch { }
            return JsonDocument.Parse(json);
        }
        catch { return null; }
        finally { _rateGate.Release(); }
    }

    public async Task<List<Track>> SearchRecordingsAsync(string query, int limit = 20, CancellationToken ct = default)
    {
        var list = new List<Track>();
        using var doc = await GetMbAsync($"recording/?query={Uri.EscapeDataString(query)}&limit={limit}", ct);
        if (doc == null) return list;

        if (doc.RootElement.TryGetProperty("recordings", out var recs))
        {
            foreach (var r in recs.EnumerateArray())
            {
                var id = r.GetProperty("id").GetString() ?? "";
                var title = r.GetProperty("title").GetString() ?? "";
                int dur = r.TryGetProperty("length", out var len) && len.ValueKind == JsonValueKind.Number ? len.GetInt32() : 0;

                var artists = new List<ArtistRef>();
                if (r.TryGetProperty("artist-credit", out var ac))
                {
                    foreach (var c in ac.EnumerateArray())
                    {
                        if (c.TryGetProperty("artist", out var art))
                        {
                            artists.Add(new ArtistRef
                            {
                                Id = art.GetProperty("id").GetString() ?? "",
                                Name = art.GetProperty("name").GetString() ?? ""
                            });
                        }
                    }
                }

                var album = new AlbumRef();
                if (r.TryGetProperty("releases", out var rels) && rels.GetArrayLength() > 0)
                {
                    var rel = rels[0];
                    album.Name = rel.TryGetProperty("title", out var rt) ? (rt.GetString() ?? "") : "";
                    if (rel.TryGetProperty("release-group", out var rg) && rg.TryGetProperty("id", out var rgId))
                    {
                        album.Id = rgId.GetString() ?? "";
                        album.Images = CoverArt(album.Id);
                    }
                }

                list.Add(new Track { Id = id, Name = title, DurationMs = dur, Artists = artists, Album = album });
            }
        }
        return list;
    }

    public async Task<Album?> GetAlbumAsync(string releaseGroupMbid, CancellationToken ct = default)
    {
        using var rgDoc = await GetMbAsync($"release-group/{releaseGroupMbid}?inc=releases+artists", ct);
        if (rgDoc == null) return null;
        var root = rgDoc.RootElement;
        var album = new Album
        {
            Id = releaseGroupMbid,
            Name = root.TryGetProperty("title", out var t) ? (t.GetString() ?? "Album") : "Album",
            FirstReleaseDate = root.TryGetProperty("first-release-date", out var d) ? (d.GetString() ?? "") : "",
            Images = CoverArt(releaseGroupMbid)
        };
        if (root.TryGetProperty("releases", out var rels) && rels.GetArrayLength() > 0)
        {
            var relId = rels[0].GetProperty("id").GetString() ?? "";
            using var relDoc = await GetMbAsync($"release/{relId}?inc=recordings+artist-credits", ct);
            if (relDoc != null && relDoc.RootElement.TryGetProperty("media", out var media))
            {
                int num = 1;
                foreach (var med in media.EnumerateArray())
                {
                    if (!med.TryGetProperty("tracks", out var trs)) continue;
                    foreach (var tr in trs.EnumerateArray())
                    {
                        var title = tr.TryGetProperty("title", out var tn) ? (tn.GetString() ?? "Track") : "Track";
                        int len = tr.TryGetProperty("length", out var lp) && lp.ValueKind == JsonValueKind.Number ? lp.GetInt32() : 0;
                        album.Tracks.Add(new Track
                        {
                            Id = tr.TryGetProperty("id", out var tid) ? (tid.GetString() ?? "") : "",
                            Name = title,
                            DurationMs = len,
                            TrackNumber = num++,
                            Album = new AlbumRef { Id = album.Id, Name = album.Name, Images = album.Images }
                        });
                    }
                }
            }
        }
        album.TotalTracks = album.Tracks.Count;
        return album;
    }

    public async Task<List<Shelf>> GetOpenCatalogHomeAsync(CancellationToken ct = default)
    {
        var shelves = new List<Shelf>();
        try
        {
            var json = await HttpHelper.Client.GetStringAsync("https://api.listenbrainz.org/1/explore/fresh-releases?days=14", ct);
            using var doc = JsonDocument.Parse(json);
            if (doc.RootElement.TryGetProperty("payload", out var payload) &&
                payload.TryGetProperty("releases", out var releases))
            {
                var shelf = new Shelf { Title = "Fresh Releases", Label = "LISTENBRAINZ · OPEN CATALOG" };
                foreach (var rel in releases.EnumerateArray())
                {
                    var title = rel.TryGetProperty("release_name", out var rn) ? (rn.GetString() ?? "") : "";
                    var artist = rel.TryGetProperty("artist_credit_name", out var an) ? (an.GetString() ?? "") : "";
                    var rgId = rel.TryGetProperty("release_group_mbid", out var rg) ? (rg.GetString() ?? "") : "";
                    if (string.IsNullOrEmpty(title) || string.IsNullOrEmpty(rgId)) continue;
                    shelf.Items.Add(new CardItem
                    {
                        Kind = CardKind.Album,
                        Id = rgId,
                        Title = title,
                        Subtitle = artist,
                        Images = CoverArt(rgId)
                    });
                    if (shelf.Items.Count >= 18) break;
                }
                if (shelf.Items.Count > 0) shelves.Add(shelf);
            }
        }
        catch { }
        return shelves;
    }

    public static List<MediaImage> CoverArt(string releaseGroupMbid)
    {
        if (string.IsNullOrEmpty(releaseGroupMbid)) return [];
        return
        [
            new MediaImage { Url = $"https://coverartarchive.org/release-group/{releaseGroupMbid}/front-250", Width = 250, Height = 250 },
            new MediaImage { Url = $"https://coverartarchive.org/release-group/{releaseGroupMbid}/front-500", Width = 500, Height = 500 },
            new MediaImage { Url = $"https://coverartarchive.org/release-group/{releaseGroupMbid}/front-1200", Width = 1200, Height = 1200 }
        ];
    }

    public async Task<string> GetWikipediaBioAsync(string artistName, CancellationToken ct = default)
    {
        try
        {
            var url = $"https://en.wikipedia.org/api/rest_v1/page/summary/{Uri.EscapeDataString(artistName)}";
            var json = await HttpHelper.Client.GetStringAsync(url, ct);
            using var doc = JsonDocument.Parse(json);
            return doc.RootElement.TryGetProperty("extract", out var ex) ? (ex.GetString() ?? "") : "";
        }
        catch { return ""; }
    }

    public async Task<List<Artist>> SearchArtistsAsync(string query, int limit = 5, CancellationToken ct = default)
    {
        var list = new List<Artist>();
        if (string.IsNullOrWhiteSpace(query)) return list;
        using var doc = await GetMbAsync($"artist/?query={Uri.EscapeDataString(query)}&limit={limit}", ct);
        if (doc == null || !doc.RootElement.TryGetProperty("artists", out var arr)) return list;
        foreach (var el in arr.EnumerateArray())
        {
            var art = ParseArtistElement(el);
            if (!string.IsNullOrEmpty(art.Id)) list.Add(art);
        }
        return list;
    }

    public async Task<Artist?> GetArtistAsync(string mbid, CancellationToken ct = default)
    {
        if (string.IsNullOrWhiteSpace(mbid)) return null;
        using var doc = await GetMbAsync($"artist/{Uri.EscapeDataString(mbid)}?inc=tags+genres+url-rels", ct);
        if (doc == null) return null;
        return ParseArtistElement(doc.RootElement);
    }

    public async Task<List<string>> GetArtistGenresAsync(string mbid, string artistName, CancellationToken ct = default)
    {
        if (!string.IsNullOrWhiteSpace(artistName) && !GenresStore.NeedsRefresh(artistName))
            return [.. GenresStore.GetCached(artistName)];

        if (string.IsNullOrEmpty(mbid) && !string.IsNullOrEmpty(artistName))
        {
            var q = Uri.EscapeDataString($"artist:\"{artistName.Replace("\"", "")}\"");
            using var sdoc = await GetMbAsync($"artist/?query={q}&limit=5", ct);
            if (sdoc != null && sdoc.RootElement.TryGetProperty("artists", out var arr))
            {
                string folded = FoldSimple(artistName);
                int bestVotes = -1;
                foreach (var a in arr.EnumerateArray())
                {
                    int score = a.TryGetProperty("score", out var sc) && sc.ValueKind == JsonValueKind.Number ? sc.GetInt32() : 0;
                    var nm = a.TryGetProperty("name", out var np) ? (np.GetString() ?? "") : "";
                    if (score < 90 && FoldSimple(nm) != folded) continue;
                    int votes = 0;
                    if (a.TryGetProperty("tags", out var tgs))
                        foreach (var tg in tgs.EnumerateArray())
                            if (tg.TryGetProperty("count", out var cp) && cp.ValueKind == JsonValueKind.Number) votes += cp.GetInt32();
                    if (votes > bestVotes || string.IsNullOrEmpty(mbid))
                    {
                        bestVotes = votes;
                        mbid = a.TryGetProperty("id", out var idp) ? (idp.GetString() ?? "") : "";
                    }
                }
            }
        }

        var genres = new List<string>();
        if (!string.IsNullOrEmpty(mbid))
        {
            using var doc = await GetMbAsync($"artist/{Uri.EscapeDataString(mbid)}?inc=genres+tags", ct);
            if (doc != null)
            {
                var weighted = new List<(string Name, int Count)>();
                if (doc.RootElement.TryGetProperty("genres", out var gArr))
                {
                    foreach (var g in gArr.EnumerateArray())
                    {
                        var nm = g.TryGetProperty("name", out var np) ? (np.GetString() ?? "") : "";
                        int cnt = g.TryGetProperty("count", out var cp) && cp.ValueKind == JsonValueKind.Number ? cp.GetInt32() : 1;
                        if (!string.IsNullOrEmpty(nm) && cnt >= 1) weighted.Add((nm, cnt));
                    }
                }
                if (weighted.Count == 0 && doc.RootElement.TryGetProperty("tags", out var tArr))
                {
                    foreach (var t in tArr.EnumerateArray())
                    {
                        var nm = t.TryGetProperty("name", out var np) ? (np.GetString() ?? "") : "";
                        int cnt = t.TryGetProperty("count", out var cp) && cp.ValueKind == JsonValueKind.Number ? cp.GetInt32() : 1;
                        if (!string.IsNullOrEmpty(nm) && cnt >= 1) weighted.Add((nm, cnt));
                    }
                }
                if (weighted.Count > 0)
                {
                    int top = weighted.Max(x => x.Count);
                    genres = weighted
                        .Where(x => x.Count * 4 >= top)
                        .OrderByDescending(x => x.Count)
                        .Select(x => x.Name)
                        .Distinct(StringComparer.OrdinalIgnoreCase)
                        .Take(5)
                        .ToList();
                }
            }
        }

        if (!string.IsNullOrWhiteSpace(artistName))
            GenresStore.Set(artistName, genres, mbid);
        return genres;
    }

    public async Task<string?> GetSpotifyArtistOfAsync(string mbid, CancellationToken ct = default)
    {
        if (string.IsNullOrWhiteSpace(mbid)) return null;
        using var doc = await GetMbAsync($"artist/{Uri.EscapeDataString(mbid)}?inc=url-rels", ct);
        if (doc == null || !doc.RootElement.TryGetProperty("relations", out var rels)) return null;
        foreach (var r in rels.EnumerateArray())
        {
            if (r.TryGetProperty("url", out var u) && u.TryGetProperty("resource", out var res))
            {
                var href = res.GetString() ?? "";
                int idx = href.IndexOf("open.spotify.com/artist/", StringComparison.OrdinalIgnoreCase);
                if (idx >= 0)
                {
                    var id = href[(idx + "open.spotify.com/artist/".Length)..].Split('?', '/')[0];
                    if (!string.IsNullOrEmpty(id)) return $"spotify:artist:{id}";
                }
            }
        }
        return null;
    }

    public async Task<List<UpcomingRelease>> GetUpcomingReleaseGroupsAsync(
        IReadOnlyList<string> artistMbids, DateTime afterDate, CancellationToken ct = default)
    {
        var list = new List<UpcomingRelease>();
        var minIso = afterDate.ToString("yyyy-MM-dd");
        foreach (var mbid in artistMbids.Where(x => !string.IsNullOrWhiteSpace(x)).Distinct().Take(15))
        {
            ct.ThrowIfCancellationRequested();
            using var doc = await GetMbAsync($"release-group/?artist={Uri.EscapeDataString(mbid)}&limit=15&offset=0", ct);
            if (doc == null || !doc.RootElement.TryGetProperty("release-groups", out var arr)) continue;
            foreach (var rg in arr.EnumerateArray())
            {
                var date = rg.TryGetProperty("first-release-date", out var d) ? (d.GetString() ?? "") : "";
                if (string.CompareOrdinal(date, minIso) <= 0 || date.Length < 8) continue;
                var id = rg.TryGetProperty("id", out var idp) ? (idp.GetString() ?? "") : "";
                var title = rg.TryGetProperty("title", out var tp) ? (tp.GetString() ?? "") : "";
                if (string.IsNullOrEmpty(id) || string.IsNullOrEmpty(title)) continue;
                list.Add(new UpcomingRelease
                {
                    Id = id,
                    Title = title,
                    ReleaseDate = date,
                    Images = CoverArt(id)
                });
            }
        }
        return list;
    }

    public async Task<List<Artist>> GetSimilarArtistsAsync(string mbid, string artistName, int limit = 10, CancellationToken ct = default)
    {
        var list = new List<Artist>();
        try
        {
            if (!string.IsNullOrWhiteSpace(mbid))
            {
                var url = $"https://labs.api.listenbrainz.org/similar-artists/json?artist_mbids={Uri.EscapeDataString(mbid)}&algorithm=session_based_days_7500_session_300_contribution_5_threshold_10_limit_100_filter_True_skip_30";
                var json = await HttpHelper.NeutralClient.GetStringAsync(url, ct);
                using var doc = JsonDocument.Parse(json);
                if (doc.RootElement.ValueKind == JsonValueKind.Array)
                {
                    foreach (var el in doc.RootElement.EnumerateArray())
                    {
                        var id = el.TryGetProperty("artist_mbid", out var idp) ? (idp.GetString() ?? "") : "";
                        var nm = el.TryGetProperty("name", out var np) ? (np.GetString() ?? "") : "";
                        if (!string.IsNullOrEmpty(nm) && !string.Equals(id, mbid, StringComparison.OrdinalIgnoreCase))
                        {
                            list.Add(new Artist { Id = id, Name = nm });
                            if (list.Count >= limit) return list;
                        }
                    }
                }
            }
        }
        catch { }

        if (list.Count == 0 && !string.IsNullOrWhiteSpace(artistName))
        {
            var genres = await GetArtistGenresAsync(mbid, artistName, ct);
            if (genres.Count > 0)
            {
                var q = string.Join(" OR ", genres.Take(2).Select(g => $"tag:\"{g}\""));
                var hits = await SearchArtistsAsync(q, limit + 2, ct);
                foreach (var h in hits)
                    if (!string.Equals(h.Name, artistName, StringComparison.OrdinalIgnoreCase) && list.Count < limit)
                        list.Add(h);
            }
        }
        return list;
    }

    public async Task<List<Track>> GetTopTracksForArtistAsync(string artistName, string mbid = "", CancellationToken ct = default)
    {
        var list = new List<Track>();
        try
        {
            if (!string.IsNullOrWhiteSpace(mbid))
            {
                var json = await HttpHelper.NeutralClient.GetStringAsync($"https://api.listenbrainz.org/1/popularity/top-recordings-for-artist/{Uri.EscapeDataString(mbid)}", ct);
                using var doc = JsonDocument.Parse(json);
                if (doc.RootElement.ValueKind == JsonValueKind.Array)
                {
                    foreach (var item in doc.RootElement.EnumerateArray())
                    {
                        var name = item.TryGetProperty("recording_name", out var rn) ? (rn.GetString() ?? "") : "";
                        var rid = item.TryGetProperty("recording_mbid", out var rm) ? (rm.GetString() ?? "") : "";
                        int len = item.TryGetProperty("length", out var lp) && lp.ValueKind == JsonValueKind.Number ? lp.GetInt32() : 0;
                        if (string.IsNullOrEmpty(name)) continue;
                        list.Add(new Track
                        {
                            Id = string.IsNullOrEmpty(rid) ? $"mb:{artistName}:{name}" : $"mb:rec:{rid}",
                            Name = name,
                            DurationMs = len,
                            Artists = [new ArtistRef { Id = mbid, Name = artistName }]
                        });
                        if (list.Count >= 15) break;
                    }
                }
            }
        }
        catch { }

        if (list.Count == 0 && !string.IsNullOrWhiteSpace(artistName))
            return await SearchRecordingsAsync($"artist:\"{artistName.Replace("\"", "")}\"", 15, ct);
        return list;
    }

    public async Task<TrackCredits?> GetRecordingCreditsAsync(
        string title, string artistName, int durationMs = 0, CancellationToken ct = default)
    {
        if (string.IsNullOrWhiteSpace(title)) return null;
        string q = string.IsNullOrWhiteSpace(artistName)
            ? $"recording:\"{title.Replace("\"", "")}\""
            : $"recording:\"{title.Replace("\"", "")}\" AND artist:\"{artistName.Replace("\"", "")}\"";
        using var sdoc = await GetMbAsync($"recording/?query={Uri.EscapeDataString(q)}&limit=5", ct);
        if (sdoc == null || !sdoc.RootElement.TryGetProperty("recordings", out var recs) || recs.GetArrayLength() == 0)
            return null;

        string bestId = recs[0].TryGetProperty("id", out var idp) ? (idp.GetString() ?? "") : "";
        if (durationMs > 0)
        {
            foreach (var r in recs.EnumerateArray())
            {
                int l = r.TryGetProperty("length", out var lp) && lp.ValueKind == JsonValueKind.Number ? lp.GetInt32() : 0;
                if (l > 0 && Math.Abs(l - durationMs) <= 4000)
                {
                    bestId = r.TryGetProperty("id", out var rid) ? (rid.GetString() ?? "") : bestId;
                    break;
                }
            }
        }
        if (string.IsNullOrEmpty(bestId)) return null;

        using var doc = await GetMbAsync($"recording/{bestId}?inc=artist-rels+work-rels+artist-credits+releases", ct);
        if (doc == null) return null;

        var credits = new TrackCredits { Title = title, Provider = "musicbrainz" };
        if (doc.RootElement.TryGetProperty("relations", out var rels))
        {
            foreach (var r in rels.EnumerateArray())
            {
                var type = r.TryGetProperty("type", out var tp) ? (tp.GetString() ?? "") : "";
                if (r.TryGetProperty("artist", out var art))
                {
                    var name = art.TryGetProperty("name", out var np) ? (np.GetString() ?? "") : "";
                    if (string.IsNullOrEmpty(name)) continue;
                    var lower = type.ToLowerInvariant();
                    if (lower.Contains("producer")) credits.Producers.Add($"{name} ({type})");
                    else if (lower.Contains("writer") || lower.Contains("composer") || lower.Contains("lyricist")) credits.Writers.Add($"{name} ({type})");
                    else if (lower.Contains("mix") || lower.Contains("master") || lower.Contains("engineer")) credits.EngineerEntries.Add(new CreditEntry { Name = name, Roles = [type] });
                    else credits.Performers.Add($"{name} ({type})");
                }
            }
        }
        return (credits.Performers.Count + credits.Writers.Count + credits.Producers.Count + credits.EngineerEntries.Count) > 0
            ? credits : null;
    }

    public async Task<List<SongRelationGroup>> GetRecordingRelationsAsync(
        string title, string artistName, CancellationToken ct = default)
    {
        var groups = new List<SongRelationGroup>();
        if (string.IsNullOrWhiteSpace(title)) return groups;

        string q = string.IsNullOrWhiteSpace(artistName)
            ? $"recording:\"{title.Replace("\"", "")}\""
            : $"recording:\"{title.Replace("\"", "")}\" AND artist:\"{artistName.Replace("\"", "")}\"";
        using var sdoc = await GetMbAsync($"recording/?query={Uri.EscapeDataString(q)}&limit=3", ct);
        if (sdoc == null || !sdoc.RootElement.TryGetProperty("recordings", out var recs) || recs.GetArrayLength() == 0)
            return groups;

        var recId = recs[0].TryGetProperty("id", out var idp) ? (idp.GetString() ?? "") : "";
        if (string.IsNullOrEmpty(recId)) return groups;

        using var doc = await GetMbAsync($"recording/{recId}?inc=recording-rels+artist-credits", ct);
        if (doc == null || !doc.RootElement.TryGetProperty("relations", out var rels)) return groups;

        var map = new Dictionary<SongRelationKind, List<RelatedSong>>();
        foreach (var rel in rels.EnumerateArray())
        {
            var type = rel.TryGetProperty("type", out var tp) ? (tp.GetString() ?? "").ToLowerInvariant() : "";
            var dir = rel.TryGetProperty("direction", out var dp) ? (dp.GetString() ?? "forward") : "forward";
            if (!rel.TryGetProperty("recording", out var rec)) continue;
            var rTitle = rec.TryGetProperty("title", out var rt) ? (rt.GetString() ?? "") : "";
            var rArtist = "";
            if (rec.TryGetProperty("artist-credit", out var ac) && ac.GetArrayLength() > 0 && ac[0].TryGetProperty("name", out var an))
                rArtist = an.GetString() ?? "";
            if (string.IsNullOrEmpty(rTitle)) continue;

            SongRelationKind? kind = (type, dir) switch
            {
                ("samples material", "forward") => SongRelationKind.Samples,
                ("samples material", "backward") => SongRelationKind.SampledIn,
                ("remix", "forward") => SongRelationKind.RemixOf,
                ("remix", "backward") => SongRelationKind.RemixedBy,
                ("live performance", _) => SongRelationKind.LiveVersionOf,
                _ => null
            };
            if (!kind.HasValue) continue;
            if (!map.TryGetValue(kind.Value, out var bucket)) map[kind.Value] = bucket = [];
            bucket.Add(new RelatedSong { Title = rTitle, Artist = rArtist, MainArtist = rArtist });
        }

        foreach (var kv in map)
        {
            groups.Add(new SongRelationGroup
            {
                Kind = kv.Key,
                Label = kv.Key.ToString(),
                Songs = kv.Value.Take(12).ToList()
            });
        }
        return groups;
    }

    public async Task<Dictionary<string, Track>> LookupRecordingsByIsrcAsync(IReadOnlyList<string> isrcs, CancellationToken ct = default)
    {
        var result = new Dictionary<string, Track>(StringComparer.OrdinalIgnoreCase);
        var clean = isrcs.Where(x => !string.IsNullOrWhiteSpace(x)).Distinct(StringComparer.OrdinalIgnoreCase).Take(20).ToList();
        if (clean.Count == 0) return result;
        var q = string.Join(" OR ", clean.Select(c => $"isrc:{c}"));
        using var doc = await GetMbAsync($"recording/?query={Uri.EscapeDataString(q)}&inc=isrcs&limit=50", ct);
        if (doc == null || !doc.RootElement.TryGetProperty("recordings", out var recs)) return result;
        foreach (var r in recs.EnumerateArray())
        {
            if (!r.TryGetProperty("isrcs", out var isrcArr)) continue;
            var id = r.TryGetProperty("id", out var idp) ? (idp.GetString() ?? "") : "";
            var title = r.TryGetProperty("title", out var tp) ? (tp.GetString() ?? "") : "";
            int dur = r.TryGetProperty("length", out var lp) && lp.ValueKind == JsonValueKind.Number ? lp.GetInt32() : 0;
            var arts = new List<ArtistRef>();
            if (r.TryGetProperty("artist-credit", out var ac))
                foreach (var c in ac.EnumerateArray())
                    if (c.TryGetProperty("artist", out var art))
                        arts.Add(new ArtistRef { Id = art.GetProperty("id").GetString() ?? "", Name = art.GetProperty("name").GetString() ?? "" });
            var track = new Track { Id = id, Name = title, DurationMs = dur, Artists = arts };
            foreach (var code in isrcArr.EnumerateArray())
            {
                var s = code.GetString();
                if (!string.IsNullOrEmpty(s)) result[s] = track;
            }
        }
        return result;
    }

    private static Artist ParseArtistElement(JsonElement el)
    {
        var a = new Artist
        {
            Id = el.TryGetProperty("id", out var idp) ? (idp.GetString() ?? "") : "",
            Name = el.TryGetProperty("name", out var np) ? (np.GetString() ?? "") : "",
            Type = el.TryGetProperty("type", out var tp) ? (tp.GetString() ?? "") : "",
            Country = el.TryGetProperty("country", out var cp) ? (cp.GetString() ?? "") : "",
            Disambiguation = el.TryGetProperty("disambiguation", out var dp) ? (dp.GetString() ?? "") : ""
        };
        if (el.TryGetProperty("life-span", out var ls) && ls.TryGetProperty("begin", out var bg))
            a.BeginYear = bg.GetString() ?? "";
        if (el.TryGetProperty("genres", out var ga))
            foreach (var g in ga.EnumerateArray())
                if (g.TryGetProperty("name", out var gn) && !string.IsNullOrEmpty(gn.GetString())) a.Tags.Add(gn.GetString()!);
        if (a.Tags.Count == 0 && el.TryGetProperty("tags", out var ta))
            foreach (var t in ta.EnumerateArray())
                if (t.TryGetProperty("name", out var tn) && !string.IsNullOrEmpty(tn.GetString())) a.Tags.Add(tn.GetString()!);
        return a;
    }

    public async Task<List<string>> LookupArtistGenresAsync(string artistName, CancellationToken ct = default)
    {
        if (!AppSettings.Current.GenreLookup || string.IsNullOrWhiteSpace(artistName)) return [];
        var cached = GenresStore.GetCached(artistName);
        if (cached.Count > 0 && !GenresStore.NeedsRefresh(artistName)) return cached.ToList();

        var res = await SearchArtistsAsync(artistName, 1, ct);
        var tags = res.FirstOrDefault()?.Tags.Take(6).ToList() ?? [];
        if (tags.Count > 0) GenresStore.Set(artistName, tags);
        return tags;
    }

    private static string FoldSimple(string s) => (s ?? "").Trim().ToLowerInvariant();
}
