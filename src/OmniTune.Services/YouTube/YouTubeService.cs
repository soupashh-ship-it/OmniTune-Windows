using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Net;
using System.Net.Http;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;
using System.Threading;
using System.Threading.Tasks;
using OmniTune.Audio;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Core.Storage;
using YoutubeExplode;

namespace OmniTune.Services.YouTube;

public sealed record SponsorSegment(double StartSec, double EndSec, string Category, double VideoDurationSec = 0);

public sealed record VideoPictureStream(
    string Url,
    string MimeType,
    int Width,
    int Height,
    int Fps,
    int Bitrate,
    long ContentLength,
    int DurationSec,
    bool IsStatic,
    string VideoId);

public sealed class YouTubeStreamService : IStreamResolver
{
    private sealed class CachedStreamEntry
    {
        public required string Url { get; init; }
        public required string MimeType { get; init; }
        public required string SourceProvider { get; init; }
        public float? LoudnessDb { get; init; }
        public int Itag { get; init; }
        public string Codec { get; init; } = "";
        public int BitrateKbps { get; init; }
        public long ContentLength { get; init; }
        public DateTime ExpiresUtc { get; init; }
        public DateTime FetchedUtc { get; init; }
    }

    private readonly YoutubeClient _yt;
    private readonly AltSourceClient _alt = new();
    private readonly SoundCloudFallback _soundCloud = new();
    private readonly object _matchLock = new();
    private readonly Dictionary<string, YouTubeMatch> _matches = [];
    private readonly Dictionary<string, YouTubeMatch> _sessionPins = [];
    private readonly ConcurrentDictionary<string, CachedStreamEntry> _streamCache = new();
    private static readonly object _sbLock = new();
    private static Dictionary<string, List<SponsorSegment>>? _sbDiskCache;

    private string? _visitorData;
    private long _youtubeLimitedUntilMs;
    private DateTime _sessionStartedUtc = DateTime.MinValue;
    private readonly SemaphoreSlim _sessionLock = new(1, 1);

    public const string AndroidUa = "com.google.android.youtube/21.26.364 (Linux; U; Android 11) gzip";
    public const string IosUa = "com.google.ios.youtube/20.10.4 (iPhone16,2; U; CPU iOS 18_3_2 like Mac OS X;)";
    public const string VisionOsUa = "Mozilla/5.0 (Macintosh; Intel Mac OS X 15_7_3) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/26.0 Safari/605.1.15";
    public const string AndroidVrUa = "com.google.android.apps.youtube.vr.oculus/1.60.19 (Linux; U; Android 12L; eureka-user Build/SQ3A.220605.009.A1) gzip";

    public YouTubeStreamService()
    {
        _yt = new YoutubeClient(HttpHelper.Client);
        LoadMatches();
    }

    private void LoadMatches()
    {
        try
        {
            if (!File.Exists(AppPaths.MatchesFile)) return;
            var json = File.ReadAllText(AppPaths.MatchesFile);
            if (string.IsNullOrWhiteSpace(json)) return;
            using var doc = JsonDocument.Parse(json);
            if (doc.RootElement.ValueKind != JsonValueKind.Object) return;

            foreach (var prop in doc.RootElement.EnumerateObject())
            {
                if (prop.Value.ValueKind == JsonValueKind.String)
                {
                    var vid = prop.Value.GetString();
                    if (!string.IsNullOrEmpty(vid))
                        _matches[prop.Name] = new YouTubeMatch { VideoId = vid, UserPinned = true, Score = 100 };
                }
                else if (prop.Value.ValueKind == JsonValueKind.Object)
                {
                    var m = JsonSerializer.Deserialize<YouTubeMatch>(prop.Value.GetRawText());
                    if (m != null && !string.IsNullOrEmpty(m.VideoId))
                        _matches[prop.Name] = m;
                }
            }
        }
        catch { }
    }

    private void SaveMatchesLocked() => SafeStorage.WriteJson(AppPaths.MatchesFile, _matches);

    public void PinMatch(string trackId, string videoId) =>
        PinMatch(trackId, new YouTubeMatch { VideoId = videoId, UserPinned = true, Score = 100 });

    public void PinMatch(string trackId, YouTubeMatch match)
    {
        if (string.IsNullOrEmpty(trackId) || string.IsNullOrEmpty(match.VideoId)) return;
        match.UserPinned = true;
        match.Score = 100;
        lock (_matchLock)
        {
            _sessionPins.Remove(trackId);
            _matches[trackId] = match;
            SaveMatchesLocked();
        }
        ForgetStream(match.VideoId);
    }

    public void PinForSession(string trackId, YouTubeMatch match)
    {
        if (string.IsNullOrEmpty(trackId) || string.IsNullOrEmpty(match.VideoId)) return;
        match.UserPinned = false;
        if (match.Score <= 0) match.Score = 100;
        lock (_matchLock) _sessionPins[trackId] = match;
    }

    public void ClearSessionPins()
    {
        lock (_matchLock) _sessionPins.Clear();
    }

    public YouTubeMatch? GetCachedMatch(string trackId)
    {
        lock (_matchLock)
        {
            if (_sessionPins.TryGetValue(trackId, out var sp)) return sp;
            return _matches.TryGetValue(trackId, out var m) ? m : null;
        }
    }

    public void ForgetStream(string videoId)
    {
        foreach (var k in _streamCache.Keys.Where(k => k.StartsWith(videoId + "|", StringComparison.Ordinal)).ToList())
            _streamCache.TryRemove(k, out _);
    }

    public void ClearAltStreams()
    {
        foreach (var kv in _streamCache.ToArray())
        {
            if (!kv.Value.SourceProvider.Equals("YouTube", StringComparison.OrdinalIgnoreCase))
                _streamCache.TryRemove(kv.Key, out _);
        }
    }

    public async Task<List<YouTubeMatch>> SearchMatchesAsync(Track track, CancellationToken ct = default)
    {
        var query = $"{track.ArtistLine} - {track.Name}".Trim(' ', '-');
        var results = new List<YouTubeMatch>();
        var seen = new HashSet<string>(StringComparer.Ordinal);

        if (!IsYoutubeLimited())
        {
            try
            {
                var ytm = new YtMusicClient();
                var songs = await ytm.SearchSongsAsync(query, 12, ct);
                foreach (var s in songs)
                {
                    if (!seen.Add(s.VideoId)) continue;
                    results.Add(new YouTubeMatch
                    {
                        VideoId = s.VideoId,
                        Title = s.Name,
                        Author = s.ArtistLine,
                        DurationMs = s.DurationMs,
                        ThumbnailUrl = MediaImage.Pick(s.Album.Images, 250)?.Url ?? "",
                        Score = TrackMatchScorer.ScoreCandidate(track, s.Name, s.ArtistLine, s.DurationMs) + 6 // YTM music catalog boost
                    });
                }
            }
            catch (OperationCanceledException) { throw; }
            catch { }

            if (results.Count < 4)
            {
                try
                {
                    int added = 0;
                    await foreach (var v in _yt.Search.GetVideosAsync(query, ct))
                    {
                        var vid = v.Id.Value;
                        if (seen.Add(vid))
                        {
                            int durMs = (int)(v.Duration?.TotalMilliseconds ?? 0);
                            results.Add(new YouTubeMatch
                            {
                                VideoId = vid,
                                Title = v.Title,
                                Author = v.Author.ChannelTitle,
                                DurationMs = durMs,
                                ThumbnailUrl = v.Thumbnails.FirstOrDefault()?.Url ?? "",
                                Score = TrackMatchScorer.ScoreCandidate(track, v.Title, v.Author.ChannelTitle, durMs)
                            });
                        }
                        if (++added >= 10) break;
                    }
                }
                catch (OperationCanceledException) { throw; }
                catch { }
            }
        }

        if (results.Count == 0 && AltSourceClient.ParseKind(AppSettings.Current.AltSource) != AltKind.Off)
        {
            var altHits = await _alt.SearchAsync(query, ct);
            foreach (var (vid, title, chan, durMs) in altHits)
            {
                if (!seen.Add(vid)) continue;
                results.Add(new YouTubeMatch
                {
                    VideoId = vid,
                    Title = title,
                    Author = chan,
                    DurationMs = durMs,
                    ThumbnailUrl = $"https://i.ytimg.com/vi/{vid}/hqdefault.jpg",
                    Score = TrackMatchScorer.ScoreCandidate(track, title, chan, durMs)
                });
            }
        }

        var ordered = results.OrderByDescending(r => r.Score).ToList();
        var cur = GetCachedMatch(track.Id);
        if (cur != null)
        {
            ordered.RemoveAll(r => r.VideoId == cur.VideoId);
            ordered.Insert(0, cur);
        }
        return ordered;
    }

    private async Task<string?> EnsureVisitorDataAsync(CancellationToken ct, bool forceRefresh = false)
    {
        await _sessionLock.WaitAsync(ct);
        try
        {
            if (!forceRefresh && !string.IsNullOrEmpty(_visitorData)) return _visitorData;
            if (forceRefresh && (DateTime.UtcNow - _sessionStartedUtc).TotalSeconds < 20 && !string.IsNullOrEmpty(_visitorData))
                return _visitorData;

            using var req = new HttpRequestMessage(HttpMethod.Get, "https://www.youtube.com/sw.js_data");
            req.Headers.TryAddWithoutValidation("User-Agent", VisionOsUa);
            using var resp = await HttpHelper.NeutralClient.SendAsync(req, ct);
            var raw = await resp.Content.ReadAsStringAsync(ct);
            if (raw.StartsWith(")]}'", StringComparison.Ordinal)) raw = raw[4..];
            var m = Regex.Match(raw, @"""(C[A-Za-z0-9_\-%]{15,})""");
            if (m.Success)
            {
                _visitorData = m.Groups[1].Value;
                _sessionStartedUtc = DateTime.UtcNow;
            }
            if (string.IsNullOrEmpty(_visitorData))
            {
                // Fallback: youtubei/v1/visitor_id
                using var vReq = new HttpRequestMessage(HttpMethod.Post, "https://www.youtube.com/youtubei/v1/visitor_id?prettyPrint=false")
                {
                    Content = new StringContent("{\"context\":{\"client\":{\"clientName\":\"WEB\",\"clientVersion\":\"2.20250101.00.00\"}}}", Encoding.UTF8, "application/json")
                };
                vReq.Headers.TryAddWithoutValidation("User-Agent", VisionOsUa);
                using var vResp = await HttpHelper.NeutralClient.SendAsync(vReq, ct);
                if (vResp.IsSuccessStatusCode)
                {
                    using var vDoc = JsonDocument.Parse(await vResp.Content.ReadAsStringAsync(ct));
                    if (vDoc.RootElement.TryGetProperty("responseContext", out var rc) &&
                        rc.TryGetProperty("visitorData", out var vdProp))
                    {
                        var vd = vdProp.GetString();
                        if (!string.IsNullOrEmpty(vd))
                        {
                            _visitorData = vd;
                            _sessionStartedUtc = DateTime.UtcNow;
                        }
                    }
                }
            }
        }
        catch { }
        finally { _sessionLock.Release(); }
        return _visitorData;
    }

    private bool IsYoutubeLimited() => Environment.TickCount64 < Interlocked.Read(ref _youtubeLimitedUntilMs);
    private void NoteYoutubeLimited()
    {
        if (AltSourceClient.ParseKind(AppSettings.Current.AltSource) != AltKind.Off)
            Interlocked.Exchange(ref _youtubeLimitedUntilMs, Environment.TickCount64 + 180_000);
    }

    public async Task<(string Url, string MimeType, YouTubeMatch Match)?> ResolveAudioStreamAsync(
        Track track, AudioQuality quality, CancellationToken ct)
    {
        // Explicit YouTube video ("yt:<id>" or track.VideoId)
        string? explicitVid = !string.IsNullOrEmpty(track.VideoId) ? track.VideoId
            : (track.Id.StartsWith("yt:", StringComparison.Ordinal) && track.Id.Length > 3 ? track.Id[3..] : null);

        if (!string.IsNullOrEmpty(explicitVid))
        {
            var pinMatch = GetCachedMatch(track.Id) ?? new YouTubeMatch
            {
                VideoId = explicitVid,
                Title = track.Name,
                Author = track.ArtistLine,
                DurationMs = track.DurationMs,
                Score = 100,
                UserPinned = !string.IsNullOrEmpty(track.Id) && GetCachedMatch(track.Id)?.UserPinned == true
            };
            var stream = await ResolveVideoStreamAsync(explicitVid, quality, bypassCache: false, ct);
            if (stream != null)
            {
                pinMatch.LoudnessDb = stream.LoudnessDb;
                pinMatch.SourceProvider = stream.SourceProvider;
                pinMatch.Itag = stream.Itag;
                pinMatch.Codec = stream.Codec;
                pinMatch.BitrateKbps = stream.BitrateKbps;
                pinMatch.ContentLength = stream.ContentLength;
                return (stream.Url, stream.MimeType, pinMatch);
            }
        }

        // Cached match (pinned or confident auto-match)
        var cached = GetCachedMatch(track.Id);
        if (cached != null)
        {
            var stream = await ResolveVideoStreamAsync(cached.VideoId, quality, bypassCache: false, ct);
            if (stream != null)
            {
                cached.LoudnessDb = stream.LoudnessDb;
                cached.SourceProvider = stream.SourceProvider;
                cached.Itag = stream.Itag;
                cached.Codec = stream.Codec;
                cached.BitrateKbps = stream.BitrateKbps;
                cached.ContentLength = stream.ContentLength;
                return (stream.Url, stream.MimeType, cached);
            }
            if (cached.UserPinned) return null;
        }

        // Search & try top candidates scoring >= 40
        var candidates = await SearchMatchesAsync(track, ct);
        var viable = candidates
            .Where(c => c.VideoId != cached?.VideoId && c.VideoId != explicitVid && c.Score >= 40)
            .Take(4)
            .ToList();
        if (viable.Count == 0 && candidates.Count > 0 && candidates[0].VideoId != cached?.VideoId && candidates[0].VideoId != explicitVid)
            viable.Add(candidates[0]);

        for (int i = 0; i < viable.Count; i++)
        {
            var cand = viable[i];
            var stream = await ResolveVideoStreamAsync(cand.VideoId, quality, bypassCache: false, ct);
            if (stream != null)
            {
                cand.LoudnessDb = stream.LoudnessDb;
                cand.SourceProvider = stream.SourceProvider;
                cand.Itag = stream.Itag;
                cand.Codec = stream.Codec;
                cand.BitrateKbps = stream.BitrateKbps;
                cand.ContentLength = stream.ContentLength;
                bool confident = (i == 0 || cand.Score >= 60) && stream.SourceProvider == "YouTube" && !string.IsNullOrEmpty(track.Id);
                if (confident)
                {
                    lock (_matchLock)
                    {
                        _matches[track.Id] = cand;
                        SaveMatchesLocked();
                    }
                }
                return (stream.Url, stream.MimeType, cand);
            }
        }

        // Last resort: SoundCloud full-length MP3 stand-in (only when backup source & SoundCloud enabled)
        if (AltSourceClient.ParseKind(AppSettings.Current.AltSource) != AltKind.Off &&
            AppSettings.Current.AltSoundCloud && track.DurationMs > 0)
        {
            var sc = await _soundCloud.FindAsync(track, ct);
            if (sc != null)
            {
                var scMatch = new YouTubeMatch
                {
                    VideoId = "",
                    Title = sc.Title,
                    Author = sc.Uploader,
                    DurationMs = sc.DurationMs,
                    SourceProvider = "SoundCloud",
                    Score = 80
                };
                return (sc.Url, "audio/mpeg", scMatch);
            }
        }

        return null;
    }

    private async Task<CachedStreamEntry?> ResolveVideoStreamAsync(string videoId, AudioQuality quality, bool bypassCache, CancellationToken ct)
    {
        var cacheKey = $"{videoId}|{(quality == AudioQuality.High ? "h" : "n")}";
        bool altEnabled = AltSourceClient.ParseKind(AppSettings.Current.AltSource) != AltKind.Off;

        if (!bypassCache && _streamCache.TryGetValue(cacheKey, out var cached) &&
            cached.ExpiresUtc > DateTime.UtcNow &&
            (cached.SourceProvider == "YouTube" || altEnabled))
        {
            return cached;
        }

        if (!altEnabled || !IsYoutubeLimited())
        {
            for (int attempt = 0; attempt < 2; attempt++)
            {
                var visitor = await EnsureVisitorDataAsync(ct, forceRefresh: attempt > 0);
                var visionBody = BuildPlayerPayload(videoId, new
                {
                    clientName = "VISIONOS",
                    clientVersion = "1.02",
                    deviceMake = "Apple",
                    deviceModel = "RealityDevice17,1",
                    osName = "visionOS",
                    osVersion = "26.5.23O471",
                    visitorData = visitor ?? "",
                    hl = "en",
                    gl = "US"
                });
                var found = await TryPlayerClientAsync(videoId, "VISIONOS", visionBody, VisionOsUa, visitor, quality, ct);
                if (found != null)
                {
                    var entry = new CachedStreamEntry
                    {
                        Url = found.Value.Url,
                        MimeType = found.Value.MimeType,
                        SourceProvider = "YouTube",
                        LoudnessDb = found.Value.LoudnessDb,
                        Itag = found.Value.Itag,
                        Codec = found.Value.Codec,
                        BitrateKbps = found.Value.BitrateKbps,
                        ContentLength = found.Value.ContentLength,
                        ExpiresUtc = ParseExpiryUtc(found.Value.Url, TimeSpan.FromHours(5)),
                        FetchedUtc = DateTime.UtcNow
                    };
                    StoreStreamCache(cacheKey, entry);
                    return entry;
                }
                _visitorData = null;
            }

            int sts = await YouTubePlayerCipher.Current.GetStsAsync(ct);
            var fallbacks = new (string Name, string Payload, string Ua)[]
            {
                ("ANDROID", BuildPlayerPayload(videoId, new
                {
                    clientName = "ANDROID",
                    clientVersion = "21.26.364",
                    osName = "Android",
                    osVersion = "11",
                    androidSdkVersion = 30,
                    hl = "en",
                    gl = "US"
                }), AndroidUa),
                ("IOS", BuildPlayerPayload(videoId, new
                {
                    clientName = "IOS",
                    clientVersion = "20.10.4",
                    deviceMake = "Apple",
                    deviceModel = "iPhone16,2",
                    osName = "iPhone",
                    osVersion = "18.3.2.22D82",
                    hl = "en",
                    gl = "US"
                }), IosUa),
                ("ANDROID_VR", BuildPlayerPayload(videoId, new
                {
                    clientName = "ANDROID_VR",
                    clientVersion = "1.61.48",
                    deviceMake = "Oculus",
                    deviceModel = "Quest 3",
                    osName = "Android",
                    osVersion = "12L",
                    androidSdkVersion = 32,
                    hl = "en",
                    gl = "US"
                }), AndroidVrUa),
                ("TVHTML5_SIMPLY_EMBEDDED_PLAYER", JsonSerializer.Serialize(new
                {
                    videoId,
                    contentCheckOk = true,
                    racyCheckOk = true,
                    context = new
                    {
                        client = new
                        {
                            clientName = "TVHTML5_SIMPLY_EMBEDDED_PLAYER",
                            clientVersion = "2.0",
                            hl = "en",
                            gl = "US"
                        },
                        thirdParty = new { embedUrl = $"https://www.youtube.com/embed/{videoId}" }
                    },
                    playbackContext = sts > 0 ? new { contentPlaybackContext = new { signatureTimestamp = sts } } : null
                }), VisionOsUa)
            };

            foreach (var (name, body, ua) in fallbacks)
            {
                var found = await TryPlayerClientAsync(videoId, name, body, ua, null, quality, ct);
                if (found != null)
                {
                    var entry = new CachedStreamEntry
                    {
                        Url = found.Value.Url,
                        MimeType = found.Value.MimeType,
                        SourceProvider = "YouTube",
                        LoudnessDb = found.Value.LoudnessDb,
                        Itag = found.Value.Itag,
                        Codec = found.Value.Codec,
                        BitrateKbps = found.Value.BitrateKbps,
                        ContentLength = found.Value.ContentLength,
                        ExpiresUtc = ParseExpiryUtc(found.Value.Url, TimeSpan.FromHours(5)),
                        FetchedUtc = DateTime.UtcNow
                    };
                    StoreStreamCache(cacheKey, entry);
                    return entry;
                }
            }
        }

        if (altEnabled)
        {
            var altRes = await _alt.ResolveStreamAsync(videoId, quality, ct);
            if (altRes != null)
            {
                var entry = new CachedStreamEntry
                {
                    Url = altRes.Url,
                    MimeType = altRes.MimeType,
                    SourceProvider = altRes.SourceLabel,
                    ExpiresUtc = DateTime.UtcNow.AddHours(1),
                    FetchedUtc = DateTime.UtcNow
                };
                StoreStreamCache(cacheKey, entry);
                return entry;
            }
        }
        return null;
    }

    private readonly ConcurrentDictionary<string, (DateTime Expires, VideoPictureStream Stream)> _videoPictureCache = new();

    public void RenewVideoSession()
    {
        _visitorData = null;
        _videoPictureCache.Clear();
    }

    public static bool LooksStaticVideo(long contentLength, int durationSec, int width, int height)
    {
        if (contentLength <= 0 || durationSec < 1) return false;
        double avgKbps = contentLength * 8.0 / durationSec / 1000.0;
        double minKbps = Math.Max(45.0, 200.0 * (Math.Max(1, width) * Math.Max(1, height)) / (1280.0 * 720.0));
        return avgKbps < minKbps;
    }

    public async Task<VideoPictureStream?> GetVideoPictureStreamAsync(
        string videoId, int maxRows = 720, bool allowVp9 = false, bool allowAv1 = false, bool bypassCache = false, CancellationToken ct = default)
    {
        if (string.IsNullOrWhiteSpace(videoId)) return null;
        int capRows = Math.Clamp(maxRows <= 0 ? 720 : maxRows, 144, 1080);
        string key = $"{videoId}|{capRows}|{(allowVp9 ? 'v' : '-')}{(allowAv1 ? 'a' : '-')}";

        if (!bypassCache && _videoPictureCache.TryGetValue(key, out var hit) && hit.Expires > DateTime.UtcNow)
            return hit.Stream;

        for (int attempt = 0; attempt < 2; attempt++)
        {
            var visitor = await EnsureVisitorDataAsync(ct, forceRefresh: attempt > 0);
            var clients = new (string Name, string Payload, string Ua)[]
            {
                ("VISIONOS", BuildPlayerPayload(videoId, new { clientName = "VISIONOS", clientVersion = "1.02", deviceMake = "Apple", deviceModel = "RealityDevice17,1", osName = "visionOS", osVersion = "26.5.23O471", visitorData = visitor ?? "", hl = "en", gl = "US" }), VisionOsUa),
                ("ANDROID", BuildPlayerPayload(videoId, new { clientName = "ANDROID", clientVersion = "21.26.364", osName = "Android", osVersion = "11", androidSdkVersion = 30, hl = "en", gl = "US" }), AndroidUa),
                ("IOS", BuildPlayerPayload(videoId, new { clientName = "IOS", clientVersion = "20.10.4", deviceMake = "Apple", deviceModel = "iPhone16,2", osName = "iPhone", osVersion = "18.3.2.22D82", hl = "en", gl = "US" }), IosUa),
                ("ANDROID_VR", BuildPlayerPayload(videoId, new { clientName = "ANDROID_VR", clientVersion = "1.61.48", deviceMake = "Oculus", deviceModel = "Quest 3", osName = "Android", osVersion = "12L", androidSdkVersion = 32, hl = "en", gl = "US" }), AndroidVrUa)
            };

            foreach (var (cName, body, ua) in clients)
            {
                var found = await TryVideoPictureClientAsync(videoId, cName, body, ua, cName == "VISIONOS" ? visitor : null, capRows, allowVp9, allowAv1, ct);
                if (found != null)
                {
                    if (_videoPictureCache.Count > 64) _videoPictureCache.Clear();
                    _videoPictureCache[key] = (ParseExpiryUtc(found.Url, TimeSpan.FromHours(5)), found);
                    return found;
                }
            }
            _visitorData = null;
        }
        return null;
    }

    private async Task<VideoPictureStream?> TryVideoPictureClientAsync(
        string videoId, string clientName, string bodyJson, string userAgent, string? visitorData,
        int maxRows, bool allowVp9, bool allowAv1, CancellationToken ct)
    {
        try
        {
            using var req = new HttpRequestMessage(HttpMethod.Post, "https://www.youtube.com/youtubei/v1/player?prettyPrint=false")
            {
                Content = new StringContent(bodyJson, Encoding.UTF8, "application/json")
            };
            req.Headers.TryAddWithoutValidation("User-Agent", userAgent);
            if (!string.IsNullOrEmpty(visitorData)) req.Headers.TryAddWithoutValidation("X-Goog-Visitor-Id", visitorData);
            using var resp = await HttpHelper.NeutralClient.SendAsync(req, ct);
            if ((int)resp.StatusCode == 429) { NoteYoutubeLimited(); return null; }
            if (!resp.IsSuccessStatusCode) return null;

            using var doc = JsonDocument.Parse(await resp.Content.ReadAsStringAsync(ct));
            var root = doc.RootElement;
            if (root.TryGetProperty("playabilityStatus", out var ps) && ps.TryGetProperty("status", out var st) && st.GetString() != "OK")
                return null;
            if (!root.TryGetProperty("streamingData", out var sd)) return null;

            int videoDurSec = 0;
            if (root.TryGetProperty("videoDetails", out var vd) && vd.TryGetProperty("lengthSeconds", out var ls))
            {
                if (ls.ValueKind == JsonValueKind.String) int.TryParse(ls.GetString(), out videoDurSec);
                else if (ls.ValueKind == JsonValueKind.Number) videoDurSec = ls.GetInt32();
            }

            var avc = new List<VideoPictureStream>();
            var opt = new List<VideoPictureStream>();
            var muxed = new List<VideoPictureStream>();

            void ParseFormats(string prop, bool isMuxed)
            {
                if (!sd.TryGetProperty(prop, out var arr)) return;
                foreach (var f in arr.EnumerateArray())
                {
                    var url = f.TryGetProperty("url", out var u) ? u.GetString() : null;
                    var mime = f.TryGetProperty("mimeType", out var mp) ? (mp.GetString() ?? "") : "";
                    if (string.IsNullOrEmpty(url) || !mime.StartsWith("video/", StringComparison.OrdinalIgnoreCase)) continue;
                    int w = f.TryGetProperty("width", out var wp) && wp.ValueKind == JsonValueKind.Number ? wp.GetInt32() : 0;
                    int h = f.TryGetProperty("height", out var hp) && hp.ValueKind == JsonValueKind.Number ? hp.GetInt32() : 0;
                    int fps = f.TryGetProperty("fps", out var fp) && fp.ValueKind == JsonValueKind.Number ? fp.GetInt32() : 30;
                    int br = f.TryGetProperty("bitrate", out var bp) && bp.ValueKind == JsonValueKind.Number ? bp.GetInt32() : 0;
                    long clen = 0;
                    if (f.TryGetProperty("contentLength", out var cp))
                    {
                        if (cp.ValueKind == JsonValueKind.String) long.TryParse(cp.GetString(), out clen);
                        else if (cp.ValueKind == JsonValueKind.Number) clen = cp.GetInt64();
                    }
                    int rows = Math.Min(w, h);
                    if (rows <= 0) rows = h;
                    if (rows > maxRows) continue;

                    bool isAvc = mime.Contains("avc1", StringComparison.OrdinalIgnoreCase) || mime.Contains("avc3", StringComparison.OrdinalIgnoreCase);
                    bool isVp9 = mime.Contains("vp9", StringComparison.OrdinalIgnoreCase) || mime.Contains("vp09", StringComparison.OrdinalIgnoreCase);
                    bool isAv1 = mime.Contains("av01", StringComparison.OrdinalIgnoreCase);
                    bool isStatic = !isMuxed && LooksStaticVideo(clen, videoDurSec, w, h);
                    var vps = new VideoPictureStream(url!, mime, w, h, fps, br, clen, videoDurSec, isStatic, videoId);

                    if (isMuxed)
                    {
                        if (isAvc) muxed.Add(vps);
                    }
                    else if (isAvc && !mime.Contains("webm", StringComparison.OrdinalIgnoreCase))
                    {
                        avc.Add(vps);
                    }
                    else if ((isVp9 && allowVp9) || (isAv1 && allowAv1))
                    {
                        opt.Add(vps);
                    }
                }
            }

            ParseFormats("adaptiveFormats", false);
            ParseFormats("formats", true);

            static VideoPictureStream? PickBest(List<VideoPictureStream> list) => list
                .OrderByDescending(v => Math.Min(v.Width, v.Height))
                .ThenByDescending(v => v.Fps is > 0 and <= 30 ? 1 : 0)
                .ThenByDescending(v => v.Bitrate)
                .FirstOrDefault();

            var chosen = PickBest(avc);
            int avcRows = chosen != null ? Math.Min(chosen.Width, chosen.Height) : 0;
            if (chosen == null || (avcRows < Math.Min(480, maxRows) && opt.Count > 0))
            {
                var optBest = PickBest(opt);
                if (optBest != null && Math.Min(optBest.Width, optBest.Height) > avcRows)
                    chosen = optBest;
            }
            chosen ??= PickBest(muxed);
            if (chosen == null) return null;

            long probeStart = chosen.ContentLength > 8192 ? chosen.ContentLength / 2 : 0;
            long probeEnd = chosen.ContentLength > 0 ? Math.Min(chosen.ContentLength - 1, probeStart + 1023) : probeStart + 1023;
            var sep = chosen.Url.Contains('?') ? "&" : "?";
            using var pReq = new HttpRequestMessage(HttpMethod.Get, $"{chosen.Url}{sep}range={probeStart}-{probeEnd}");
            pReq.Headers.TryAddWithoutValidation("User-Agent", userAgent);
            using var pResp = await HttpHelper.NeutralClient.SendAsync(pReq, HttpCompletionOption.ResponseHeadersRead, ct);
            if (!pResp.IsSuccessStatusCode) return null;

            return chosen;
        }
        catch (OperationCanceledException) { throw; }
        catch { return null; }
    }

    public async Task<(string Url, string MimeType, long ContentLength)?> GetSoundtrackStreamAsync(string videoId, CancellationToken ct = default)
    {
        if (string.IsNullOrWhiteSpace(videoId)) return null;
        var visitor = await EnsureVisitorDataAsync(ct);
        var clients = new (string Payload, string Ua)[]
        {
            (BuildPlayerPayload(videoId, new { clientName = "ANDROID", clientVersion = "21.26.364", osName = "Android", osVersion = "11", androidSdkVersion = 30, hl = "en", gl = "US" }), AndroidUa),
            (BuildPlayerPayload(videoId, new { clientName = "VISIONOS", clientVersion = "1.02", deviceMake = "Apple", deviceModel = "RealityDevice17,1", osName = "visionOS", osVersion = "26.5.23O471", visitorData = visitor ?? "", hl = "en", gl = "US" }), VisionOsUa)
        };
        foreach (var (body, ua) in clients)
        {
            try
            {
                using var req = new HttpRequestMessage(HttpMethod.Post, "https://www.youtube.com/youtubei/v1/player?prettyPrint=false")
                {
                    Content = new StringContent(body, Encoding.UTF8, "application/json")
                };
                req.Headers.TryAddWithoutValidation("User-Agent", ua);
                using var resp = await HttpHelper.NeutralClient.SendAsync(req, ct);
                if (!resp.IsSuccessStatusCode) continue;
                using var doc = JsonDocument.Parse(await resp.Content.ReadAsStringAsync(ct));
                if (!doc.RootElement.TryGetProperty("streamingData", out var sd) || !sd.TryGetProperty("adaptiveFormats", out var af)) continue;

                var list = new List<(string Url, string Mime, int Br, long Len, bool IsOpus)>();
                foreach (var f in af.EnumerateArray())
                {
                    var u = f.TryGetProperty("url", out var up) ? up.GetString() : null;
                    var m = f.TryGetProperty("mimeType", out var mp) ? (mp.GetString() ?? "") : "";
                    if (string.IsNullOrEmpty(u) || !m.StartsWith("audio/", StringComparison.OrdinalIgnoreCase)) continue;
                    int br = f.TryGetProperty("bitrate", out var bp) && bp.ValueKind == JsonValueKind.Number ? bp.GetInt32() : int.MaxValue;
                    long cl = 0;
                    if (f.TryGetProperty("contentLength", out var cp))
                    {
                        if (cp.ValueKind == JsonValueKind.String) long.TryParse(cp.GetString(), out cl);
                        else if (cp.ValueKind == JsonValueKind.Number) cl = cp.GetInt64();
                    }
                    list.Add((u!, m, br, cl, m.Contains("opus", StringComparison.OrdinalIgnoreCase)));
                }
                if (list.Count == 0) continue;
                // Prefer smallest Opus for fastest AudioAlign decode, else smallest AAC
                var pick = list.OrderByDescending(x => x.IsOpus ? 1 : 0).ThenBy(x => x.Br).First();
                return (pick.Url, pick.Mime.Contains("webm", StringComparison.OrdinalIgnoreCase) ? "audio/webm" : "audio/mp4", pick.Len);
            }
            catch (OperationCanceledException) { throw; }
            catch { }
        }
        return null;
    }

    private void StoreStreamCache(string key, CachedStreamEntry entry)
    {
        if (_streamCache.Count > 256) _streamCache.Clear();
        _streamCache[key] = entry;
    }

    private static DateTime ParseExpiryUtc(string url, TimeSpan fallback)
    {
        var m = Regex.Match(url, @"[?&]expire=(\d+)");
        if (m.Success && long.TryParse(m.Groups[1].Value, out var unix))
            return DateTimeOffset.FromUnixTimeSeconds(unix).UtcDateTime - TimeSpan.FromMinutes(10);
        return DateTime.UtcNow + fallback;
    }

    private static string BuildPlayerPayload(string videoId, object clientObj) =>
        JsonSerializer.Serialize(new
        {
            videoId,
            contentCheckOk = true,
            racyCheckOk = true,
            context = new { client = clientObj }
        });

    private async Task<(string Url, string MimeType, float? LoudnessDb, int Itag, string Codec, int BitrateKbps, long ContentLength)?> TryPlayerClientAsync(
        string videoId, string clientName, string bodyJson, string userAgent, string? visitorData, AudioQuality quality, CancellationToken ct)
    {
        try
        {
            using var req = new HttpRequestMessage(HttpMethod.Post, "https://www.youtube.com/youtubei/v1/player?prettyPrint=false")
            {
                Content = new StringContent(bodyJson, Encoding.UTF8, "application/json")
            };
            req.Headers.TryAddWithoutValidation("User-Agent", userAgent);
            if (!string.IsNullOrEmpty(visitorData))
                req.Headers.TryAddWithoutValidation("X-Goog-Visitor-Id", visitorData);
            using var resp = await HttpHelper.NeutralClient.SendAsync(req, ct);
            if ((int)resp.StatusCode == 429) { NoteYoutubeLimited(); return null; }
            if (!resp.IsSuccessStatusCode) return null;

            using var doc = JsonDocument.Parse(await resp.Content.ReadAsStringAsync(ct));
            var root = doc.RootElement;
            if (root.TryGetProperty("playabilityStatus", out var ps) &&
                ps.TryGetProperty("status", out var st) &&
                st.GetString() != "OK")
                return null;

            float? loudnessDb = null;
            if (root.TryGetProperty("playerConfig", out var pc) &&
                pc.TryGetProperty("audioConfig", out var ac) &&
                ac.TryGetProperty("loudnessDb", out var ld) &&
                ld.ValueKind == JsonValueKind.Number)
            {
                loudnessDb = (float)ld.GetDouble();
            }

            if (!root.TryGetProperty("streamingData", out var sd)) return null;

            var rawCandidates = new List<(string? RawUrl, string? SigCipher, string Mime, int Itag, string Codec, int Bitrate, long ContentLength, bool IsDefault, bool IsDrc, bool IsMuxed)>();
            void Collect(string arrayProp, bool allowMuxedMp4)
            {
                if (!sd.TryGetProperty(arrayProp, out var arr)) return;
                foreach (var fmt in arr.EnumerateArray())
                {
                    var u = fmt.TryGetProperty("url", out var urlProp) ? urlProp.GetString() : null;
                    var sc = fmt.TryGetProperty("signatureCipher", out var scProp) ? scProp.GetString()
                        : (fmt.TryGetProperty("cipher", out var cProp) ? cProp.GetString() : null);
                    if (string.IsNullOrEmpty(u) && string.IsNullOrEmpty(sc)) continue;

                    var mime = fmt.TryGetProperty("mimeType", out var mp) ? (mp.GetString() ?? "") : "";
                    bool isAudio = mime.StartsWith("audio/", StringComparison.OrdinalIgnoreCase);
                    bool isMuxed = !isAudio && allowMuxedMp4 && mime.StartsWith("video/mp4", StringComparison.OrdinalIgnoreCase);
                    if (!isAudio && !isMuxed) continue;

                    int itag = fmt.TryGetProperty("itag", out var ip) && ip.ValueKind == JsonValueKind.Number ? ip.GetInt32() : 0;
                    int br = fmt.TryGetProperty("bitrate", out var bp) && bp.ValueKind == JsonValueKind.Number ? bp.GetInt32() : 0;
                    long clen = 0;
                    if (fmt.TryGetProperty("contentLength", out var cp))
                    {
                        if (cp.ValueKind == JsonValueKind.String) long.TryParse(cp.GetString(), out clen);
                        else if (cp.ValueKind == JsonValueKind.Number) clen = cp.GetInt64();
                    }

                    string codec = "";
                    var cm = Regex.Match(mime, @"codecs=""([^""]+)""");
                    if (cm.Success) codec = cm.Groups[1].Value;

                    bool isDefault = true;
                    if (fmt.TryGetProperty("audioTrack", out var at))
                    {
                        if (at.TryGetProperty("audioIsDefault", out var def) && def.ValueKind == JsonValueKind.False)
                            isDefault = false;
                        if (at.TryGetProperty("isAutoDubbed", out var dub) && dub.ValueKind == JsonValueKind.True)
                            isDefault = false;
                    }

                    bool isDrc = (fmt.TryGetProperty("isDrc", out var drcProp) && drcProp.ValueKind == JsonValueKind.True)
                        || ((u ?? sc)!.Contains("drc=1", StringComparison.OrdinalIgnoreCase));

                    rawCandidates.Add((u, sc, isMuxed ? "audio/mp4" : mime, itag, codec, br, clen, isDefault, isDrc, isMuxed));
                }
            }
            Collect("adaptiveFormats", false);
            if (rawCandidates.Count == 0) Collect("formats", true);

            var defPool = rawCandidates.Where(c => c.IsDefault).ToList();
            if (defPool.Count > 0) rawCandidates = defPool;

            var nonDrc = rawCandidates.Where(c => !c.IsDrc).ToList();
            if (nonDrc.Count > 0) rawCandidates = nonDrc;

            var pureAudio = rawCandidates.Where(c => !c.IsMuxed).ToList();
            var pool = pureAudio.Count > 0 ? pureAudio : rawCandidates;
            if (pool.Count == 0) return null;

            // Allow both WebM (Opus/Vorbis via MatroskaDemuxer) & MP4 (AAC) sorted cleanly by bitrate tier
            var ordered = quality == AudioQuality.High
                ? pool.OrderByDescending(c => c.Codec.Contains("opus", StringComparison.OrdinalIgnoreCase) ? 1 : 0).ThenByDescending(c => c.Bitrate).ToList()
                : pool.Where(c => c.Bitrate <= 160000).OrderByDescending(c => c.Bitrate).Concat(pool.OrderBy(c => c.Bitrate)).ToList();

            foreach (var cand in ordered.Take(3))
            {
                string? finalUrl = await YouTubePlayerCipher.Current.ResolveStreamUrlAsync(cand.RawUrl, cand.SigCipher, ct);
                if (string.IsNullOrEmpty(finalUrl)) continue;

                // Probe middle of stream (catches 403 / past-1MB throttles)
                long probeStart = cand.ContentLength > 8192 ? cand.ContentLength / 2 : 0;
                long probeEnd = cand.ContentLength > 0 ? Math.Min(cand.ContentLength - 1, probeStart + 1023) : probeStart + 1023;
                var probeSep = finalUrl.Contains('?') ? "&" : "?";
                using var probeReq = new HttpRequestMessage(HttpMethod.Get, $"{finalUrl}{probeSep}range={probeStart}-{probeEnd}");
                probeReq.Headers.TryAddWithoutValidation("User-Agent", userAgent);
                using var probeResp = await HttpHelper.NeutralClient.SendAsync(probeReq, HttpCompletionOption.ResponseHeadersRead, ct);
                if (!probeResp.IsSuccessStatusCode)
                {
                    AppLogger.Warn("YouTube", $"Client {clientName} itag={cand.Itag} range probe {(int)probeResp.StatusCode} on {videoId}, trying next");
                    continue;
                }

                string normMime = cand.Mime.Contains("webm", StringComparison.OrdinalIgnoreCase) ? "audio/webm"
                    : cand.Mime.Contains("ogg", StringComparison.OrdinalIgnoreCase) ? "audio/ogg"
                    : "audio/mp4";
                AppLogger.Info("YouTube", $"Resolved {videoId} via {clientName}: itag={cand.Itag} {normMime} ({cand.Codec}) @ {cand.Bitrate / 1000} kbps");
                return (finalUrl, normMime, loudnessDb, cand.Itag, cand.Codec, cand.Bitrate / 1000, cand.ContentLength);
            }
            return null;
        }
        catch (OperationCanceledException) { throw; }
        catch (Exception ex)
        {
            AppLogger.Warn("YouTube", $"Client {clientName} failed for {videoId}: {ex.Message}");
            return null;
        }
    }

    public async Task<List<(long StartMs, long EndMs)>> GetSkipSegmentsMsAsync(string videoId, long durationMs, CancellationToken ct)
    {
        var segs = await GetSponsorSegmentsAsync(videoId, durationMs, ct);
        return segs.Select(s => ((long)Math.Round(s.StartSec * 1000.0), (long)Math.Round(s.EndSec * 1000.0))).ToList();
    }

    public async Task<List<Track>> GetRadioRecommendationsAsync(Track seed, CancellationToken ct)
    {
        var ytm = new YtMusicClient();
        var id = !string.IsNullOrEmpty(seed.VideoId) ? $"yt:{seed.VideoId}" : seed.Id;
        var radio = await ytm.GetCollectionRadioAsync(id, 40, ct);
        if (radio.Count > 0) return radio;
        return await ytm.SearchSongsAsync($"{seed.ArtistLine} mix", 15, ct);
    }

    public static async Task<List<SponsorSegment>> GetSponsorSegmentsAsync(string videoId, long videoDurationMs = 0, CancellationToken ct = default)
    {
        if (!AppSettings.Current.SponsorBlockEnabled || string.IsNullOrEmpty(videoId)) return [];

        EnsureSbCacheLoaded();
        List<SponsorSegment>? stored = null;
        lock (_sbLock)
        {
            if (_sbDiskCache != null && _sbDiskCache.TryGetValue(videoId, out var cached))
                stored = NormalizeSponsorSegments(cached, videoDurationMs);
        }

        try
        {
            var hash = Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(videoId))).ToLowerInvariant()[..4];
            var url = $"https://sponsor.ajay.app/api/skipSegments/{hash}?categories=[\"music_offtopic\",\"sponsor\",\"selfpromo\",\"interaction\"]";
            using var resp = await HttpHelper.Client.GetAsync(url, ct);
            if (resp.StatusCode == HttpStatusCode.NotFound) return [];
            resp.EnsureSuccessStatusCode();
            var json = await resp.Content.ReadAsStringAsync(ct);

            var raw = new List<SponsorSegment>();
            using var doc = JsonDocument.Parse(json);
            foreach (var item in doc.RootElement.EnumerateArray())
            {
                if (item.TryGetProperty("videoID", out var vid) && vid.GetString() == videoId &&
                    item.TryGetProperty("segments", out var segs))
                {
                    foreach (var s in segs.EnumerateArray())
                    {
                        var action = s.TryGetProperty("actionType", out var act) ? (act.GetString() ?? "skip") : "skip";
                        if (action != "skip") continue;
                        if (s.TryGetProperty("segment", out var pair) && pair.GetArrayLength() >= 2)
                        {
                            var cat = s.TryGetProperty("category", out var c) ? (c.GetString() ?? "sponsor") : "sponsor";
                            double vdur = s.TryGetProperty("videoDuration", out var vd) && vd.ValueKind == JsonValueKind.Number ? vd.GetDouble() : 0;
                            raw.Add(new SponsorSegment(pair[0].GetDouble(), pair[1].GetDouble(), cat, vdur));
                        }
                    }
                }
            }

            lock (_sbLock)
            {
                _sbDiskCache ??= [];
                _sbDiskCache[videoId] = raw;
                if (_sbDiskCache.Count > 500)
                {
                    var drop = _sbDiskCache.Keys.Take(_sbDiskCache.Count - 400).ToList();
                    foreach (var k in drop) _sbDiskCache.Remove(k);
                }
                SafeStorage.WriteJson(AppPaths.SponsorBlockCacheFile, _sbDiskCache);
            }
            return NormalizeSponsorSegments(raw, videoDurationMs);
        }
        catch { return stored ?? []; }
    }

    private static void EnsureSbCacheLoaded()
    {
        lock (_sbLock)
        {
            _sbDiskCache ??= SafeStorage.ReadJson<Dictionary<string, List<SponsorSegment>>>(AppPaths.SponsorBlockCacheFile);
        }
    }

    private static List<SponsorSegment> NormalizeSponsorSegments(List<SponsorSegment> raw, long videoDurationMs)
    {
        double actualSec = videoDurationMs / 1000.0;
        var filtered = raw
            .Where(s => s.EndSec > s.StartSec && s.StartSec >= 0)
            .Where(s => actualSec <= 0 || s.VideoDurationSec <= 0 || Math.Abs(s.VideoDurationSec - actualSec) <= 3.0)
            .OrderBy(s => s.StartSec)
            .ToList();

        var merged = new List<SponsorSegment>();
        foreach (var s in filtered)
        {
            if (merged.Count > 0 && s.StartSec - merged[^1].EndSec <= 0.5)
            {
                var prev = merged[^1];
                merged[^1] = prev with { EndSec = Math.Max(prev.EndSec, s.EndSec) };
            }
            else merged.Add(s);
        }
        return merged.Where(s => s.EndSec - s.StartSec >= 1.0).ToList();
    }
}

public sealed class YtMusicClient
{
    private const string BaseUrl = "https://music.youtube.com/youtubei/v1";

    private const string ParamsSongs = "EgWKAQIIAWoMEA4QChADEAQQCRAF";
    private const string ParamsAlbums = "EgWKAQIYAWoMEA4QChADEAQQCRAF";
    private const string ParamsArtists = "EgWKAQIgAWoMEA4QChADEAQQCRAF";
    private const string ParamsFeaturedPlaylists = "EgeKAQQoADgBagwQDhAKEAMQBBAJEAU%3D";
    private const string ParamsCommunityPlaylists = "EgeKAQQoAEABagwQDhAKEAMQBBAJEAU%3D";
    private const string ParamsVideos = "EgWKAQIQAWoKEAkQChAFEAMQBA%3D%3D";

    public async Task<List<OfficialVideoCandidate>> SearchOfficialVideosAsync(Track track, CancellationToken ct = default)
    {
        var raw = new List<OfficialVideoCandidate>();
        var artist0 = track.Artists.FirstOrDefault()?.Name ?? "";
        var coreTitle = OfficialVideoCache.CoreTitle(track.Name);
        var query = $"{artist0} {coreTitle}".Trim();
        if (string.IsNullOrWhiteSpace(query)) return raw;

        try
        {
            var body = $$"""{"context":{{BuildContextJson()}},"query":{{JsonSerializer.Serialize(query)}},"params":"{{ParamsVideos}}"}""";
            using var doc = await PostAsync("search", body, ct);
            if (doc != null)
            {
                var rows = new List<JsonElement>();
                FindObjectsByKey(doc.RootElement, "musicResponsiveListItemRenderer", rows);
                foreach (var row in rows)
                {
                    var vid = ExtractVideoId(row) ?? "";
                    if (string.IsNullOrEmpty(vid) || raw.Any(x => x.VideoId == vid)) continue;

                    var mvType = ExtractPathString(row, "overlay", "musicItemThumbnailOverlayRenderer", "content", "musicPlayButtonRenderer", "playNavigationEndpoint", "watchEndpoint", "watchEndpointMusicSupportedConfigs", "watchEndpointMusicConfig", "musicVideoType")
                        ?? "";
                    if (string.IsNullOrEmpty(mvType))
                    {
                        var types = new List<JsonElement>();
                        FindObjectsByKey(row, "musicVideoType", types);
                        mvType = types.FirstOrDefault().GetString() ?? "";
                    }

                    var parsed = ParseListTrack(row);
                    if (parsed == null) continue;
                    var channel = parsed.Artists.FirstOrDefault()?.Name ?? "";
                    var thumb = MediaImage.Pick(parsed.Album.Images, 400)?.Url ?? $"https://i.ytimg.com/vi/{vid}/hqdefault.jpg";
                    raw.Add(new OfficialVideoCandidate(
                        vid,
                        parsed.Name,
                        channel,
                        thumb,
                        parsed.DurationMs / 1000,
                        mvType == "MUSIC_VIDEO_TYPE_OMV",
                        mvType == "MUSIC_VIDEO_TYPE_UGC",
                        0));
                }
            }
        }
        catch (OperationCanceledException) { throw; }
        catch { }

        var ranked = OfficialVideoCache.RankOfficialVideos(track, raw);
        if (ranked.Count > 0) return ranked;

        // Fallback plain YouTube search if YTM returned no valid MV candidates
        try
        {
            var yt = new YoutubeClient(HttpHelper.Client);
            var fb = new List<OfficialVideoCandidate>();
            await foreach (var v in yt.Search.GetVideosAsync($"{artist0} - {coreTitle} official video", ct))
            {
                fb.Add(new OfficialVideoCandidate(
                    v.Id.Value,
                    v.Title,
                    v.Author.ChannelTitle,
                    v.Thumbnails.OrderByDescending(t => t.Resolution.Width).FirstOrDefault()?.Url ?? "",
                    (int)(v.Duration?.TotalSeconds ?? 0),
                    false,
                    false,
                    0));
                if (fb.Count >= 15) break;
            }
            return OfficialVideoCache.RankOfficialVideos(track, fb);
        }
        catch { return []; }
    }

    private static readonly ConcurrentDictionary<string, (DateTime Expires, Album Value)> _albumMem = new();
    private static readonly ConcurrentDictionary<string, (DateTime Expires, ArtistPageData Value)> _artistMem = new();
    private static readonly ConcurrentDictionary<string, (DateTime Expires, Playlist Value)> _playlistMem = new();
    private static readonly ConcurrentDictionary<string, (DateTime Expires, (List<Track> Songs, List<CardItem> Albums, List<CardItem> Artists, List<CardItem> Playlists, Dictionary<string, string> Continuations) Value)> _searchMem = new();
    private static readonly ConcurrentDictionary<string, (DateTime Expires, List<MoodTile> Value)> _moodMem = new();

    public static void ClearCaches()
    {
        _albumMem.Clear();
        _artistMem.Clear();
        _playlistMem.Clear();
        _searchMem.Clear();
        _moodMem.Clear();
        try
        {
            if (Directory.Exists(AppPaths.YtMusicCacheDir))
                foreach (var f in Directory.GetFiles(AppPaths.YtMusicCacheDir, "*.json"))
                    try { File.Delete(f); } catch { }
        }
        catch { }
    }

    private static string BuildContextJson(string lang = "en") =>
        JsonSerializer.Serialize(new
        {
            client = new
            {
                clientName = "WEB_REMIX",
                clientVersion = "1.20250101.01.00",
                hl = lang,
                gl = string.IsNullOrEmpty(AppSettings.Current.Region) ? "US" : AppSettings.Current.Region
            }
        });

    private async Task<JsonDocument?> PostAsync(string endpoint, string payloadJson, CancellationToken ct, string? query = null)
    {
        try
        {
            var url = string.IsNullOrEmpty(query)
                ? $"{BaseUrl}/{endpoint}?prettyPrint=false"
                : $"{BaseUrl}/{endpoint}?prettyPrint=false&{query}";
            using var req = new HttpRequestMessage(HttpMethod.Post, url)
            {
                Content = new StringContent(payloadJson, Encoding.UTF8, "application/json")
            };
            req.Headers.Add("Origin", "https://music.youtube.com");
            req.Headers.Add("Referer", "https://music.youtube.com/");
            using var resp = await HttpHelper.Client.SendAsync(req, ct);
            if (!resp.IsSuccessStatusCode) return null;
            return JsonDocument.Parse(await resp.Content.ReadAsStringAsync(ct));
        }
        catch (OperationCanceledException) { throw; }
        catch (Exception ex)
        {
            AppLogger.Warn("YtMusic", $"InnerTube {endpoint} failed: {ex.Message}");
            return null;
        }
    }

    private static string DiskKey(string key) =>
        Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(key))).ToLowerInvariant()[..16];

    private static T? TryReadDisk<T>(string key, TimeSpan ttl) where T : class
    {
        try
        {
            var path = Path.Combine(AppPaths.YtMusicCacheDir, DiskKey(key) + ".json");
            if (!File.Exists(path)) return null;
            if (DateTime.UtcNow - File.GetLastWriteTimeUtc(path) > ttl) return null;
            return JsonSerializer.Deserialize<T>(File.ReadAllText(path));
        }
        catch { return null; }
    }

    private static void WriteDisk<T>(string key, T obj) where T : class
    {
        try
        {
            Directory.CreateDirectory(AppPaths.YtMusicCacheDir);
            var path = Path.Combine(AppPaths.YtMusicCacheDir, DiskKey(key) + ".json");
            File.WriteAllText(path, JsonSerializer.Serialize(obj));
            var files = new DirectoryInfo(AppPaths.YtMusicCacheDir).GetFiles("*.json");
            if (files.Length > 150)
            {
                foreach (var old in files.OrderBy(f => f.LastWriteTimeUtc).Take(files.Length - 120))
                    try { old.Delete(); } catch { }
            }
        }
        catch { }
    }

    private static string? FindContinuationToken(JsonElement root)
    {
        var nodes = new List<JsonElement>();
        FindObjectsByKey(root, "nextContinuationData", nodes);
        foreach (var n in nodes)
            if (n.TryGetProperty("continuation", out var cp) && cp.ValueKind == JsonValueKind.String)
                return cp.GetString();

        var eps = new List<JsonElement>();
        FindObjectsByKey(root, "continuationCommand", eps);
        foreach (var n in eps)
            if (n.TryGetProperty("token", out var tp) && tp.ValueKind == JsonValueKind.String)
                return tp.GetString();
        return null;
    }

    private static string BuildContinuationQuery(string token) =>
        $"ctoken={token}&continuation={token}&type=next";

    public async Task<List<Shelf>> GetHomeShelvesAsync(CancellationToken ct = default)
    {
        var lang = string.IsNullOrEmpty(I18n.CurrentLanguage) ? "en" : I18n.CurrentLanguage;
        var ctxJson = BuildContextJson(lang);

        async Task<List<Shelf>> LoadFeedAsync()
        {
            var list = new List<Shelf>();
            var doc = await PostAsync("browse", $$"""{"context":{{ctxJson}},"browseId":"FEmusic_home"}""", ct);
            for (int page = 0; page < 3 && doc != null; page++)
            {
                list.AddRange(ParseShelves(doc.RootElement, "YOUTUBE MUSIC"));
                var cont = FindContinuationToken(doc.RootElement);
                doc.Dispose();
                if (string.IsNullOrEmpty(cont) || page == 2) break;
                doc = await PostAsync("browse", $$"""{"context":{{ctxJson}}}""", ct, BuildContinuationQuery(cont));
            }
            return list;
        }

        async Task<List<Shelf>> LoadBrowseShelvesAsync(string browseId, string label)
        {
            using var doc = await PostAsync("browse", $$"""{"context":{{ctxJson}},"browseId":{{JsonSerializer.Serialize(browseId)}}}""", ct);
            return doc != null ? ParseShelves(doc.RootElement, label) : [];
        }

        var feedTask = LoadFeedAsync();
        var exploreTask = LoadBrowseShelvesAsync("FEmusic_explore", "EXPLORE");
        var chartsTask = LoadBrowseShelvesAsync("FEmusic_charts", "CHARTS");
        await Task.WhenAll(feedTask, exploreTask, chartsTask);

        var outList = new List<Shelf>();
        var seenTitles = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (var part in new[] { feedTask.Result, exploreTask.Result, chartsTask.Result })
        {
            foreach (var sh in part)
                if (seenTitles.Add(sh.Title)) outList.Add(sh);
        }
        return outList;
    }

    private static List<Shelf> ParseShelves(JsonElement root, string fallbackLabel)
    {
        var shelves = new List<Shelf>();
        var shelfNodes = new List<JsonElement>();
        FindObjectsByKey(root, "musicCarouselShelfRenderer", shelfNodes);
        foreach (var node in shelfNodes)
        {
            var title = ExtractRunsText(node, "header", "musicCarouselShelfBasicHeaderRenderer", "title") ?? "Recommended";
            var label = ExtractRunsText(node, "header", "musicCarouselShelfBasicHeaderRenderer", "strapline") ?? fallbackLabel;
            var shelf = new Shelf { Id = title.ToLowerInvariant().Replace(' ', '_'), Title = title, Label = label.ToUpperInvariant() };

            if (node.TryGetProperty("contents", out var contents) && contents.ValueKind == JsonValueKind.Array)
            {
                foreach (var item in contents.EnumerateArray())
                {
                    var card = ParseCarouselItem(item);
                    if (card != null) shelf.Items.Add(card);
                }
            }
            if (shelf.Items.Count > 0) shelves.Add(shelf);
        }
        return shelves;
    }

    public async Task<List<MoodTile>> GetMoodsAsync(CancellationToken ct = default)
    {
        var lang = string.IsNullOrEmpty(I18n.CurrentLanguage) ? "en" : I18n.CurrentLanguage;
        if (_moodMem.TryGetValue(lang, out var m) && m.Expires > DateTime.UtcNow) return m.Value;
        var disk = TryReadDisk<List<MoodTile>>("moods|" + lang, TimeSpan.FromDays(1));
        if (disk is { Count: > 0 })
        {
            _moodMem[lang] = (DateTime.UtcNow.AddHours(6), disk);
            return disk;
        }

        var body = $$"""{"context":{{BuildContextJson(lang)}},"browseId":"FEmusic_moods_and_genres"}""";
        using var doc = await PostAsync("browse", body, ct);
        var tiles = new List<MoodTile>();
        if (doc != null)
        {
            var btns = new List<JsonElement>();
            FindObjectsByKey(doc.RootElement, "musicNavigationButtonRenderer", btns);
            foreach (var btn in btns)
            {
                var title = ExtractRunsText(btn, "buttonText") ?? "";
                var param = ExtractPathString(btn, "clickCommand", "browseEndpoint", "params") ?? "";
                long stripe = 0;
                if (btn.TryGetProperty("solid", out var solid) && solid.TryGetProperty("leftStripeColor", out var lsc) && lsc.ValueKind == JsonValueKind.Number)
                    stripe = lsc.GetInt64();
                var hex = stripe != 0 ? $"#{(stripe >> 16) & 0xFF:X2}{(stripe >> 8) & 0xFF:X2}{stripe & 0xFF:X2}" : "#343440";
                if (!string.IsNullOrEmpty(title) && !string.IsNullOrEmpty(param))
                    tiles.Add(new MoodTile { Title = title, Params = param, AccentHex = hex });
            }
        }
        if (tiles.Count > 0)
        {
            _moodMem[lang] = (DateTime.UtcNow.AddHours(6), tiles);
            WriteDisk("moods|" + lang, tiles);
        }
        return tiles;
    }

    public async Task<List<Shelf>> GetMoodShelvesAsync(string categoryParams, CancellationToken ct = default)
    {
        var lang = string.IsNullOrEmpty(I18n.CurrentLanguage) ? "en" : I18n.CurrentLanguage;
        var body = $$"""{"context":{{BuildContextJson(lang)}},"browseId":"FEmusic_moods_and_genres_category","params":{{JsonSerializer.Serialize(categoryParams)}}}""";
        using var doc = await PostAsync("browse", body, ct);
        return doc != null ? ParseShelves(doc.RootElement, "MOOD & GENRE") : [];
    }

    public async Task<List<Track>> SearchSongsAsync(string query, int limit = 25, CancellationToken ct = default)
    {
        var tracks = new List<Track>();
        var qEsc = JsonSerializer.Serialize(query);
        var body = $$"""{"context":{{BuildContextJson()}},"query":{{qEsc}},"params":"{{ParamsSongs}}"}""";
        using var doc = await PostAsync("search", body, ct);
        if (doc == null) return tracks;

        var items = new List<JsonElement>();
        FindObjectsByKey(doc.RootElement, "musicResponsiveListItemRenderer", items);
        foreach (var item in items)
        {
            var t = ParseListTrack(item);
            if (t != null) tracks.Add(t);
            if (tracks.Count >= limit) break;
        }
        return tracks;
    }

    public async Task<(List<Track> Songs, List<CardItem> Albums, List<CardItem> Artists, List<CardItem> Playlists)> SearchAllAsync(
        string query, CancellationToken ct = default)
    {
        var full = await SearchAllWithContinuationsAsync(query, ct);
        return (full.Songs, full.Albums, full.Artists, full.Playlists);
    }

    public async Task<(List<Track> Songs, List<CardItem> Albums, List<CardItem> Artists, List<CardItem> Playlists, Dictionary<string, string> Continuations)> SearchAllWithContinuationsAsync(
        string query, CancellationToken ct = default)
    {
        if (_searchMem.TryGetValue(query, out var hit) && hit.Expires > DateTime.UtcNow)
            return hit.Value;

        var qEsc = JsonSerializer.Serialize(query);
        var overviewTask = PostAsync("search", $$"""{"context":{{BuildContextJson()}},"query":{{qEsc}}}""", ct);
        var songsTask = SearchKindPagedAsync(query, "songs", null, ct);
        var albumsTask = SearchKindPagedAsync(query, "albums", null, ct);
        var artistsTask = SearchKindPagedAsync(query, "artists", null, ct);
        var playlistsTask = SearchKindPagedAsync(query, "playlists", null, ct);

        await Task.WhenAll(overviewTask, songsTask, albumsTask, artistsTask, playlistsTask);

        var songs = new List<Track>(songsTask.Result.Songs);
        var albums = new List<CardItem>(albumsTask.Result.Cards);
        var artists = new List<CardItem>(artistsTask.Result.Cards);
        var playlists = new List<CardItem>(playlistsTask.Result.Cards);
        var conts = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase)
        {
            ["songs"] = songsTask.Result.Continuation,
            ["albums"] = albumsTask.Result.Continuation,
            ["artists"] = artistsTask.Result.Continuation,
            ["playlists"] = playlistsTask.Result.Continuation
        };

        using var ovDoc = overviewTask.Result;
        if (ovDoc != null)
        {
            var items = new List<JsonElement>();
            FindObjectsByKey(ovDoc.RootElement, "musicResponsiveListItemRenderer", items);
            foreach (var item in items)
            {
                var nav = ExtractNavBrowseId(item);
                var vid = ExtractVideoId(item);
                if (!string.IsNullOrEmpty(vid))
                {
                    var t = ParseListTrack(item);
                    if (t != null && songs.All(s => s.Id != t.Id)) songs.Add(t);
                }
                else if (!string.IsNullOrEmpty(nav))
                {
                    var card = ParseListCard(item, nav);
                    if (card != null)
                    {
                        if (card.Kind == CardKind.Album && albums.All(a => a.Id != card.Id)) albums.Add(card);
                        else if (card.Kind == CardKind.Artist && artists.All(a => a.Id != card.Id)) artists.Add(card);
                        else if (card.Kind == CardKind.Playlist && playlists.All(p => p.Id != card.Id)) playlists.Add(card);
                    }
                }
            }
        }

        var combined = (songs, albums, artists, playlists, conts);
        if (songs.Count + albums.Count + artists.Count + playlists.Count > 0)
            _searchMem[query] = (DateTime.UtcNow.AddMinutes(10), combined);
        return combined;
    }

    public async Task<(List<Track> Songs, List<CardItem> Cards, string Continuation)> SearchKindPagedAsync(
        string query, string kind, string? continuation = null, CancellationToken ct = default)
    {
        var songs = new List<Track>();
        var cards = new List<CardItem>();
        JsonDocument? doc;

        if (!string.IsNullOrEmpty(continuation))
        {
            doc = await PostAsync("search", $$"""{"context":{{BuildContextJson()}}}""", ct, BuildContinuationQuery(continuation));
        }
        else
        {
            var param = kind switch
            {
                "songs" => ParamsSongs,
                "albums" => ParamsAlbums,
                "artists" => ParamsArtists,
                "playlists" => ParamsFeaturedPlaylists,
                "community_playlists" => ParamsCommunityPlaylists,
                _ => ""
            };
            var qEsc = JsonSerializer.Serialize(query);
            var body = string.IsNullOrEmpty(param)
                ? $$"""{"context":{{BuildContextJson()}},"query":{{qEsc}}}"""
                : $$"""{"context":{{BuildContextJson()}},"query":{{qEsc}},"params":"{{param}}"}""";
            doc = await PostAsync("search", body, ct);
        }

        if (doc == null) return (songs, cards, "");
        using (doc)
        {
            var next = FindContinuationToken(doc.RootElement) ?? "";
            var items = new List<JsonElement>();
            FindObjectsByKey(doc.RootElement, "musicResponsiveListItemRenderer", items);
            foreach (var item in items)
            {
                if (kind == "songs")
                {
                    var t = ParseListTrack(item);
                    if (t != null) songs.Add(t);
                }
                else
                {
                    var nav = ExtractNavBrowseId(item);
                    if (!string.IsNullOrEmpty(nav))
                    {
                        var card = ParseListCard(item, nav);
                        if (card != null) cards.Add(card);
                    }
                }
            }
            return (songs, cards, next);
        }
    }

    public async Task<Playlist?> GetPlaylistAsync(string playlistOrBrowseId, CancellationToken ct = default)
    {
        var raw = playlistOrBrowseId.StartsWith("ytm:playlist:", StringComparison.Ordinal) ? playlistOrBrowseId["ytm:playlist:".Length..] : playlistOrBrowseId;
        var canonical = $"ytm:playlist:{raw}";
        if (_playlistMem.TryGetValue(canonical, out var mem) && mem.Expires > DateTime.UtcNow)
            return mem.Value;

        var disk = TryReadDisk<Playlist>("pl|" + raw, TimeSpan.FromHours(6));
        if (disk != null)
        {
            _playlistMem[canonical] = (DateTime.UtcNow.AddMinutes(15), disk);
            return disk;
        }

        var browseId = (raw.StartsWith("VL", StringComparison.Ordinal) || raw.StartsWith("MPRE", StringComparison.Ordinal) || raw.StartsWith("MPSP", StringComparison.Ordinal)) ? raw : "VL" + raw;
        var body = $$"""{"context":{{BuildContextJson()}},"browseId":{{JsonSerializer.Serialize(browseId)}}}""";
        using var doc = await PostAsync("browse", body, ct);
        if (doc == null) return null;

        var pl = new Playlist { Id = canonical, Name = "Playlist" };
        var headers = new List<JsonElement>();
        FindObjectsByKey(doc.RootElement, "musicResponsiveHeaderRenderer", headers);
        if (headers.Count == 0) FindObjectsByKey(doc.RootElement, "musicDetailHeaderRenderer", headers);
        if (headers.Count > 0)
        {
            var h = headers[0];
            pl.Name = ExtractRunsText(h, "title") ?? "Playlist";
            pl.Description = ExtractRunsText(h, "description") ?? "";
            pl.OwnerName = ExtractRunsText(h, "straplineTextOne") ?? ExtractRunsText(h, "subtitle") ?? "YouTube Music";
            pl.Images = ExtractThumbnails(h);
        }

        var rows = new List<JsonElement>();
        FindObjectsByKey(doc.RootElement, "musicResponsiveListItemRenderer", rows);
        int num = 1;
        foreach (var row in rows)
        {
            var t = ParseListTrack(row);
            if (t != null)
            {
                t.TrackNumber = num++;
                pl.Tracks.Add(t);
            }
        }
        pl.ContinuationToken = FindContinuationToken(doc.RootElement) ?? "";
        pl.TotalTracks = pl.Tracks.Count;
        if (pl.Images.Count == 0 && pl.Tracks.Count > 0)
            pl.Images = pl.Tracks[0].Album.Images;

        if (pl.Tracks.Count > 0)
        {
            _playlistMem[canonical] = (DateTime.UtcNow.AddMinutes(15), pl);
            WriteDisk("pl|" + raw, pl);
        }
        return pl;
    }

    public async Task<Playlist?> GetPlaylistMoreAsync(Playlist previous, CancellationToken ct = default)
    {
        if (string.IsNullOrEmpty(previous.ContinuationToken)) return null;
        using var doc = await PostAsync("browse", $$"""{"context":{{BuildContextJson()}}}""", ct, BuildContinuationQuery(previous.ContinuationToken));
        if (doc == null) return null;

        var rows = new List<JsonElement>();
        FindObjectsByKey(doc.RootElement, "musicResponsiveListItemRenderer", rows);
        int num = previous.Tracks.Count + 1;
        var added = new List<Track>();
        foreach (var row in rows)
        {
            var t = ParseListTrack(row);
            if (t != null && previous.Tracks.All(x => x.Id != t.Id))
            {
                t.TrackNumber = num++;
                previous.Tracks.Add(t);
                added.Add(t);
            }
        }
        previous.ContinuationToken = FindContinuationToken(doc.RootElement) ?? "";
        previous.TotalTracks = previous.Tracks.Count;
        return previous;
    }

    public async Task<Album?> GetAlbumAsync(string browseId, CancellationToken ct = default)
    {
        var id = browseId.StartsWith("ytm:album:", StringComparison.Ordinal) ? browseId["ytm:album:".Length..] : browseId;
        if (_albumMem.TryGetValue(id, out var mem) && mem.Expires > DateTime.UtcNow)
            return mem.Value;

        var disk = TryReadDisk<Album>("alb|" + id, TimeSpan.FromDays(7));
        if (disk != null)
        {
            _albumMem[id] = (DateTime.UtcNow.AddMinutes(30), disk);
            return disk;
        }

        var body = $$"""{"context":{{BuildContextJson()}},"browseId":{{JsonSerializer.Serialize(id)}}}""";
        using var doc = await PostAsync("browse", body, ct);
        if (doc == null) return null;

        var album = new Album { Id = $"ytm:album:{id}", Name = "Album" };
        var headers = new List<JsonElement>();
        FindObjectsByKey(doc.RootElement, "musicResponsiveHeaderRenderer", headers);
        if (headers.Count == 0) FindObjectsByKey(doc.RootElement, "musicDetailHeaderRenderer", headers);
        if (headers.Count > 0)
        {
            var h = headers[0];
            album.Name = ExtractRunsText(h, "title") ?? "Album";
            album.Images = ExtractThumbnails(h);
            album.FirstReleaseDate = ExtractRunsText(h, "subtitle") ?? "";
            var strap = ExtractRunsText(h, "straplineTextOne") ?? "";
            if (!string.IsNullOrEmpty(strap))
                album.Artists.Add(new ArtistRef { Name = strap });

            // Extract album release audio playlistId if present
            var watchPid = new List<JsonElement>();
            FindObjectsByKey(h, "playlistId", watchPid);
            if (watchPid.Count > 0 && watchPid[0].ValueKind == JsonValueKind.String)
                album.ReleaseId = watchPid[0].GetString() ?? "";
        }

        var rows = new List<JsonElement>();
        FindObjectsByKey(doc.RootElement, "musicResponsiveListItemRenderer", rows);
        int num = 1;
        foreach (var row in rows)
        {
            var t = ParseListTrack(row);
            if (t != null)
            {
                t.TrackNumber = num++;
                if (t.Album.Images.Count == 0) t.Album.Images = album.Images;
                if (string.IsNullOrEmpty(t.Album.Name)) t.Album.Name = album.Name;
                if (t.Artists.Count == 0 && album.Artists.Count > 0) t.Artists = album.Artists;
                album.Tracks.Add(t);
            }
        }
        album.TotalTracks = album.Tracks.Count;

        if (album.Tracks.Count > 0)
        {
            _albumMem[id] = (DateTime.UtcNow.AddMinutes(30), album);
            WriteDisk("alb|" + id, album);
        }
        return album;
    }

    public async Task<ArtistPageData?> GetArtistAsync(string channelId, CancellationToken ct = default)
    {
        var id = channelId.StartsWith("ytm:artist:", StringComparison.Ordinal) ? channelId["ytm:artist:".Length..] : channelId;
        if (_artistMem.TryGetValue(id, out var mem) && mem.Expires > DateTime.UtcNow)
            return mem.Value;

        var disk = TryReadDisk<ArtistPageData>("art|" + id, TimeSpan.FromDays(1));
        if (disk != null)
        {
            _artistMem[id] = (DateTime.UtcNow.AddMinutes(15), disk);
            return disk;
        }

        var body = $$"""{"context":{{BuildContextJson()}},"browseId":{{JsonSerializer.Serialize(id)}}}""";
        using var doc = await PostAsync("browse", body, ct);
        if (doc == null) return null;

        var page = new ArtistPageData();
        var headers = new List<JsonElement>();
        FindObjectsByKey(doc.RootElement, "musicImmersiveHeaderRenderer", headers);
        if (headers.Count == 0) FindObjectsByKey(doc.RootElement, "musicVisualHeaderRenderer", headers);
        if (headers.Count > 0)
        {
            var h = headers[0];
            page.Artist.Id = $"ytm:artist:{id}";
            page.Artist.Name = ExtractRunsText(h, "title") ?? "Artist";
            page.Artist.Bio = ExtractRunsText(h, "description") ?? "";
            page.Subscribers = ExtractRunsText(h, "monthlyListenerCount")
                ?? ExtractRunsText(h, "subscriptionButton", "subscribeButtonRenderer", "longSubscriberCountText")
                ?? "";
            page.Artist.Images = ExtractThumbnails(h);
            page.RadioPlaylistId = ExtractPathString(h, "startRadioButton", "buttonRenderer", "navigationEndpoint", "watchEndpoint", "playlistId") ?? "";
            page.RadioVideoId = ExtractPathString(h, "startRadioButton", "buttonRenderer", "navigationEndpoint", "watchEndpoint", "videoId") ?? "";
        }

        // Top songs section + full songsPlaylistId
        var shelves = new List<JsonElement>();
        FindObjectsByKey(doc.RootElement, "musicShelfRenderer", shelves);
        foreach (var sh in shelves)
        {
            var plBrowse = ExtractPathString(sh, "title", "runs", "navigationEndpoint", "browseEndpoint", "browseId")
                ?? ExtractPathString(sh, "bottomEndpoint", "browseEndpoint", "browseId");
            if (!string.IsNullOrEmpty(plBrowse) && plBrowse.StartsWith("VL", StringComparison.Ordinal))
                page.SongsPlaylistId = plBrowse[2..];
            else if (!string.IsNullOrEmpty(plBrowse) && plBrowse.StartsWith("OLAK", StringComparison.Ordinal))
                page.SongsPlaylistId = plBrowse;
        }

        var rows = new List<JsonElement>();
        FindObjectsByKey(doc.RootElement, "musicResponsiveListItemRenderer", rows);
        foreach (var r in rows)
        {
            var t = ParseListTrack(r);
            if (t != null) page.TopTracks.Add(t);
        }

        if (!string.IsNullOrEmpty(page.SongsPlaylistId))
        {
            try
            {
                var fullSongs = await GetPlaylistAsync(page.SongsPlaylistId, ct);
                if (fullSongs != null && fullSongs.Tracks.Count >= page.TopTracks.Count)
                {
                    page.TopTracks = fullSongs.Tracks.Take(20).ToList();
                    foreach (var t in page.TopTracks)
                        if (t.Artists.Count == 0) t.Artists = [new ArtistRef { Id = page.Artist.Id, Name = page.Artist.Name }];
                }
            }
            catch { }
        }

        var carousels = new List<JsonElement>();
        FindObjectsByKey(doc.RootElement, "musicCarouselShelfRenderer", carousels);
        foreach (var car in carousels)
        {
            var shelfTitle = ExtractRunsText(car, "header", "musicCarouselShelfBasicHeaderRenderer", "title") ?? "";
            var moreBrowse = ExtractPathString(car, "header", "musicCarouselShelfBasicHeaderRenderer", "moreContentButton", "buttonRenderer", "navigationEndpoint", "browseEndpoint", "browseId") ?? "";
            var moreParams = ExtractPathString(car, "header", "musicCarouselShelfBasicHeaderRenderer", "moreContentButton", "buttonRenderer", "navigationEndpoint", "browseEndpoint", "params") ?? "";

            bool isSingles = shelfTitle.Contains("Single", StringComparison.OrdinalIgnoreCase);
            bool isAppearsOn = shelfTitle.Contains("Appears", StringComparison.OrdinalIgnoreCase);
            if (shelfTitle.Contains("Album", StringComparison.OrdinalIgnoreCase) && !string.IsNullOrEmpty(moreBrowse))
            {
                page.AlbumsBrowseId = moreBrowse;
                page.AlbumsBrowseParams = moreParams;
            }
            else if (isSingles && !string.IsNullOrEmpty(moreBrowse))
            {
                page.SinglesBrowseId = moreBrowse;
                page.SinglesBrowseParams = moreParams;
            }

            if (!car.TryGetProperty("contents", out var contents)) continue;
            foreach (var c in contents.EnumerateArray())
            {
                var card = ParseCarouselItem(c);
                if (card == null) continue;
                if (card.Kind == CardKind.Album)
                {
                    var alb = new Album
                    {
                        Id = card.Id,
                        Name = card.Title,
                        FirstReleaseDate = card.Subtitle,
                        Images = card.Images,
                        Artists = [new ArtistRef { Id = page.Artist.Id, Name = page.Artist.Name }]
                    };
                    if (isAppearsOn) page.AppearsOn.Add(alb);
                    else if (isSingles) page.Singles.Add(alb);
                    else page.Albums.Add(alb);
                }
                else if (card.Kind == CardKind.Artist)
                {
                    page.Similar.Add(new Artist { Id = card.Id, Name = card.Title, Images = card.Images });
                }
                else if (card.Kind == CardKind.Playlist)
                {
                    page.FeaturedPlaylists.Add(card);
                }
            }
        }

        if (!string.IsNullOrEmpty(page.Artist.Name))
        {
            _artistMem[id] = (DateTime.UtcNow.AddMinutes(15), page);
            WriteDisk("art|" + id, page);
        }
        return page;
    }

    public async Task<List<Album>> GetArtistReleasesAsync(string browseId, string browseParams, string artistName, string artistId, CancellationToken ct = default)
    {
        if (string.IsNullOrEmpty(browseId)) return [];
        var body = string.IsNullOrEmpty(browseParams)
            ? $$"""{"context":{{BuildContextJson()}},"browseId":{{JsonSerializer.Serialize(browseId)}}}"""
            : $$"""{"context":{{BuildContextJson()}},"browseId":{{JsonSerializer.Serialize(browseId)}},"params":{{JsonSerializer.Serialize(browseParams)}}}""";
        using var doc = await PostAsync("browse", body, ct);
        if (doc == null) return [];

        var list = new List<Album>();
        var items = new List<JsonElement>();
        FindObjectsByKey(doc.RootElement, "musicTwoRowItemRenderer", items);
        foreach (var two in items)
        {
            var title = ExtractRunsText(two, "title") ?? "";
            var sub = ExtractRunsText(two, "subtitle") ?? "";
            var bid = ExtractPathString(two, "navigationEndpoint", "browseEndpoint", "browseId") ?? "";
            if (!string.IsNullOrEmpty(bid))
            {
                list.Add(new Album
                {
                    Id = "ytm:album:" + bid,
                    Name = title,
                    FirstReleaseDate = sub,
                    Images = ExtractThumbnails(two),
                    Artists = [new ArtistRef { Id = artistId, Name = artistName }]
                });
            }
        }
        return list;
    }

    public async Task<List<Track>> GetCollectionRadioAsync(string seedId, int maxTracks = 60, CancellationToken ct = default)
    {
        if (seedId.StartsWith("yt:", StringComparison.Ordinal))
            return await WatchQueueAsync(seedId[3..], "RDAMVM" + seedId[3..], maxTracks, ct);

        if (seedId.StartsWith("ytm:album:", StringComparison.Ordinal) || seedId.StartsWith("MPRE", StringComparison.Ordinal))
        {
            var alb = await GetAlbumAsync(seedId, ct);
            if (alb != null && !string.IsNullOrEmpty(alb.ReleaseId))
            {
                var t = await WatchQueueAsync("", "RDAMPL" + alb.ReleaseId, maxTracks, ct);
                if (t.Count > 0) return t;
            }
            var firstVid = alb?.Tracks.FirstOrDefault()?.VideoId;
            if (!string.IsNullOrEmpty(firstVid)) return await WatchQueueAsync(firstVid, "RDAMVM" + firstVid, maxTracks, ct);
        }

        if (seedId.StartsWith("ytm:artist:", StringComparison.Ordinal) || seedId.StartsWith("UC", StringComparison.Ordinal))
        {
            var ar = await GetArtistAsync(seedId, ct);
            if (ar != null && !string.IsNullOrEmpty(ar.RadioPlaylistId))
            {
                var t = await WatchQueueAsync(ar.RadioVideoId, ar.RadioPlaylistId, maxTracks, ct);
                if (t.Count > 0) return t;
            }
            var firstVid = ar?.TopTracks.FirstOrDefault()?.VideoId;
            if (!string.IsNullOrEmpty(firstVid)) return await WatchQueueAsync(firstVid, "RDAMVM" + firstVid, maxTracks, ct);
        }

        if (seedId.StartsWith("ytm:playlist:", StringComparison.Ordinal))
        {
            var raw = seedId["ytm:playlist:".Length..].TrimStart('V', 'L');
            var t = await WatchQueueAsync("", "RDAMPL" + raw, maxTracks, ct);
            if (t.Count > 0) return t;
            var pl = await GetPlaylistAsync(seedId, ct);
            var firstVid = pl?.Tracks.FirstOrDefault()?.VideoId;
            if (!string.IsNullOrEmpty(firstVid)) return await WatchQueueAsync(firstVid, "RDAMVM" + firstVid, maxTracks, ct);
        }

        return [];
    }

    public Task<List<Track>> GetWatchRadioAsync(string videoId, CancellationToken ct = default) =>
        WatchQueueAsync(videoId, "RDAMVM" + videoId, 50, ct);

    private async Task<List<Track>> WatchQueueAsync(string videoId, string playlistId, int maxTracks, CancellationToken ct)
    {
        var tracks = new List<Track>();
        var seen = new HashSet<string>(StringComparer.Ordinal);
        var vidPart = string.IsNullOrEmpty(videoId) ? "" : $$""" "videoId":{{JsonSerializer.Serialize(videoId)}},""";
        var body = $$"""{"context":{{BuildContextJson()}},{{vidPart}}"playlistId":{{JsonSerializer.Serialize(playlistId)}},"enablePersistentPlaylistPanel":true,"isAudioOnly":true,"tunerSettingValue":"AUTOMIX_SETTING_NORMAL"}""";

        var doc = await PostAsync("next", body, ct);
        for (int page = 0; page < 4 && doc != null && tracks.Count < maxTracks; page++)
        {
            var items = new List<JsonElement>();
            FindObjectsByKey(doc.RootElement, "playlistPanelVideoRenderer", items);
            foreach (var item in items)
            {
                var vid = item.TryGetProperty("videoId", out var vp) ? vp.GetString() : null;
                if (string.IsNullOrEmpty(vid) || vid == videoId || !seen.Add(vid)) continue;
                var title = ExtractRunsText(item, "title") ?? "Track";
                var artist = ExtractRunsText(item, "shortBylineText") ?? ExtractRunsText(item, "longBylineText") ?? "Artist";
                var durTxt = ExtractRunsText(item, "lengthText") ?? "";
                TryParseDuration(durTxt, out int durMs);
                tracks.Add(new Track
                {
                    Id = $"yt:{vid}",
                    VideoId = vid!,
                    Name = title,
                    Artists = [new ArtistRef { Name = artist.Split('·')[0].Trim() }],
                    Album = new AlbumRef { Images = ExtractThumbnails(item) },
                    DurationMs = durMs
                });
                if (tracks.Count >= maxTracks) break;
            }
            var cont = FindContinuationToken(doc.RootElement);
            doc.Dispose();
            if (string.IsNullOrEmpty(cont) || tracks.Count >= maxTracks) break;
            doc = await PostAsync("next", body, ct, BuildContinuationQuery(cont));
        }
        return tracks;
    }

    private static CardKind ClassifyBrowseId(string bid)
    {
        if (bid.StartsWith("UC", StringComparison.Ordinal)) return CardKind.Artist;
        if (bid.StartsWith("MPRE", StringComparison.Ordinal) || bid.StartsWith("OLAK", StringComparison.Ordinal)) return CardKind.Album;
        return CardKind.Playlist;
    }

    private static CardItem? ParseCarouselItem(JsonElement item)
    {
        if (item.TryGetProperty("musicTwoRowItemRenderer", out var two))
        {
            var title = ExtractRunsText(two, "title") ?? "";
            var sub = ExtractRunsText(two, "subtitle") ?? "";
            var thumbs = ExtractThumbnails(two);
            var vid = ExtractPathString(two, "navigationEndpoint", "watchEndpoint", "videoId");
            var pid = ExtractPathString(two, "navigationEndpoint", "watchEndpoint", "playlistId");
            var bid = ExtractPathString(two, "navigationEndpoint", "browseEndpoint", "browseId");

            if (!string.IsNullOrEmpty(vid))
            {
                var t = new Track
                {
                    Id = $"yt:{vid}",
                    VideoId = vid,
                    Name = title,
                    Artists = [new ArtistRef { Name = sub.Split('·')[0].Trim() }],
                    Album = new AlbumRef { Name = title, Images = thumbs }
                };
                return new CardItem { Kind = CardKind.Track, Id = t.Id, Title = title, Subtitle = sub, Images = thumbs, Track = t };
            }
            if (!string.IsNullOrEmpty(bid))
            {
                if (bid.StartsWith("MPED", StringComparison.Ordinal) && bid.Length > 4)
                {
                    var epVid = bid[4..];
                    var epTrack = new Track
                    {
                        Id = $"yt:{epVid}",
                        VideoId = epVid,
                        Name = title,
                        Artists = [new ArtistRef { Name = sub.Split('·')[0].Trim() }],
                        Album = new AlbumRef { Name = title, Images = thumbs }
                    };
                    return new CardItem { Kind = CardKind.Track, Id = epTrack.Id, Title = title, Subtitle = sub, Images = thumbs, Track = epTrack };
                }
                var kind = ClassifyBrowseId(bid);
                var prefix = kind switch { CardKind.Artist => "ytm:artist:", CardKind.Playlist => "ytm:playlist:", _ => "ytm:album:" };
                return new CardItem { Kind = kind, Id = prefix + bid, Title = title, Subtitle = sub, Images = thumbs };
            }
            if (!string.IsNullOrEmpty(pid))
                return new CardItem { Kind = CardKind.Playlist, Id = "ytm:playlist:" + pid, Title = title, Subtitle = sub, Images = thumbs };
        }
        if (item.TryGetProperty("musicResponsiveListItemRenderer", out var listRow))
        {
            var t = ParseListTrack(listRow);
            if (t != null)
                return new CardItem { Kind = CardKind.Track, Id = t.Id, Title = t.Name, Subtitle = t.ArtistLine, Images = t.Album.Images, Track = t };
        }
        return null;
    }

    private static Track? ParseListTrack(JsonElement row)
    {
        var vid = ExtractPathString(row, "playlistItemData", "videoId") ?? ExtractVideoId(row);
        if (string.IsNullOrEmpty(vid)) return null;

        var cols = new List<string>();
        if (row.TryGetProperty("flexColumns", out var fc))
        {
            foreach (var col in fc.EnumerateArray())
            {
                if (col.TryGetProperty("musicResponsiveListItemFlexColumnRenderer", out var r))
                {
                    var txt = ExtractRunsText(r, "text");
                    if (!string.IsNullOrEmpty(txt)) cols.Add(txt);
                }
            }
        }
        string title = cols.Count > 0 ? cols[0] : "Unknown Track";
        string artistLine = cols.Count > 1 ? cols[1].Split(['·', '\u2022'])[0].Trim() : "Unknown Artist";
        string albumName = "";
        int durMs = 0;

        if (cols.Count > 1)
        {
            var parts = cols[1].Split(['·', '\u2022']);
            foreach (var part in parts)
            {
                var tr = part.Trim();
                if (tr.Contains(':') && TryParseDuration(tr, out var ms)) durMs = ms;
                else if (part != parts[0] && string.IsNullOrEmpty(albumName) &&
                         !tr.EndsWith("plays", StringComparison.OrdinalIgnoreCase) &&
                         !tr.EndsWith("views", StringComparison.OrdinalIgnoreCase) &&
                         !tr.Equals("Song", StringComparison.OrdinalIgnoreCase) &&
                         !tr.Equals("Video", StringComparison.OrdinalIgnoreCase))
                    albumName = tr;
            }
        }
        if (cols.Count > 2 && durMs == 0 && TryParseDuration(cols[2].Trim(), out var ms2)) durMs = ms2;

        if (row.TryGetProperty("fixedColumns", out var fix))
        {
            foreach (var col in fix.EnumerateArray())
            {
                if (col.TryGetProperty("musicResponsiveListItemFixedColumnRenderer", out var r))
                {
                    var txt = ExtractRunsText(r, "text")?.Trim() ?? "";
                    if (TryParseDuration(txt, out var ms3)) durMs = ms3;
                }
            }
        }

        return new Track
        {
            Id = $"yt:{vid}",
            VideoId = vid,
            Name = title,
            Artists = [new ArtistRef { Name = artistLine }],
            Album = new AlbumRef { Name = albumName, Images = ExtractThumbnails(row) },
            DurationMs = durMs
        };
    }

    private static CardItem? ParseListCard(JsonElement row, string browseId)
    {
        var cols = new List<string>();
        if (row.TryGetProperty("flexColumns", out var fc))
        {
            foreach (var col in fc.EnumerateArray())
            {
                if (col.TryGetProperty("musicResponsiveListItemFlexColumnRenderer", out var r))
                {
                    var txt = ExtractRunsText(r, "text");
                    if (!string.IsNullOrEmpty(txt)) cols.Add(txt);
                }
            }
        }
        if (cols.Count == 0) return null;
        var kind = ClassifyBrowseId(browseId);
        var prefix = kind switch { CardKind.Artist => "ytm:artist:", CardKind.Playlist => "ytm:playlist:", _ => "ytm:album:" };
        return new CardItem
        {
            Kind = kind,
            Id = prefix + browseId,
            Title = cols[0],
            Subtitle = cols.Count > 1 ? cols[1] : "",
            Images = ExtractThumbnails(row)
        };
    }

    private static bool TryParseDuration(string text, out int ms)
    {
        ms = 0;
        var parts = text.Split(':');
        if (parts.Length == 2 && int.TryParse(parts[0], out var m) && int.TryParse(parts[1], out var s))
        {
            ms = (m * 60 + s) * 1000;
            return true;
        }
        if (parts.Length == 3 && int.TryParse(parts[0], out var h) && int.TryParse(parts[1], out var m2) && int.TryParse(parts[2], out var s2))
        {
            ms = (h * 3600 + m2 * 60 + s2) * 1000;
            return true;
        }
        return false;
    }

    private static string? ExtractVideoId(JsonElement el)
    {
        var list = new List<JsonElement>();
        FindObjectsByKey(el, "videoId", list);
        foreach (var item in list)
            if (item.ValueKind == JsonValueKind.String && !string.IsNullOrEmpty(item.GetString()))
                return item.GetString();
        return null;
    }

    private static string? ExtractNavBrowseId(JsonElement el) =>
        ExtractPathString(el, "navigationEndpoint", "browseEndpoint", "browseId");

    private static List<MediaImage> ExtractThumbnails(JsonElement el)
    {
        var list = new List<MediaImage>();
        var nodes = new List<JsonElement>();
        FindObjectsByKey(el, "thumbnails", nodes);
        foreach (var arr in nodes)
        {
            if (arr.ValueKind != JsonValueKind.Array) continue;
            foreach (var t in arr.EnumerateArray())
            {
                var url = t.TryGetProperty("url", out var u) ? u.GetString() ?? "" : "";
                int w = t.TryGetProperty("width", out var wp) ? wp.GetInt32() : 0;
                int h = t.TryGetProperty("height", out var hp) ? hp.GetInt32() : 0;
                if (!string.IsNullOrEmpty(url)) list.Add(new MediaImage { Url = url, Width = w, Height = h });
            }
            if (list.Count > 0) break;
        }
        return list;
    }

    private static string? ExtractPathString(JsonElement el, params string[] path)
    {
        var cur = el;
        foreach (var p in path)
        {
            if (cur.ValueKind != JsonValueKind.Object || !cur.TryGetProperty(p, out cur)) return null;
        }
        return cur.ValueKind == JsonValueKind.String ? cur.GetString() : null;
    }

    private static string? ExtractRunsText(JsonElement el, params string[] path)
    {
        var cur = el;
        foreach (var p in path)
        {
            if (cur.ValueKind != JsonValueKind.Object || !cur.TryGetProperty(p, out cur)) return null;
        }
        if (cur.TryGetProperty("runs", out var runs) && runs.ValueKind == JsonValueKind.Array)
        {
            var sb = new StringBuilder();
            foreach (var r in runs.EnumerateArray())
                if (r.TryGetProperty("text", out var t)) sb.Append(t.GetString());
            return sb.ToString();
        }
        return cur.TryGetProperty("simpleText", out var st) ? st.GetString() : null;
    }

    private static void FindObjectsByKey(JsonElement root, string key, List<JsonElement> results)
    {
        if (root.ValueKind == JsonValueKind.Object)
        {
            foreach (var prop in root.EnumerateObject())
            {
                if (prop.Name == key) results.Add(prop.Value);
                FindObjectsByKey(prop.Value, key, results);
            }
        }
        else if (root.ValueKind == JsonValueKind.Array)
        {
            foreach (var item in root.EnumerateArray())
                FindObjectsByKey(item, key, results);
        }
    }
}
