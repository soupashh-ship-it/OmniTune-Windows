using System;
using System.Collections.Generic;
using System.Linq;
using System.Net;
using System.Net.Http;
using System.Net.Sockets;
using System.Text.Json;
using System.Text.RegularExpressions;
using System.Threading;
using System.Threading.Tasks;
using OmniTune.Audio.Radio;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Core.Storage;

namespace OmniTune.Services.YouTube;

public enum AltKind { Off, Piped, Invidious }

public sealed record AltStreamResult(string Url, string MimeType, int BitrateBps, long ContentLength, string SourceLabel);
public sealed record SoundCloudResult(string Url, string Title, string Uploader, int DurationMs, int BitrateKbps, long ContentLength);

public static class TrackMatchScorer
{
    private static readonly string[] UnwantedTokens =
        ["cover", "karaoke", "instrumental", "remix", "nightcore", "slowed", "reverb", "8d", "sped up", "acoustic", "live"];

    public static double ScoreCandidate(Track track, string candTitle, string candChannel, int candDurationMs)
    {
        double score = 0;
        var normTitle = Normalize(track.Name);
        var normCand = Normalize(candTitle);
        var normChan = Normalize(candChannel);

        var titleWords = normTitle.Split(' ', StringSplitOptions.RemoveEmptyEntries);
        int matchedWords = titleWords.Count(w => normCand.Contains(w, StringComparison.Ordinal));
        if (titleWords.Length > 0)
            score += 45.0 * matchedWords / titleWords.Length;

        if (normCand == normTitle) score += 15;
        else if (normCand.Contains(normTitle, StringComparison.Ordinal)) score += 10;

        bool artistMatch = false;
        foreach (var art in track.Artists)
        {
            var na = Normalize(art.Name);
            if (na.Length < 2) continue;
            if (normCand.Contains(na, StringComparison.Ordinal) || normChan.Contains(na, StringComparison.Ordinal))
            {
                artistMatch = true;
                break;
            }
        }
        if (artistMatch) score += 25;
        else score -= 15;

        if (candChannel.EndsWith("- Topic", StringComparison.OrdinalIgnoreCase)) score += 14;
        if (candTitle.Contains("Official Audio", StringComparison.OrdinalIgnoreCase)) score += 10;
        else if (candTitle.Contains("Official", StringComparison.OrdinalIgnoreCase)) score += 4;

        if (track.DurationMs > 0 && candDurationMs > 0)
        {
            double diffSec = Math.Abs(track.DurationMs - candDurationMs) / 1000.0;
            if (diffSec <= 2) score += 15;
            else if (diffSec <= 5) score += 10;
            else if (diffSec <= 12) score += 2;
            else if (diffSec <= 30) score -= 15;
            else score -= 45;
        }

        foreach (var bad in UnwantedTokens)
        {
            bool requested = normTitle.Contains(bad, StringComparison.Ordinal);
            if (!requested && normCand.Contains(bad, StringComparison.Ordinal))
                score -= 22;
        }

        return Math.Clamp(score, -100, 100);
    }

    private static string Normalize(string s)
    {
        if (string.IsNullOrWhiteSpace(s)) return "";
        var sb = new System.Text.StringBuilder(s.Length);
        foreach (char c in s.ToLowerInvariant())
            sb.Append(char.IsLetterOrDigit(c) ? c : ' ');
        return Regex.Replace(sb.ToString(), @"\s+", " ").Trim();
    }
}

public sealed class AltSourceClient
{
    private static readonly string[] BuiltinPiped =
    [
        "https://pipedapi.kavin.rocks",
        "https://pipedapi.tokhmi.xyz",
        "https://pipedapi.adminforge.de",
        "https://api.piped.private.coffee"
    ];

    private static readonly string[] BuiltinInvidious =
    [
        "https://inv.nadeko.net",
        "https://invidious.nerdvpn.de",
        "https://yewtu.be",
        "https://invidious.f5.si"
    ];

    private sealed class HealthRecord
    {
        public long LastOk { get; set; }
        public long LastFail { get; set; }
        public int Streak { get; set; }
        public string Error { get; set; } = "";
        [System.Text.Json.Serialization.JsonIgnore]
        public long DownUntilMs { get; set; }
    }

    private readonly object _lock = new();
    private readonly Dictionary<string, HealthRecord> _health;

    public AltSourceClient()
    {
        _health = SafeStorage.ReadJson<Dictionary<string, HealthRecord>>(AppPaths.AltSourceHealthFile);
    }

    public static AltKind ParseKind(string? v) => (v ?? "").ToLowerInvariant() switch
    {
        "piped" => AltKind.Piped,
        "invidious" => AltKind.Invidious,
        _ => AltKind.Off
    };

    public static string? NormalizeInstance(string? raw)
    {
        if (string.IsNullOrWhiteSpace(raw)) return null;
        var s = raw.Trim().TrimEnd('/');
        if (!s.StartsWith("http://", StringComparison.OrdinalIgnoreCase) &&
            !s.StartsWith("https://", StringComparison.OrdinalIgnoreCase))
            s = "https://" + s;
        if (s.IndexOfAny([' ', '\t', '?', '#']) >= 0) return null;
        return Uri.TryCreate(s, UriKind.Absolute, out var u) && !string.IsNullOrEmpty(u.Host) ? u.GetLeftPart(UriPartial.Authority) : null;
    }

    public async Task<AltStreamResult?> ResolveStreamAsync(string videoId, AudioQuality quality, CancellationToken ct)
    {
        var kind = ParseKind(AppSettings.Current.AltSource);
        if (kind == AltKind.Off) return null;

        var custom = NormalizeInstance(AppSettings.Current.AltSourceInstance);
        var targets = BuildOrder(kind, custom, "stream");

        foreach (var (tKind, host) in targets)
        {
            if (ct.IsCancellationRequested) break;
            var opKey = $"stream|{host}";
            try
            {
                using var stepCts = CancellationTokenSource.CreateLinkedTokenSource(ct);
                stepCts.CancelAfter(TimeSpan.FromSeconds(8));
                var stream = tKind == AltKind.Piped
                    ? await TryPipedStreamAsync(host, videoId, quality, stepCts.Token)
                    : await TryInvidiousStreamAsync(host, videoId, quality, stepCts.Token);

                if (stream != null)
                {
                    NoteHealth(opKey, true, false, "");
                    return stream;
                }
                NoteHealth(opKey, false, false, "No valid audio stream");
            }
            catch (OperationCanceledException) when (ct.IsCancellationRequested) { throw; }
            catch (Exception ex)
            {
                NoteHealth(opKey, false, ex is HttpRequestException or TaskCanceledException, ex.Message);
            }
        }
        return null;
    }

    public async Task<List<(string VideoId, string Title, string Channel, int DurationMs)>> SearchAsync(string query, CancellationToken ct)
    {
        var list = new List<(string, string, string, int)>();
        var kind = ParseKind(AppSettings.Current.AltSource);
        if (kind == AltKind.Off) return list;

        var custom = NormalizeInstance(AppSettings.Current.AltSourceInstance);
        foreach (var (tKind, host) in BuildOrder(kind, custom, "search").Take(4))
        {
            var opKey = $"search|{host}";
            try
            {
                using var stepCts = CancellationTokenSource.CreateLinkedTokenSource(ct);
                stepCts.CancelAfter(TimeSpan.FromSeconds(6));
                var url = tKind == AltKind.Piped
                    ? $"{host}/search?q={Uri.EscapeDataString(query)}&filter=music_songs"
                    : $"{host}/api/v1/search?q={Uri.EscapeDataString(query)}&type=video";
                var json = await HttpHelper.NeutralClient.GetStringAsync(url, stepCts.Token);
                using var doc = JsonDocument.Parse(json);

                JsonElement arr = doc.RootElement.ValueKind == JsonValueKind.Array
                    ? doc.RootElement
                    : (doc.RootElement.TryGetProperty("items", out var it) ? it : default);
                if (arr.ValueKind != JsonValueKind.Array) continue;

                foreach (var el in arr.EnumerateArray())
                {
                    string? vid = tKind == AltKind.Piped
                        ? (el.TryGetProperty("url", out var u) ? u.GetString()?.Split("v=").LastOrDefault()?.Split('&')[0] : null)
                        : (el.TryGetProperty("videoId", out var v) ? v.GetString() : null);
                    if (string.IsNullOrEmpty(vid)) continue;
                    string title = el.TryGetProperty("title", out var tp) ? (tp.GetString() ?? "") : "";
                    string chan = el.TryGetProperty(tKind == AltKind.Piped ? "uploaderName" : "author", out var ap) ? (ap.GetString() ?? "") : "";
                    int durSec = el.TryGetProperty(tKind == AltKind.Piped ? "duration" : "lengthSeconds", out var dp) && dp.ValueKind == JsonValueKind.Number ? dp.GetInt32() : 0;
                    list.Add((vid, title, chan, durSec * 1000));
                }
                if (list.Count > 0)
                {
                    NoteHealth(opKey, true, false, "");
                    return list;
                }
            }
            catch (Exception ex) { NoteHealth(opKey, false, true, ex.Message); }
        }
        return list;
    }

    private static readonly HttpClient NoRedirectClient = new(new SocketsHttpHandler
    {
        AllowAutoRedirect = false,
        AutomaticDecompression = DecompressionMethods.GZip | DecompressionMethods.Deflate,
        ConnectTimeout = TimeSpan.FromSeconds(8)
    })
    { Timeout = TimeSpan.FromSeconds(15) };

    public static async Task<bool> AcceptableStreamUrlAsync(string rawUrl, CancellationToken ct = default)
    {
        var (ok, _, _) = await PublicHostGuard.ValidateUrlAsync(rawUrl, ct);
        return ok;
    }

    private async Task<AltStreamResult?> TryPipedStreamAsync(string host, string videoId, AudioQuality quality, CancellationToken ct)
    {
        if (!await AcceptableStreamUrlAsync(host, ct)) return null;
        var json = await HttpHelper.NeutralClient.GetStringAsync($"{host}/streams/{videoId}", ct);
        using var doc = JsonDocument.Parse(json);
        if (doc.RootElement.TryGetProperty("error", out _)) return null;
        if (!doc.RootElement.TryGetProperty("audioStreams", out var arr)) return null;

        var candidates = new List<(string Url, string Mime, int Bitrate, long Len, bool IsMuxed)>();
        foreach (var el in arr.EnumerateArray())
        {
            var url = el.TryGetProperty("url", out var u) ? u.GetString() : null;
            if (string.IsNullOrEmpty(url)) continue;
            if (!url.StartsWith("http", StringComparison.OrdinalIgnoreCase))
                url = host + (url.StartsWith('/') ? url : "/" + url);
            var mime = el.TryGetProperty("mimeType", out var mp) ? (mp.GetString() ?? "audio/mp4") : "audio/mp4";
            if (!mime.StartsWith("audio/", StringComparison.OrdinalIgnoreCase)) continue;

            if (el.TryGetProperty("audioTrackType", out var att) && (att.GetString() ?? "").Contains("DUB", StringComparison.OrdinalIgnoreCase))
                continue;
            int itag = el.TryGetProperty("itag", out var ip) && ip.ValueKind == JsonValueKind.Number ? ip.GetInt32() : 0;
            bool videoOnly = el.TryGetProperty("videoOnly", out var vo) && vo.ValueKind == JsonValueKind.True;
            if (videoOnly) continue;

            int br = el.TryGetProperty("bitrate", out var bp) && bp.ValueKind == JsonValueKind.Number ? bp.GetInt32() : 0;
            long cl = el.TryGetProperty("contentLength", out var cp) && cp.ValueKind == JsonValueKind.Number ? cp.GetInt64() : 0;
            candidates.Add((url, mime, br, cl, itag == 18));
        }

        var pure = candidates.Where(c => !c.IsMuxed).ToList();
        var pool = pure.Count > 0 ? pure : candidates;
        if (pool.Count == 0) return null;

        var pick = quality == AudioQuality.High
            ? pool.OrderByDescending(c => c.Bitrate).First()
            : pool.Where(c => c.Bitrate <= 160000).OrderByDescending(c => c.Bitrate).FirstOrDefault();
        if (string.IsNullOrEmpty(pick.Url)) pick = pool.OrderBy(c => c.Bitrate).First();

        var probed = await ProbeWithDirectProxyFlipAsync(host, pick.Url, pick.Mime, pick.Len, ct);
        if (probed == null) return null;
        return new AltStreamResult(probed.Value.Url, pick.Mime.Contains("webm", StringComparison.OrdinalIgnoreCase) ? "audio/webm" : "audio/mp4",
            pick.Bitrate, probed.Value.ContentLength, $"piped {new Uri(host).Host}");
    }

    private async Task<AltStreamResult?> TryInvidiousStreamAsync(string host, string videoId, AudioQuality quality, CancellationToken ct)
    {
        if (!await AcceptableStreamUrlAsync(host, ct)) return null;
        var json = await HttpHelper.NeutralClient.GetStringAsync($"{host}/api/v1/videos/{videoId}?local=true", ct);
        using var doc = JsonDocument.Parse(json);
        if (!doc.RootElement.TryGetProperty("adaptiveFormats", out var arr)) return null;

        var candidates = new List<(string Url, string Mime, int Bitrate, long Len, bool IsMuxed)>();
        foreach (var el in arr.EnumerateArray())
        {
            var url = el.TryGetProperty("url", out var u) ? u.GetString() : null;
            if (string.IsNullOrEmpty(url)) continue;
            if (!url.StartsWith("http", StringComparison.OrdinalIgnoreCase))
                url = host + (url.StartsWith('/') ? url : "/" + url);
            if (url.Contains("acont=dubbed", StringComparison.OrdinalIgnoreCase)) continue;
            if (el.TryGetProperty("audioTrack", out var at) && at.TryGetProperty("isDefault", out var def) && def.ValueKind == JsonValueKind.False)
                continue;

            var mime = el.TryGetProperty("type", out var tp) ? (tp.GetString() ?? "") : "";
            if (!mime.StartsWith("audio/", StringComparison.OrdinalIgnoreCase)) continue;
            int br = el.TryGetProperty("bitrate", out var bp) && int.TryParse(bp.ToString(), out var b) ? b : 0;
            long cl = el.TryGetProperty("clen", out var cp) && long.TryParse(cp.ToString(), out var c) ? c : 0;
            int itag = el.TryGetProperty("itag", out var ip) && int.TryParse(ip.ToString(), out int it) ? it : 0;
            candidates.Add((url, mime, br, cl, itag == 18));
        }

        var pure = candidates.Where(c => !c.IsMuxed).ToList();
        var pool = pure.Count > 0 ? pure : candidates;
        if (pool.Count == 0) return null;

        var pick = quality == AudioQuality.High
            ? pool.OrderByDescending(c => c.Bitrate).First()
            : pool.Where(c => c.Bitrate <= 160000).OrderByDescending(c => c.Bitrate).FirstOrDefault();
        if (string.IsNullOrEmpty(pick.Url)) pick = pool.OrderBy(c => c.Bitrate).First();

        var probed = await ProbeWithDirectProxyFlipAsync(host, pick.Url, pick.Mime, pick.Len, ct);
        if (probed == null) return null;
        return new AltStreamResult(probed.Value.Url, pick.Mime.Contains("webm", StringComparison.OrdinalIgnoreCase) ? "audio/webm" : "audio/mp4",
            pick.Bitrate, probed.Value.ContentLength, $"invidious {new Uri(host).Host}");
    }

    public static async Task<(string Url, long ContentLength)?> ProbeWithDirectProxyFlipAsync(
        string instanceHost, string candidateUrl, string expectedMime, long knownLength, CancellationToken ct)
    {
        var variants = new List<string> { candidateUrl };
        if (BuildDirectOrProxiedFlip(instanceHost, candidateUrl) is { } alt)
            variants.Add(alt);

        foreach (var variant in variants)
        {
            var (ok, len) = await ProbeContainerRangeStrictAsync(variant, expectedMime, ct);
            if (ok) return (variant, len > 0 ? len : knownLength);
        }
        return null;
    }

    public static string? BuildDirectOrProxiedFlip(string instanceHost, string url)
    {
        if (!Uri.TryCreate(url, UriKind.Absolute, out var u)) return null;
        if (!Uri.TryCreate(instanceHost, UriKind.Absolute, out var inst)) return null;

        bool isProxied = u.Host.Equals(inst.Host, StringComparison.OrdinalIgnoreCase) &&
                         u.AbsolutePath.Contains("videoplayback", StringComparison.OrdinalIgnoreCase);
        if (isProxied)
        {
            var hm = Regex.Match(u.Query, @"[?&]host=([^&]+)");
            if (hm.Success)
            {
                string directHost = Uri.UnescapeDataString(hm.Groups[1].Value);
                string cleanQ = Regex.Replace(u.Query, @"([?&])host=[^&]+&?", "$1").TrimEnd('&', '?');
                return $"https://{directHost}/videoplayback{(cleanQ.Length > 0 && !cleanQ.StartsWith('?') ? "?" + cleanQ : cleanQ)}";
            }
        }
        else if (u.Host.EndsWith("googlevideo.com", StringComparison.OrdinalIgnoreCase))
        {
            string sep = string.IsNullOrEmpty(u.Query) ? "?" : u.Query + "&";
            return $"{inst.GetLeftPart(UriPartial.Authority)}/videoplayback{sep}host={Uri.EscapeDataString(u.Host)}";
        }
        return null;
    }

    public static async Task<bool> ProbeContainerRangeAsync(string url, string expectedMime, CancellationToken ct) =>
        (await ProbeContainerRangeStrictAsync(url, expectedMime, ct)).Ok;

    public static async Task<(bool Ok, long ContentLength)> ProbeContainerRangeStrictAsync(string url, string expectedMime, CancellationToken ct)
    {
        try
        {
            string current = url;
            for (int hop = 0; hop <= 5; hop++)
            {
                if (!await AcceptableStreamUrlAsync(current, ct))
                    return (false, 0);

                using var req = new HttpRequestMessage(HttpMethod.Get, current);
                req.Headers.Range = new System.Net.Http.Headers.RangeHeaderValue(0, 63);
                using var resp = await NoRedirectClient.SendAsync(req, HttpCompletionOption.ResponseHeadersRead, ct);
                int code = (int)resp.StatusCode;
                if (code is 301 or 302 or 303 or 307 or 308 && resp.Headers.Location != null)
                {
                    var next = resp.Headers.Location.IsAbsoluteUri ? resp.Headers.Location : new Uri(new Uri(current), resp.Headers.Location);
                    current = next.ToString();
                    continue;
                }
                if (resp.StatusCode != HttpStatusCode.PartialContent && !resp.IsSuccessStatusCode)
                    return (false, 0);

                long totalLen = resp.Content.Headers.ContentRange?.Length ?? resp.Content.Headers.ContentLength ?? 0;
                var bytes = await resp.Content.ReadAsByteArrayAsync(ct);
                if (bytes.Length < 4) return (false, 0);

                bool magicOk = expectedMime.Contains("mp4", StringComparison.OrdinalIgnoreCase)
                    ? bytes.Length >= 8 && bytes[4] == 'f' && bytes[5] == 't' && bytes[6] == 'y' && bytes[7] == 'p'
                    : expectedMime.Contains("webm", StringComparison.OrdinalIgnoreCase)
                        ? bytes[0] == 0x1A && bytes[1] == 0x45 && bytes[2] == 0xDF && bytes[3] == 0xA3
                        : expectedMime.Contains("ogg", StringComparison.OrdinalIgnoreCase)
                            ? bytes[0] == 'O' && bytes[1] == 'g' && bytes[2] == 'g' && bytes[3] == 'S'
                            : !expectedMime.Contains("mpeg", StringComparison.OrdinalIgnoreCase)
                              || (bytes[0] == 'I' && bytes[1] == 'D' && bytes[2] == '3')
                              || (bytes[0] == 0xFF && (bytes[1] & 0xE0) == 0xE0);

                if (magicOk && totalLen <= 0)
                {
                    try
                    {
                        using var headReq = new HttpRequestMessage(HttpMethod.Head, current);
                        using var headResp = await NoRedirectClient.SendAsync(headReq, ct);
                        totalLen = headResp.Content.Headers.ContentLength ?? 0;
                    }
                    catch { }
                }
                return (magicOk, totalLen);
            }
            return (false, 0);
        }
        catch { return (false, 0); }
    }

    private List<(AltKind Kind, string Host)> BuildOrder(AltKind preferred, string? custom, string op)
    {
        var list = new List<(AltKind Kind, string Host)>();
        if (!string.IsNullOrEmpty(custom)) list.Add((preferred, custom));

        var primary = preferred == AltKind.Piped ? BuiltinPiped : BuiltinInvidious;
        var secondary = preferred == AltKind.Piped ? BuiltinInvidious : BuiltinPiped;
        var secKind = preferred == AltKind.Piped ? AltKind.Invidious : AltKind.Piped;

        var builtins = primary.Select(h => (preferred, h)).Concat(secondary.Select(h => (secKind, h))).ToList();
        long nowUnix = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
        long nowMs = Environment.TickCount64;

        lock (_lock)
        {
            return list.Concat(builtins
                .Where(b =>
                {
                    if (!_health.TryGetValue($"{op}|{b.Item2}", out var hr)) return true;
                    if (hr.DownUntilMs > nowMs) return false;
                    if (hr.Streak >= 2)
                    {
                        long backoffSec = Math.Min(12 * 3600L, 600L << Math.Min(6, hr.Streak - 2));
                        if (nowUnix - hr.LastFail < backoffSec) return false;
                    }
                    return true;
                })
                .OrderByDescending(b =>
                {
                    if (!_health.TryGetValue($"{op}|{b.Item2}", out var hr)) return 0L;
                    return hr.LastOk > hr.LastFail ? hr.LastOk : -hr.Streak;
                })).ToList();
        }
    }

    private void NoteHealth(string opKey, bool ok, bool unreachable, string error)
    {
        long nowUnix = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
        lock (_lock)
        {
            if (!_health.TryGetValue(opKey, out var hr)) _health[opKey] = hr = new HealthRecord();
            if (ok)
            {
                hr.LastOk = nowUnix;
                hr.Streak = 0;
                hr.Error = "";
                hr.DownUntilMs = 0;
            }
            else
            {
                hr.LastFail = nowUnix;
                hr.Streak++;
                hr.Error = error;
                if (unreachable) hr.DownUntilMs = Environment.TickCount64 + 60_000;
            }
            SafeStorage.WriteJson(AppPaths.AltSourceHealthFile, _health);
        }
    }
}

public sealed class SoundCloudFallback
{
    private string? _clientId;
    private DateTime _clientIdAt;
    private readonly SemaphoreSlim _idLock = new(1, 1);

    public async Task<SoundCloudResult?> FindAsync(Track track, CancellationToken ct)
    {
        if (track.DurationMs <= 0) return null;
        try
        {
            var cid = await GetClientIdAsync(false, ct);
            if (string.IsNullOrEmpty(cid)) return null;

            var q = $"{track.ArtistLine} {track.Name}".Trim();
            var url = $"https://api-v2.soundcloud.com/search/tracks?q={Uri.EscapeDataString(q)}&limit=20&client_id={cid}";
            using var resp = await HttpHelper.NeutralClient.GetAsync(url, ct);
            if (resp.StatusCode is HttpStatusCode.Unauthorized or HttpStatusCode.Forbidden)
            {
                cid = await GetClientIdAsync(true, ct);
                if (string.IsNullOrEmpty(cid)) return null;
                url = $"https://api-v2.soundcloud.com/search/tracks?q={Uri.EscapeDataString(q)}&limit=20&client_id={cid}";
            }
            var json = await HttpHelper.NeutralClient.GetStringAsync(url, ct);
            using var doc = JsonDocument.Parse(json);
            if (!doc.RootElement.TryGetProperty("collection", out var col)) return null;

            (string Title, string User, int DurMs, string ProgUrl, string Auth, double Score) best = default;
            best.Score = double.NegativeInfinity;

            foreach (var item in col.EnumerateArray())
            {
                var policy = item.TryGetProperty("policy", out var pol) ? pol.GetString() : "";
                if (policy != "ALLOW") continue;
                int durMs = item.TryGetProperty("duration", out var d) && d.ValueKind == JsonValueKind.Number ? d.GetInt32() : 0;
                if (Math.Abs(durMs - track.DurationMs) > 3000) continue;

                string? progUrl = null;
                if (item.TryGetProperty("media", out var media) && media.TryGetProperty("transcodings", out var trans))
                {
                    foreach (var tr in trans.EnumerateArray())
                    {
                        var snipped = tr.TryGetProperty("snipped", out var sn) && sn.GetBoolean();
                        var proto = tr.TryGetProperty("format", out var fmt) && fmt.TryGetProperty("protocol", out var pr) ? pr.GetString() : "";
                        var mime = tr.TryGetProperty("format", out var fmt2) && fmt2.TryGetProperty("mime_type", out var mp) ? mp.GetString() ?? "" : "";
                        if (!snipped && proto == "progressive" && mime.Contains("mpeg", StringComparison.OrdinalIgnoreCase))
                        {
                            progUrl = tr.TryGetProperty("url", out var u) ? u.GetString() : null;
                            break;
                        }
                    }
                }
                if (string.IsNullOrEmpty(progUrl)) continue;

                var title = item.TryGetProperty("title", out var tp) ? (tp.GetString() ?? "") : "";
                var user = item.TryGetProperty("user", out var up) && up.TryGetProperty("username", out var un) ? (un.GetString() ?? "") : "";
                var auth = item.TryGetProperty("track_authorization", out var ta) ? (ta.GetString() ?? "") : "";
                if (CountExtraWords(track.Name, title) > 2) continue;
                double score = TrackMatchScorer.ScoreCandidate(track, title, user, durMs);
                if (score >= 70 && score > best.Score)
                    best = (title, user, durMs, progUrl, auth, score);
            }

            if (string.IsNullOrEmpty(best.ProgUrl)) return null;
            var resolveUrl = $"{best.ProgUrl}?client_id={cid}&track_authorization={Uri.EscapeDataString(best.Auth ?? "")}";
            var signedJson = await HttpHelper.NeutralClient.GetStringAsync(resolveUrl, ct);
            using var sDoc = JsonDocument.Parse(signedJson);
            var streamUrl = sDoc.RootElement.TryGetProperty("url", out var su) ? su.GetString() : null;
            if (string.IsNullOrEmpty(streamUrl)) return null;

            if (!await AltSourceClient.ProbeContainerRangeAsync(streamUrl, "audio/mpeg", ct)) return null;
            AppLogger.Info("SoundCloud", $"Served '{track.Name}' via SoundCloud: '{best.Title}' by {best.User} (score {best.Score:0})");
            return new SoundCloudResult(streamUrl, best.Title ?? "", best.User ?? "", best.DurMs, 128, 0);
        }
        catch (Exception ex)
        {
            AppLogger.Warn("SoundCloud", $"Fallback search failed for '{track.Name}': {ex.Message}");
            return null;
        }
    }

    private async Task<string?> GetClientIdAsync(bool force, CancellationToken ct)
    {
        await _idLock.WaitAsync(ct);
        try
        {
            if (!force && !string.IsNullOrEmpty(_clientId) && (DateTime.UtcNow - _clientIdAt).TotalHours < 12)
                return _clientId;
            var html = await HttpHelper.NeutralClient.GetStringAsync("https://soundcloud.com/", ct);
            var scripts = Regex.Matches(html, @"https://a-v2\.sndcdn\.com/assets/[^\s""']+\.js");
            for (int i = scripts.Count - 1; i >= Math.Max(0, scripts.Count - 6); i--)
            {
                var js = await HttpHelper.NeutralClient.GetStringAsync(scripts[i].Value, ct);
                var m = Regex.Match(js, @"client_id\s*:\s*""([A-Za-z0-9]{32})""");
                if (m.Success)
                {
                    _clientId = m.Groups[1].Value;
                    _clientIdAt = DateTime.UtcNow;
                    return _clientId;
                }
            }
            if (scripts.Count > 0) { }
            return _clientId;
        }
        catch { }
        finally { _idLock.Release(); }
        return _clientId;
    }

    private static int CountExtraWords(string expectedName, string candidateTitle)
    {
        var expSet = new HashSet<string>(
            Regex.Replace(expectedName.ToLowerInvariant(), @"[^a-z0-9\s]", " ").Split(' ', StringSplitOptions.RemoveEmptyEntries),
            StringComparer.Ordinal);
        int extra = 0;
        foreach (var w in Regex.Replace(candidateTitle.ToLowerInvariant(), @"[^a-z0-9\s]", " ").Split(' ', StringSplitOptions.RemoveEmptyEntries))
        {
            if (w.Length >= 2 && !expSet.Contains(w)) extra++;
        }
        return extra;
    }
}
