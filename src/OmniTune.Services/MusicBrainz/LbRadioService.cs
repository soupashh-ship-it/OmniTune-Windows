using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Net;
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

public sealed class LbRecording
{
    public string RecordingMbid { get; set; } = "";
    public string Title { get; set; } = "";
    public string ArtistName { get; set; } = "";
    public List<string> ArtistMbids { get; set; } = [];
    public string SimilarArtistMbid { get; set; } = "";
    public string AlbumName { get; set; } = "";
    public string ReleaseMbid { get; set; } = "";
    public string CoverUrl { get; set; } = "";
    public int DurationMs { get; set; }
    public long ListenCount { get; set; }
    public int Year { get; set; }
    public bool Hydrated { get; set; }

    public Track ToTrack()
    {
        var artists = new List<ArtistRef>();
        if (!string.IsNullOrWhiteSpace(ArtistName))
        {
            artists.Add(new ArtistRef
            {
                Id = ArtistMbids.FirstOrDefault() ?? SimilarArtistMbid,
                Name = ArtistName.Trim()
            });
        }

        var images = new List<MediaImage>();
        if (!string.IsNullOrWhiteSpace(CoverUrl))
        {
            images.Add(new MediaImage { Url = CoverUrl, Width = 250, Height = 250 });
            if (CoverUrl.EndsWith("/front-250", StringComparison.Ordinal))
            {
                images.Add(new MediaImage
                {
                    Url = CoverUrl[..^"/front-250".Length] + "/front-500",
                    Width = 500,
                    Height = 500
                });
            }
        }

        return new Track
        {
            Id = !string.IsNullOrEmpty(RecordingMbid) ? $"mb:{RecordingMbid}" : "",
            Name = Title,
            Artists = artists,
            Album = new AlbumRef
            {
                Id = ReleaseMbid,
                Name = AlbumName,
                Images = images
            },
            DurationMs = DurationMs,
            Year = Year
        };
    }
}

public sealed class LbRadioService
{
    private const string LbBase = "https://api.listenbrainz.org/1";
    private const string UserAgent = "OmniTune/0.2.0 (https://github.com/soupashh-ship-it/OmniTune-Windows)";

    public static readonly TimeSpan RadioCacheTtl = TimeSpan.FromMinutes(30);
    public static readonly TimeSpan MetadataCacheTtl = TimeSpan.FromDays(7);

    private sealed class CacheEnvelope<T>
    {
        public long at { get; set; }
        public T? data { get; set; }
    }

    private readonly string _cacheDir;
    private readonly SemaphoreSlim _rateGate = new(1, 1);
    private DateTime _rateResetUntilUtc = DateTime.MinValue;

    public LbRadioService() : this(null) { }

    public LbRadioService(string? cacheDir)
    {
        _cacheDir = string.IsNullOrWhiteSpace(cacheDir)
            ? Path.Combine(AppPaths.CacheDir, "lbradio")
            : cacheDir;
    }

    public static string ModeFor(double discovery) =>
        discovery < 0.34 ? "easy" : (discovery < 0.67 ? "medium" : "hard");

    public static (int Begin, int End) PopularityFor(string? mode) => (mode ?? "").ToLowerInvariant() switch
    {
        "easy" => (60, 100),
        "medium" => (30, 80),
        _ => (0, 50)
    };

    public static string BuildPrompt(IReadOnlyList<string>? artists, IReadOnlyList<string>? tags)
    {
        var parts = new List<string>();
        if (artists != null)
        {
            foreach (var artist in artists)
            {
                var clean = CleanPromptTerm(artist);
                if (!string.IsNullOrEmpty(clean))
                    parts.Add($"artist:({clean})");
            }
        }

        if (tags != null)
        {
            var cleanTags = tags
                .Select(CleanPromptTerm)
                .Where(t => !string.IsNullOrEmpty(t))
                .Distinct(StringComparer.OrdinalIgnoreCase)
                .ToList();
            if (cleanTags.Count > 0)
                parts.Add($"tag:({string.Join(",", cleanTags)})");
        }

        return string.Join(" ", parts);
    }

    public async Task<List<LbRecording>> ExploreAsync(
        string prompt,
        string mode = "medium",
        string? userToken = null,
        CancellationToken ct = default)
    {
        if (string.IsNullOrWhiteSpace(prompt)) return [];
        var normalizedMode = string.IsNullOrWhiteSpace(mode) ? "medium" : mode.Trim().ToLowerInvariant();
        var cacheKey = $"explore|{normalizedMode}|{prompt.Trim()}";

        var cached = TryReadCache<List<LbRecording>>(cacheKey, RadioCacheTtl);
        if (cached is { Count: > 0 }) return cached;

        var url = $"{LbBase}/explore/lb-radio?prompt={Uri.EscapeDataString(prompt.Trim())}&mode={Uri.EscapeDataString(normalizedMode)}";
        using var doc = await GetJsonAsync(url, userToken, ct);
        if (doc == null) return [];

        var list = ParseJspfTracks(doc.RootElement);
        if (list.Count > 0)
            WriteCache(cacheKey, list);
        return list;
    }

    public async Task<List<LbRecording>> ArtistRadioAsync(
        string mbid,
        string mode = "medium",
        int maxSimilar = 10,
        int perArtist = 10,
        CancellationToken ct = default)
    {
        if (string.IsNullOrWhiteSpace(mbid)) return [];
        var cleanMbid = ExtractMbid(mbid);
        var normalizedMode = string.IsNullOrWhiteSpace(mode) ? "medium" : mode.Trim().ToLowerInvariant();
        maxSimilar = Math.Clamp(maxSimilar, 1, 50);
        perArtist = Math.Clamp(perArtist, 1, 50);

        var cacheKey = $"artist|{cleanMbid}|{normalizedMode}|{maxSimilar}|{perArtist}";
        var cached = TryReadCache<List<LbRecording>>(cacheKey, RadioCacheTtl);
        if (cached is { Count: > 0 }) return cached;

        var (popBegin, popEnd) = PopularityFor(normalizedMode);
        var url = $"{LbBase}/lb-radio/artist/{Uri.EscapeDataString(cleanMbid)}" +
                  $"?mode={Uri.EscapeDataString(normalizedMode)}" +
                  $"&max_similar_artists={maxSimilar}" +
                  $"&max_recordings_per_artist={perArtist}" +
                  $"&pop_begin={popBegin}&pop_end={popEnd}";

        using var doc = await GetJsonAsync(url, null, ct);
        if (doc == null) return [];

        var root = doc.RootElement;
        if (root.ValueKind == JsonValueKind.Object &&
            root.TryGetProperty("payload", out var payload) &&
            payload.ValueKind == JsonValueKind.Object)
        {
            root = payload;
        }

        if (root.ValueKind != JsonValueKind.Object) return [];

        var artistBuckets = new List<List<LbRecording>>();
        foreach (var prop in root.EnumerateObject())
        {
            if (prop.Value.ValueKind != JsonValueKind.Array) continue;
            var bucket = new List<LbRecording>();
            foreach (var item in prop.Value.EnumerateArray())
            {
                if (item.ValueKind != JsonValueKind.Object) continue;
                var recMbid = ExtractMbid(Str(item, "recording_mbid"));
                if (string.IsNullOrEmpty(recMbid)) continue;

                var simArtistMbid = ExtractMbid(Str(item, "similar_artist_mbid"));
                if (string.IsNullOrEmpty(simArtistMbid)) simArtistMbid = prop.Name;

                bucket.Add(new LbRecording
                {
                    RecordingMbid = recMbid,
                    SimilarArtistMbid = simArtistMbid,
                    ArtistName = Str(item, "similar_artist_name"),
                    ArtistMbids = string.IsNullOrEmpty(simArtistMbid) ? [] : [simArtistMbid],
                    ListenCount = item.TryGetProperty("total_listen_count", out var lc) && lc.ValueKind == JsonValueKind.Number
                        ? lc.GetInt64()
                        : 0
                });
            }
            if (bucket.Count > 0)
                artistBuckets.Add(bucket);
        }

        // Round-robin interleave across similar artists
        var interleaved = new List<LbRecording>();
        var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        int maxBucketLen = artistBuckets.Count > 0 ? artistBuckets.Max(b => b.Count) : 0;

        for (int idx = 0; idx < maxBucketLen; idx++)
        {
            foreach (var bucket in artistBuckets)
            {
                if (idx >= bucket.Count) continue;
                var rec = bucket[idx];
                if (seen.Add(rec.RecordingMbid))
                    interleaved.Add(rec);
            }
        }

        if (interleaved.Count > 0)
            WriteCache(cacheKey, interleaved);
        return interleaved;
    }

    public async Task<List<LbRecording>> TagRadioAsync(
        IReadOnlyList<string> tags,
        bool matchAllTags,
        double discovery,
        int count = 150,
        CancellationToken ct = default)
    {
        var cleanTags = tags?
            .Select(t => t?.Trim() ?? "")
            .Where(t => !string.IsNullOrEmpty(t))
            .Distinct(StringComparer.OrdinalIgnoreCase)
            .ToList() ?? [];

        if (cleanTags.Count == 0) return [];

        var mode = ModeFor(discovery);
        var (popBegin, popEnd) = PopularityFor(mode);
        var op = matchAllTags ? "AND" : "OR";
        count = Math.Clamp(count, 1, 500);

        var cacheKey = $"tag|{op}|{popBegin}|{popEnd}|{count}|{string.Join(",", cleanTags.Select(t => t.ToLowerInvariant()))}";
        var cached = TryReadCache<List<LbRecording>>(cacheKey, RadioCacheTtl);
        if (cached is { Count: > 0 }) return cached;

        var tagParams = string.Join("&", cleanTags.Select(t => $"tag={Uri.EscapeDataString(t)}"));
        var url = $"{LbBase}/lb-radio/tags?{tagParams}&operator={op}&pop_begin={popBegin}&pop_end={popEnd}&count={count}";

        using var doc = await GetJsonAsync(url, null, ct);
        if (doc == null) return [];

        var arr = doc.RootElement;
        if (arr.ValueKind == JsonValueKind.Object && arr.TryGetProperty("payload", out var payload))
            arr = payload;

        if (arr.ValueKind != JsonValueKind.Array) return [];

        var results = new List<LbRecording>();
        var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);

        foreach (var item in arr.EnumerateArray())
        {
            if (item.ValueKind != JsonValueKind.Object) continue;
            var recMbid = ExtractMbid(Str(item, "recording_mbid"));
            if (string.IsNullOrEmpty(recMbid) || !seen.Add(recMbid)) continue;

            results.Add(new LbRecording
            {
                RecordingMbid = recMbid,
                ListenCount = item.TryGetProperty("tag_count", out var tc) && tc.ValueKind == JsonValueKind.Number
                    ? tc.GetInt64()
                    : 0
            });
        }

        if (results.Count > 0)
            WriteCache(cacheKey, results);
        return results;
    }

    public async Task<Dictionary<string, LbRecording>> HydrateRecordingsMetadataAsync(
        IReadOnlyList<string> mbids,
        CancellationToken ct = default)
    {
        var result = new Dictionary<string, LbRecording>(StringComparer.OrdinalIgnoreCase);
        if (mbids == null || mbids.Count == 0) return result;

        var missing = new List<string>();
        var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);

        foreach (var raw in mbids)
        {
            var mbid = ExtractMbid(raw);
            if (string.IsNullOrEmpty(mbid) || !seen.Add(mbid)) continue;

            var cached = TryReadCache<LbRecording>($"meta|{mbid}", MetadataCacheTtl);
            if (cached != null && !string.IsNullOrEmpty(cached.Title))
                result[mbid] = cached;
            else
                missing.Add(mbid);
        }

        const int batchSize = 25;
        for (int i = 0; i < missing.Count; i += batchSize)
        {
            ct.ThrowIfCancellationRequested();
            var batch = missing.Skip(i).Take(batchSize).ToList();
            var joined = string.Join(",", batch.Select(Uri.EscapeDataString));
            var url = $"{LbBase}/metadata/recording/?recording_mbids={joined}&inc=artist+release";

            using var doc = await GetJsonAsync(url, null, ct);
            if (doc == null || doc.RootElement.ValueKind != JsonValueKind.Object) continue;

            foreach (var prop in doc.RootElement.EnumerateObject())
            {
                if (prop.Value.ValueKind != JsonValueKind.Object) continue;
                var mbid = ExtractMbid(prop.Name);
                if (string.IsNullOrEmpty(mbid)) continue;

                var parsed = ParseRecordingMetadata(mbid, prop.Value);
                if (parsed != null && !string.IsNullOrEmpty(parsed.Title))
                {
                    result[mbid] = parsed;
                    WriteCache($"meta|{mbid}", parsed);
                }
            }
        }

        return result;
    }

    public async Task<List<LbRecording>> HydrateAsync(IReadOnlyList<LbRecording> recordings, CancellationToken ct = default)
    {
        if (recordings == null || recordings.Count == 0) return [];
        var toFetch = recordings
            .Where(r => !r.Hydrated && !string.IsNullOrEmpty(r.RecordingMbid))
            .Select(r => r.RecordingMbid)
            .ToList();

        var meta = toFetch.Count > 0
            ? await HydrateRecordingsMetadataAsync(toFetch, ct)
            : new Dictionary<string, LbRecording>(StringComparer.OrdinalIgnoreCase);

        var hydratedList = new List<LbRecording>(recordings.Count);
        foreach (var r in recordings)
        {
            if (meta.TryGetValue(r.RecordingMbid, out var m))
            {
                hydratedList.Add(new LbRecording
                {
                    RecordingMbid = r.RecordingMbid,
                    Title = !string.IsNullOrEmpty(m.Title) ? m.Title : r.Title,
                    ArtistName = !string.IsNullOrEmpty(m.ArtistName) ? m.ArtistName : r.ArtistName,
                    ArtistMbids = m.ArtistMbids.Count > 0 ? [.. m.ArtistMbids] : [.. r.ArtistMbids],
                    SimilarArtistMbid = r.SimilarArtistMbid,
                    AlbumName = !string.IsNullOrEmpty(m.AlbumName) ? m.AlbumName : r.AlbumName,
                    ReleaseMbid = !string.IsNullOrEmpty(m.ReleaseMbid) ? m.ReleaseMbid : r.ReleaseMbid,
                    CoverUrl = !string.IsNullOrEmpty(m.CoverUrl) ? m.CoverUrl : r.CoverUrl,
                    DurationMs = m.DurationMs > 0 ? m.DurationMs : r.DurationMs,
                    ListenCount = r.ListenCount,
                    Year = m.Year > 0 ? m.Year : r.Year,
                    Hydrated = true
                });
            }
            else
            {
                hydratedList.Add(r);
            }
        }
        return hydratedList;
    }

    private async Task<JsonDocument?> GetJsonAsync(string url, string? userToken, CancellationToken ct)
    {
        for (int attempt = 0; attempt < 2; attempt++)
        {
            await _rateGate.WaitAsync(ct);
            try
            {
                var now = DateTime.UtcNow;
                if (now < _rateResetUntilUtc)
                {
                    var wait = _rateResetUntilUtc - now;
                    if (wait > TimeSpan.FromSeconds(60)) wait = TimeSpan.FromSeconds(60);
                    await Task.Delay(wait, ct);
                }

                using var req = new HttpRequestMessage(HttpMethod.Get, url);
                req.Headers.TryAddWithoutValidation("User-Agent", UserAgent);
                req.Headers.TryAddWithoutValidation("Accept", "application/json");
                if (!string.IsNullOrWhiteSpace(userToken))
                    req.Headers.TryAddWithoutValidation("Authorization", $"Token {userToken.Trim()}");

                using var resp = await HttpHelper.NeutralClient.SendAsync(req, ct);
                UpdateRateLimitWindow(resp);

                if (resp.StatusCode == HttpStatusCode.TooManyRequests && attempt == 0)
                {
                    var delay = _rateResetUntilUtc > DateTime.UtcNow
                        ? _rateResetUntilUtc - DateTime.UtcNow
                        : TimeSpan.FromSeconds(5);
                    if (delay > TimeSpan.FromSeconds(60)) delay = TimeSpan.FromSeconds(60);
                    await Task.Delay(delay, ct);
                    continue;
                }

                if (!resp.IsSuccessStatusCode) return null;
                var body = await resp.Content.ReadAsStringAsync(ct);
                if (string.IsNullOrWhiteSpace(body)) return null;
                return JsonDocument.Parse(body);
            }
            catch (OperationCanceledException) when (ct.IsCancellationRequested) { throw; }
            catch (Exception ex)
            {
                AppLogger.Warn("LbRadio", $"ListenBrainz request failed ({url}): {ex.Message}");
                return null;
            }
            finally
            {
                _rateGate.Release();
            }
        }
        return null;
    }

    private void UpdateRateLimitWindow(HttpResponseMessage resp)
    {
        int remaining = int.MaxValue;
        double resetInSec = 0;

        if (resp.Headers.TryGetValues("X-RateLimit-Remaining", out var remVals))
            int.TryParse(remVals.FirstOrDefault(), out remaining);

        if (resp.Headers.TryGetValues("X-RateLimit-Reset-In", out var rstVals))
            double.TryParse(rstVals.FirstOrDefault(), System.Globalization.NumberStyles.Float,
                System.Globalization.CultureInfo.InvariantCulture, out resetInSec);

        if ((remaining <= 1 || resp.StatusCode == HttpStatusCode.TooManyRequests) && resetInSec > 0)
        {
            _rateResetUntilUtc = DateTime.UtcNow.AddSeconds(Math.Min(resetInSec, 60.0));
        }
    }

    private static List<LbRecording> ParseJspfTracks(JsonElement root)
    {
        var list = new List<LbRecording>();
        var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);

        if (!root.TryGetProperty("payload", out var payload) ||
            !payload.TryGetProperty("jspf", out var jspf) ||
            !jspf.TryGetProperty("playlist", out var playlist) ||
            !playlist.TryGetProperty("track", out var tracks) ||
            tracks.ValueKind != JsonValueKind.Array)
        {
            return list;
        }

        foreach (var tr in tracks.EnumerateArray())
        {
            if (tr.ValueKind != JsonValueKind.Object) continue;

            var title = Str(tr, "title");
            var artist = Str(tr, "creator");
            var album = Str(tr, "album");
            int durMs = tr.TryGetProperty("duration", out var dEl) && dEl.ValueKind == JsonValueKind.Number
                ? dEl.GetInt32()
                : 0;

            string mbid = "";
            if (tr.TryGetProperty("identifier", out var idEl))
            {
                if (idEl.ValueKind == JsonValueKind.Array)
                {
                    foreach (var item in idEl.EnumerateArray())
                    {
                        mbid = ExtractMbid(item.GetString());
                        if (!string.IsNullOrEmpty(mbid)) break;
                    }
                }
                else if (idEl.ValueKind == JsonValueKind.String)
                {
                    mbid = ExtractMbid(idEl.GetString());
                }
            }

            string releaseMbid = "";
            string caaReleaseMbid = "";
            var artistMbids = new List<string>();

            if (tr.TryGetProperty("extension", out var ext) &&
                ext.ValueKind == JsonValueKind.Object &&
                ext.TryGetProperty("https://musicbrainz.org/doc/jspf#track", out var jspfTrack) &&
                jspfTrack.ValueKind == JsonValueKind.Object)
            {
                if (durMs <= 0 && jspfTrack.TryGetProperty("duration", out var ed) && ed.ValueKind == JsonValueKind.Number)
                    durMs = ed.GetInt32();

                if (string.IsNullOrEmpty(mbid))
                    mbid = ExtractMbid(Str(jspfTrack, "recording_mbid"));

                if (jspfTrack.TryGetProperty("additional_metadata", out var am) && am.ValueKind == JsonValueKind.Object)
                {
                    caaReleaseMbid = ExtractMbid(Str(am, "caa_release_mbid"));
                    if (am.TryGetProperty("artists", out var artArr) && artArr.ValueKind == JsonValueKind.Array)
                    {
                        foreach (var a in artArr.EnumerateArray())
                        {
                            var aMbid = ExtractMbid(Str(a, "artist_mbid"));
                            if (!string.IsNullOrEmpty(aMbid)) artistMbids.Add(aMbid);
                        }
                    }
                }

                var relIdUrl = Str(jspfTrack, "release_identifier");
                if (!string.IsNullOrEmpty(relIdUrl))
                    releaseMbid = ExtractMbid(relIdUrl);
            }

            if (string.IsNullOrEmpty(releaseMbid)) releaseMbid = caaReleaseMbid;
            var coverMbid = !string.IsNullOrEmpty(caaReleaseMbid) ? caaReleaseMbid : releaseMbid;
            var dedupKey = !string.IsNullOrEmpty(mbid) ? mbid : $"{artist.ToLowerInvariant()}|{title.ToLowerInvariant()}";
            if (string.IsNullOrWhiteSpace(title) || !seen.Add(dedupKey)) continue;

            list.Add(new LbRecording
            {
                RecordingMbid = mbid,
                Title = title,
                ArtistName = artist,
                ArtistMbids = artistMbids,
                AlbumName = album,
                ReleaseMbid = releaseMbid,
                CoverUrl = string.IsNullOrEmpty(coverMbid) ? "" : $"https://coverartarchive.org/release/{coverMbid}/front-250",
                DurationMs = durMs,
                Hydrated = !string.IsNullOrEmpty(title) && !string.IsNullOrEmpty(artist)
            });
        }

        return list;
    }

    private static LbRecording? ParseRecordingMetadata(string mbid, JsonElement obj)
    {
        var rec = obj.TryGetProperty("recording", out var rEl) && rEl.ValueKind == JsonValueKind.Object ? rEl : default;
        var art = obj.TryGetProperty("artist", out var aEl) && aEl.ValueKind == JsonValueKind.Object ? aEl : default;
        var rel = obj.TryGetProperty("release", out var relEl) && relEl.ValueKind == JsonValueKind.Object ? relEl : default;

        var title = rec.ValueKind == JsonValueKind.Object ? Str(rec, "name") : "";
        if (string.IsNullOrWhiteSpace(title)) return null;

        int durMs = rec.ValueKind == JsonValueKind.Object &&
                    rec.TryGetProperty("length", out var lenEl) &&
                    lenEl.ValueKind == JsonValueKind.Number
            ? lenEl.GetInt32()
            : 0;

        var artistName = art.ValueKind == JsonValueKind.Object ? Str(art, "name") : "";
        var artistMbids = new List<string>();
        if (art.ValueKind == JsonValueKind.Object &&
            art.TryGetProperty("artists", out var artsArr) &&
            artsArr.ValueKind == JsonValueKind.Array)
        {
            var names = new List<string>();
            foreach (var a in artsArr.EnumerateArray())
            {
                if (a.ValueKind != JsonValueKind.Object) continue;
                var am = ExtractMbid(Str(a, "artist_mbid"));
                if (!string.IsNullOrEmpty(am)) artistMbids.Add(am);
                var an = Str(a, "name");
                if (!string.IsNullOrEmpty(an)) names.Add(an);
            }
            if (string.IsNullOrWhiteSpace(artistName) && names.Count > 0)
                artistName = string.Join(", ", names);
        }

        var albumName = rel.ValueKind == JsonValueKind.Object ? Str(rel, "name") : "";
        var releaseMbid = rel.ValueKind == JsonValueKind.Object ? ExtractMbid(Str(rel, "mbid")) : "";
        var caaReleaseMbid = rel.ValueKind == JsonValueKind.Object ? ExtractMbid(Str(rel, "caa_release_mbid")) : "";
        long caaId = rel.ValueKind == JsonValueKind.Object &&
                     rel.TryGetProperty("caa_id", out var caaEl) &&
                     caaEl.ValueKind == JsonValueKind.Number
            ? caaEl.GetInt64()
            : 0;

        var coverMbid = !string.IsNullOrEmpty(caaReleaseMbid)
            ? caaReleaseMbid
            : (caaId > 0 ? releaseMbid : "");

        int year = 0;
        if (rel.ValueKind == JsonValueKind.Object)
        {
            if (rel.TryGetProperty("year", out var yrEl) && yrEl.ValueKind == JsonValueKind.Number)
                year = yrEl.GetInt32();
            else if (Str(rel, "date") is { Length: >= 4 } dStr)
                int.TryParse(dStr[..4], out year);
        }

        return new LbRecording
        {
            RecordingMbid = mbid,
            Title = title,
            ArtistName = artistName,
            ArtistMbids = artistMbids,
            AlbumName = albumName,
            ReleaseMbid = releaseMbid,
            CoverUrl = string.IsNullOrEmpty(coverMbid) ? "" : $"https://coverartarchive.org/release/{coverMbid}/front-250",
            DurationMs = durMs,
            Year = year,
            Hydrated = true
        };
    }

    private T? TryReadCache<T>(string key, TimeSpan ttl) where T : class
    {
        try
        {
            var path = CacheFilePath(key);
            if (!File.Exists(path)) return null;
            var env = SafeStorage.ReadJson<CacheEnvelope<T>>(path);
            if (env.at <= 0 || env.data == null) return null;
            long ageSec = DateTimeOffset.UtcNow.ToUnixTimeSeconds() - env.at;
            if (ageSec < 0 || ageSec >= (long)ttl.TotalSeconds) return null;
            return env.data;
        }
        catch
        {
            return null;
        }
    }

    private void WriteCache<T>(string key, T data) where T : class
    {
        try
        {
            Directory.CreateDirectory(_cacheDir);
            var env = new CacheEnvelope<T>
            {
                at = DateTimeOffset.UtcNow.ToUnixTimeSeconds(),
                data = data
            };
            SafeStorage.WriteJson(CacheFilePath(key), env);
        }
        catch { }
    }

    private string CacheFilePath(string key)
    {
        var hash = Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(key))).ToLowerInvariant()[..24];
        return Path.Combine(_cacheDir, $"{hash}.json");
    }

    private static string CleanPromptTerm(string? value) =>
        string.IsNullOrWhiteSpace(value)
            ? ""
            : value.Replace("(", " ").Replace(")", " ").Replace(":", " ").Trim();

    private static string ExtractMbid(string? raw)
    {
        if (string.IsNullOrWhiteSpace(raw)) return "";
        var s = raw.Trim().TrimEnd('/');
        int slash = s.LastIndexOf('/');
        if (slash >= 0) s = s[(slash + 1)..];
        if (s.StartsWith("mb:", StringComparison.OrdinalIgnoreCase)) s = s[3..];
        return Guid.TryParse(s, out var g) ? g.ToString("D") : "";
    }

    private static string Str(JsonElement el, string prop) =>
        el.ValueKind == JsonValueKind.Object && el.TryGetProperty(prop, out var v) && v.ValueKind == JsonValueKind.String
            ? (v.GetString() ?? "")
            : "";
}
