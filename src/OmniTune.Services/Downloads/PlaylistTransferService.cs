using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using System.Net;
using System.Net.Http;
using System.Net.Http.Headers;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;
using System.Threading;
using System.Threading.Tasks;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Services.Analytics;
using OmniTune.Services.Spotify;
using OmniTune.Services.YouTube;
using YoutubeExplode;

namespace OmniTune.Services.Downloads;

public enum ExternalMusicService
{
    Unknown,
    YouTube,
    Deezer,
    AppleMusic,
    Tidal
}

public enum ExternalEntityKind
{
    Unknown,
    Playlist,
    Album,
    Track
}

public sealed record ParsedExternalLink(
    ExternalMusicService Service,
    ExternalEntityKind Kind,
    string Id,
    string Storefront,
    string NormalizedUrl,
    string? SecondaryTrackId = null);

public sealed class ExternalTrack
{
    public string Id { get; set; } = "";
    public string Title { get; set; } = "";
    public string Artist { get; set; } = "";
    public List<string> Artists { get; set; } = [];
    public string Album { get; set; } = "";
    public int DurationMs { get; set; }
    public string Isrc { get; set; } = "";
    public int Year { get; set; }
    public bool ExplicitContent { get; set; }
    public string CoverUrl { get; set; } = "";
    public Track? DirectTrack { get; set; }
}

public sealed class ExternalCollectionData
{
    public ExternalMusicService Service { get; set; }
    public ExternalEntityKind Kind { get; set; }
    public string SourceUrl { get; set; } = "";
    public string Name { get; set; } = "";
    public string Description { get; set; } = "";
    public string CoverUrl { get; set; } = "";
    public List<ExternalTrack> Tracks { get; set; } = [];
    public bool Partial { get; set; }
    public string? Error { get; set; }
}

public sealed class TransferMissingTrack
{
    public string Title { get; set; } = "";
    public string Artist { get; set; } = "";
    public string Album { get; set; } = "";
    public int DurationMs { get; set; }
    public string Isrc { get; set; } = "";
    public string Reason { get; set; } = "";
}

public sealed class TransferProgress
{
    public string Phase { get; set; } = ""; // fetching | matching | cover | done
    public int Done { get; set; }
    public int Total { get; set; }
    public int Matched { get; set; }
    public int ByIsrc { get; set; }
    public List<string> MissingSample { get; set; } = [];
}

public sealed class TransferResult
{
    public string Name { get; set; } = "";
    public string Description { get; set; } = "";
    public string CoverUrl { get; set; } = "";
    public byte[]? CoverJpegBytes { get; set; }
    public List<Track> Tracks { get; set; } = [];
    public List<TransferMissingTrack> MissingTracks { get; set; } = [];
    public bool Partial { get; set; }
    public bool Interrupted { get; set; }
    public ExternalMusicService Service { get; set; }
    public ExternalEntityKind Kind { get; set; }
    public string SourceUrl { get; set; } = "";
    public int ByIsrc { get; set; }
    public string? Error { get; set; }
}

public sealed record CatalogSearchResponse(IReadOnlyList<Track> Tracks, bool Failed = false);

public delegate Task<CatalogSearchResponse> CatalogSearchAsync(string query, CancellationToken ct);

/// <summary>
/// External playlist/album/track importer matching ShadeTube 0.14.5:
/// supports YouTube/YTM, Deezer (including shortlinks), Apple Music (amp-api JWT + HTML fallback),
/// and TIDAL (OAuth client-credentials + openapi v2), with ISRC + fuzzy CatalogMatch,
/// 12-failure health abort, progress reporting, and cover download/square-JPEG hook.
/// </summary>
public sealed class PlaylistTransferService
{
    public const int MaxConsecutiveFailures = 12;
    public const int MaxAppleFallbackSongs = 300;
    public const int MaxCoverBytes = 10 * 1024 * 1024;
    public const double MatchAcceptThreshold = 55.0;
    public const double VersionMismatchPenalty = 35.0;

    private const string BrowserUa =
        "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36";

    private static readonly string[] VersionTokens =
        ["live", "remix", "acoustic", "instrumental", "karaoke", "cover"];

    private static readonly Regex DeezerShortHostRx = new(
        @"^(link\.deezer\.com|deezer\.page\.link|dzr\.page\.link)$",
        RegexOptions.IgnoreCase | RegexOptions.Compiled);

    private static readonly Regex DeezerPathRx = new(
        @"deezer\.com/(?:[a-z]{2}/)?(playlist|album|track)/(\d+)",
        RegexOptions.IgnoreCase | RegexOptions.Compiled);

    private static readonly Regex ApplePathRx = new(
        @"^/(?:([a-z]{2})/)?(playlist|album|song)(?:/[^/]+)?/([a-z0-9.\-]+)",
        RegexOptions.IgnoreCase | RegexOptions.Compiled);

    private static readonly Regex TidalPathRx = new(
        @"^/(?:browse/)?(playlist|album|track)/([A-Za-z0-9\-]+)",
        RegexOptions.IgnoreCase | RegexOptions.Compiled);

    private static readonly Regex JwtRx = new(
        @"eyJ[A-Za-z0-9_\-]{10,}\.[A-Za-z0-9_\-]{10,}\.[A-Za-z0-9_\-]{10,}",
        RegexOptions.Compiled);

    private readonly YtMusicClient _ytm;
    private readonly YoutubeClient _yt;
    private readonly string _countryCode;

    private string? _appleJwt;
    private long _appleJwtExpUnix;
    private readonly SemaphoreSlim _appleAuthLock = new(1, 1);

    private string? _tidalClientId;
    private string? _tidalClientSecret;
    private string? _tidalBearerToken;
    private long _tidalTokenExpUnix;
    private readonly SemaphoreSlim _tidalAuthLock = new(1, 1);

    public PlaylistTransferService(
        YtMusicClient? ytm = null,
        string? tidalClientId = null,
        string? tidalClientSecret = null,
        string? countryCode = null)
    {
        _ytm = ytm ?? new YtMusicClient();
        _yt = new YoutubeClient(HttpHelper.Client);
        _tidalClientId = tidalClientId;
        _tidalClientSecret = tidalClientSecret;
        _countryCode = string.IsNullOrWhiteSpace(countryCode)
            ? (string.IsNullOrWhiteSpace(AppSettings.Current.Region) ? "US" : AppSettings.Current.Region.ToUpperInvariant())
            : countryCode.ToUpperInvariant();
    }

    // ---- Link Parsing -------------------------------------------------------------------------------------

    public static ParsedExternalLink? ParseLink(string? rawUrl)
    {
        if (string.IsNullOrWhiteSpace(rawUrl)) return null;
        var trimmed = rawUrl.Trim();
        if (!trimmed.Contains("://", StringComparison.Ordinal))
            trimmed = "https://" + trimmed;

        if (!Uri.TryCreate(trimmed, UriKind.Absolute, out var uri))
            return null;
        if (uri.Scheme != Uri.UriSchemeHttp && uri.Scheme != Uri.UriSchemeHttps)
            return null;

        var host = uri.Host.ToLowerInvariant();
        if (host.StartsWith("www.", StringComparison.Ordinal)) host = host[4..];
        if (host.StartsWith("m.", StringComparison.Ordinal)) host = host[2..];

        var query = ParseQueryString(uri.Query);

        // 1. YouTube / YouTube Music
        if (host is "youtube.com" or "music.youtube.com" or "youtu.be")
        {
            if (host == "youtu.be")
            {
                var vid = uri.AbsolutePath.Trim('/').Split('/')[0];
                if (!string.IsNullOrEmpty(vid))
                {
                    if (query.TryGetValue("list", out var listId) && !string.IsNullOrEmpty(listId))
                    {
                        var kind = ClassifyYoutubeList(listId);
                        return new ParsedExternalLink(ExternalMusicService.YouTube, kind, listId, "", uri.AbsoluteUri, vid);
                    }
                    return new ParsedExternalLink(ExternalMusicService.YouTube, ExternalEntityKind.Track, vid, "", uri.AbsoluteUri);
                }
            }

            if (query.TryGetValue("list", out var qList) && !string.IsNullOrEmpty(qList))
            {
                query.TryGetValue("v", out var qVid);
                var kind = ClassifyYoutubeList(qList);
                return new ParsedExternalLink(ExternalMusicService.YouTube, kind, qList, "", uri.AbsoluteUri, qVid);
            }

            if (uri.AbsolutePath.StartsWith("/browse/", StringComparison.OrdinalIgnoreCase))
            {
                var bid = uri.AbsolutePath["/browse/".Length..].Trim('/');
                if (!string.IsNullOrEmpty(bid))
                {
                    var kind = (bid.StartsWith("MPRE", StringComparison.Ordinal) || bid.StartsWith("OLAK", StringComparison.Ordinal))
                        ? ExternalEntityKind.Album : ExternalEntityKind.Playlist;
                    return new ParsedExternalLink(ExternalMusicService.YouTube, kind, bid, "", uri.AbsoluteUri);
                }
            }

            if (query.TryGetValue("v", out var vId) && !string.IsNullOrEmpty(vId))
                return new ParsedExternalLink(ExternalMusicService.YouTube, ExternalEntityKind.Track, vId, "", uri.AbsoluteUri);

            var segs = uri.AbsolutePath.Trim('/').Split('/', StringSplitOptions.RemoveEmptyEntries);
            if (segs.Length >= 2 && segs[0].Equals("shorts", StringComparison.OrdinalIgnoreCase))
                return new ParsedExternalLink(ExternalMusicService.YouTube, ExternalEntityKind.Track, segs[1], "", uri.AbsoluteUri);

            return null;
        }

        // 2. Deezer (direct & shortlinks)
        if (DeezerShortHostRx.IsMatch(host))
        {
            return new ParsedExternalLink(ExternalMusicService.Deezer, ExternalEntityKind.Unknown, "", "", uri.AbsoluteUri);
        }
        if (host == "deezer.com")
        {
            var m = DeezerPathRx.Match(uri.AbsoluteUri);
            if (m.Success)
            {
                var kind = ParseEntityKind(m.Groups[1].Value);
                return new ParsedExternalLink(ExternalMusicService.Deezer, kind, m.Groups[2].Value, "", uri.AbsoluteUri);
            }
            if (uri.AbsolutePath.StartsWith("/s/", StringComparison.OrdinalIgnoreCase))
                return new ParsedExternalLink(ExternalMusicService.Deezer, ExternalEntityKind.Unknown, "", "", uri.AbsoluteUri);
            return null;
        }

        // 3. Apple Music
        if (host is "music.apple.com" or "itunes.apple.com")
        {
            var m = ApplePathRx.Match(uri.AbsolutePath);
            if (!m.Success) return null;
            var store = string.IsNullOrEmpty(m.Groups[1].Value) ? "us" : m.Groups[1].Value.ToLowerInvariant();
            var rawKind = m.Groups[2].Value.ToLowerInvariant();
            var id = m.Groups[3].Value;

            if (rawKind == "album" && query.TryGetValue("i", out var songId) && !string.IsNullOrEmpty(songId))
                return new ParsedExternalLink(ExternalMusicService.AppleMusic, ExternalEntityKind.Track, songId, store, uri.AbsoluteUri, id);

            var kind = rawKind == "song" ? ExternalEntityKind.Track : ParseEntityKind(rawKind);
            return new ParsedExternalLink(ExternalMusicService.AppleMusic, kind, id, store, uri.AbsoluteUri);
        }

        // 4. TIDAL
        if (host is "tidal.com" or "listen.tidal.com")
        {
            var m = TidalPathRx.Match(uri.AbsolutePath);
            if (!m.Success) return null;
            var kind = ParseEntityKind(m.Groups[1].Value);
            return new ParsedExternalLink(ExternalMusicService.Tidal, kind, m.Groups[2].Value, "", uri.AbsoluteUri);
        }

        return null;
    }

    private static ExternalEntityKind ClassifyYoutubeList(string listId) =>
        (listId.StartsWith("OLAK", StringComparison.Ordinal) || listId.StartsWith("MPRE", StringComparison.Ordinal))
            ? ExternalEntityKind.Album
            : ExternalEntityKind.Playlist;

    private static ExternalEntityKind ParseEntityKind(string s) => s.ToLowerInvariant() switch
    {
        "playlist" => ExternalEntityKind.Playlist,
        "album" => ExternalEntityKind.Album,
        "track" or "song" => ExternalEntityKind.Track,
        _ => ExternalEntityKind.Unknown
    };

    // ---- End-to-End Transfer Pipeline ---------------------------------------------------------------------

    public async Task<TransferResult> TransferAsync(
        string url,
        CatalogSearchAsync? catalogSearch = null,
        Func<byte[], byte[]?>? encodeSquareJpeg = null,
        IProgress<TransferProgress>? progress = null,
        CancellationToken ct = default)
    {
        var parsed = ParseLink(url);
        if (parsed == null)
        {
            return new TransferResult
            {
                SourceUrl = url,
                Error = "Unsupported URL. Supported links: YouTube / YTM, Deezer, Apple Music, and TIDAL."
            };
        }

        progress?.Report(new TransferProgress { Phase = "fetching" });

        var collection = await FetchExternalCollectionAsync(parsed, ct).ConfigureAwait(false);
        if (!string.IsNullOrEmpty(collection.Error) && collection.Tracks.Count == 0)
        {
            return new TransferResult
            {
                Name = collection.Name,
                Description = collection.Description,
                CoverUrl = collection.CoverUrl,
                Service = collection.Service,
                Kind = collection.Kind,
                SourceUrl = collection.SourceUrl,
                Partial = true,
                Error = collection.Error
            };
        }

        var result = new TransferResult
        {
            Name = string.IsNullOrWhiteSpace(collection.Name) ? "Imported Playlist" : collection.Name,
            Description = collection.Description,
            CoverUrl = collection.CoverUrl,
            Service = collection.Service,
            Kind = collection.Kind,
            SourceUrl = collection.SourceUrl,
            Partial = collection.Partial
        };

        var searchFn = catalogSearch ?? CreateYtMusicMatcher(_ytm);
        int total = collection.Tracks.Count;
        int consecutiveFailures = 0;

        for (int i = 0; i < total; i++)
        {
            if (ct.IsCancellationRequested)
            {
                result.Interrupted = true;
                result.Partial = true;
                AppendRemainingAsMissing(collection.Tracks, i, result.MissingTracks, "Cancelled");
                break;
            }

            var src = collection.Tracks[i];
            if (src.DirectTrack != null)
            {
                result.Tracks.Add(src.DirectTrack);
                ReportMatchProgress(progress, i + 1, total, result);
                continue;
            }

            var (matched, _, byIsrc, searchFailed) = await MatchSingleTrackAsync(src, searchFn, ct).ConfigureAwait(false);
            if (searchFailed)
            {
                consecutiveFailures++;
                if (consecutiveFailures >= MaxConsecutiveFailures)
                {
                    result.Interrupted = true;
                    result.Partial = true;
                    result.Error = $"Aborted after {MaxConsecutiveFailures} consecutive catalog search failures.";
                    AppendRemainingAsMissing(collection.Tracks, i, result.MissingTracks, "Search unavailable");
                    break;
                }
            }
            else
            {
                consecutiveFailures = 0;
            }

            if (matched != null)
            {
                result.Tracks.Add(matched);
                if (byIsrc) result.ByIsrc++;
            }
            else
            {
                result.Partial = true;
                result.MissingTracks.Add(new TransferMissingTrack
                {
                    Title = src.Title,
                    Artist = src.Artist,
                    Album = src.Album,
                    DurationMs = src.DurationMs,
                    Isrc = src.Isrc,
                    Reason = searchFailed ? "Catalog search error" : "No close match found"
                });
            }

            ReportMatchProgress(progress, i + 1, total, result);
        }

        if (!string.IsNullOrWhiteSpace(result.CoverUrl) && !ct.IsCancellationRequested)
        {
            progress?.Report(new TransferProgress
            {
                Phase = "cover",
                Done = total,
                Total = total,
                Matched = result.Tracks.Count,
                ByIsrc = result.ByIsrc,
                MissingSample = BuildMissingSample(result.MissingTracks)
            });
            result.CoverJpegBytes = await DownloadAndEncodeCoverAsync(result.CoverUrl, encodeSquareJpeg, ct).ConfigureAwait(false);
        }

        progress?.Report(new TransferProgress
        {
            Phase = "done",
            Done = total,
            Total = total,
            Matched = result.Tracks.Count,
            ByIsrc = result.ByIsrc,
            MissingSample = BuildMissingSample(result.MissingTracks)
        });

        return result;
    }

    private static void ReportMatchProgress(IProgress<TransferProgress>? progress, int done, int total, TransferResult res)
    {
        progress?.Report(new TransferProgress
        {
            Phase = "matching",
            Done = done,
            Total = total,
            Matched = res.Tracks.Count,
            ByIsrc = res.ByIsrc,
            MissingSample = BuildMissingSample(res.MissingTracks)
        });
    }

    private static List<string> BuildMissingSample(List<TransferMissingTrack> missing) =>
        missing.TakeLast(6).Select(m => string.IsNullOrEmpty(m.Artist) ? m.Title : $"{m.Artist} - {m.Title}").ToList();

    private static void AppendRemainingAsMissing(
        List<ExternalTrack> tracks, int startIndex, List<TransferMissingTrack> missing, string reason)
    {
        for (int j = startIndex; j < tracks.Count; j++)
        {
            var t = tracks[j];
            missing.Add(new TransferMissingTrack
            {
                Title = t.Title,
                Artist = t.Artist,
                Album = t.Album,
                DurationMs = t.DurationMs,
                Isrc = t.Isrc,
                Reason = reason
            });
        }
    }

    // ---- Catalog Matchers & Fuzzy Scoring -----------------------------------------------------------------

    public static CatalogSearchAsync CreateSpotifyMatcher(SpotifyApiClient spotify)
    {
        return async (query, ct) =>
        {
            try
            {
                var res = await spotify.SearchKindAsync(query, "songs", offset: 0, limit: 8, ct).ConfigureAwait(false);
                return new CatalogSearchResponse(res.Tracks, Failed: false);
            }
            catch (OperationCanceledException) { throw; }
            catch
            {
                return new CatalogSearchResponse([], Failed: true);
            }
        };
    }

    public static CatalogSearchAsync CreateYtMusicMatcher(YtMusicClient ytm)
    {
        return async (query, ct) =>
        {
            try
            {
                var songs = await ytm.SearchSongsAsync(query, limit: 8, ct).ConfigureAwait(false);
                return new CatalogSearchResponse(songs, Failed: false);
            }
            catch (OperationCanceledException) { throw; }
            catch
            {
                return new CatalogSearchResponse([], Failed: true);
            }
        };
    }

    public static CatalogSearchAsync CreateCompositeMatcher(
        SpotifyApiClient? spotify,
        SpotifySessionService? session,
        YtMusicClient ytm)
    {
        var spMatcher = spotify != null ? CreateSpotifyMatcher(spotify) : null;
        var ytmMatcher = CreateYtMusicMatcher(ytm);

        return async (query, ct) =>
        {
            if (spMatcher != null && session?.State == SpotifySessionState.Connected)
            {
                var spRes = await spMatcher(query, ct).ConfigureAwait(false);
                if (!spRes.Failed && spRes.Tracks.Count > 0)
                    return spRes;
                if (query.StartsWith("isrc:", StringComparison.OrdinalIgnoreCase))
                    return spRes;
            }
            if (query.StartsWith("isrc:", StringComparison.OrdinalIgnoreCase))
                return new CatalogSearchResponse([], Failed: false);
            return await ytmMatcher(query, ct).ConfigureAwait(false);
        };
    }

    public static async Task<(Track? Match, double Score, bool ByIsrc, bool SearchFailed)> MatchSingleTrackAsync(
        ExternalTrack src,
        CatalogSearchAsync searchAsync,
        CancellationToken ct = default)
    {
        if (src.DirectTrack != null)
            return (src.DirectTrack, 100.0, false, false);

        // 1. Exact ISRC lookup when available
        if (!string.IsNullOrWhiteSpace(src.Isrc))
        {
            var isrcResp = await searchAsync($"isrc:{src.Isrc.Trim()}", ct).ConfigureAwait(false);
            if (!isrcResp.Failed && isrcResp.Tracks.Count > 0)
            {
                var bestIsrc = PickBestCandidate(src, isrcResp.Tracks, out double isrcScore, out _);
                if (bestIsrc != null)
                    return (bestIsrc, Math.Max(isrcScore, 95.0), true, false);
            }
        }

        // 2. Primary query: cleaned title + primary artist
        string cleanTitle = StripParentheticals(src.Title);
        string primaryArtist = src.Artists.FirstOrDefault() ?? RuleListsService.PrimaryArtist(src.Artist);
        string q1 = $"{src.Title} {primaryArtist}".Trim();
        var resp1 = await searchAsync(q1, ct).ConfigureAwait(false);
        if (resp1.Failed)
            return (null, 0.0, false, true);

        var allCandidates = resp1.Tracks.ToList();
        var best = PickBestCandidate(src, allCandidates, out double bestScore, out double bestArtistMatch);

        // 3. Fallback query with parentheticals stripped if score is low
        if ((best == null || bestScore < MatchAcceptThreshold) &&
            !string.IsNullOrWhiteSpace(cleanTitle) &&
            !cleanTitle.Equals(src.Title.Trim(), StringComparison.OrdinalIgnoreCase))
        {
            string q2 = $"{cleanTitle} {primaryArtist}".Trim();
            var resp2 = await searchAsync(q2, ct).ConfigureAwait(false);
            if (resp2.Failed)
                return (null, 0.0, false, true);
            foreach (var c in resp2.Tracks)
            {
                if (allCandidates.All(x => x.Id != c.Id))
                    allCandidates.Add(c);
            }
            best = PickBestCandidate(src, allCandidates, out bestScore, out bestArtistMatch);
        }

        if (best != null && bestScore >= MatchAcceptThreshold &&
            (bestArtistMatch >= 0.30 || (ComputeTitleDice(src.Title, best.Name) >= 0.80 && bestArtistMatch >= 0.15)))
        {
            return (best, bestScore, false, false);
        }

        return (null, bestScore, false, false);
    }

    private static Track? PickBestCandidate(
        ExternalTrack src,
        IReadOnlyList<Track> candidates,
        out double bestScore,
        out double bestArtistMatch)
    {
        Track? best = null;
        bestScore = double.NegativeInfinity;
        bestArtistMatch = 0;

        foreach (var cand in candidates)
        {
            double score = ScoreCandidate(src, cand, out double artistMatch);
            if (score > bestScore)
            {
                bestScore = score;
                bestArtistMatch = artistMatch;
                best = cand;
            }
        }
        return best;
    }

    public static double ScoreCandidate(ExternalTrack src, Track cand) =>
        ScoreCandidate(src, cand, out _);

    public static double ScoreCandidate(ExternalTrack src, Track cand, out double artistMatch)
    {
        double titleDice = ComputeTitleDice(src.Title, cand.Name);
        artistMatch = ComputeArtistMatch(src, cand);
        double durSim = ComputeDurationSimilarity(src.DurationMs, cand.DurationMs);

        double score = 100.0 * (0.5 * titleDice + 0.3 * artistMatch + 0.2 * durSim);

        if (HasVersionMismatch(src.Title, cand.Name))
            score -= VersionMismatchPenalty;

        return score;
    }

    private static double ComputeTitleDice(string a, string b)
    {
        var na = FoldAlnumWords(a);
        var nb = FoldAlnumWords(b);
        if (na == nb && na.Length > 0) return 1.0;

        var ca = FoldAlnumWords(StripParentheticals(a));
        var cb = FoldAlnumWords(StripParentheticals(b));
        return Math.Max(BigramDice(na, nb), BigramDice(ca, cb));
    }

    private static double ComputeArtistMatch(ExternalTrack src, Track cand)
    {
        var srcList = (src.Artists.Count > 0 ? src.Artists : SplitArtists(src.Artist))
            .Select(FoldAlnumWords)
            .Where(s => s.Length > 0)
            .Distinct(StringComparer.Ordinal)
            .ToList();
        var candList = (cand.Artists.Count > 0 ? cand.Artists.Select(a => a.Name) : SplitArtists(cand.ArtistLine))
            .SelectMany(SplitArtists)
            .Select(FoldAlnumWords)
            .Where(s => s.Length > 0)
            .Distinct(StringComparer.Ordinal)
            .ToList();

        if (srcList.Count == 0 || candList.Count == 0) return 0.0;

        double best = 0.0;
        for (int i = 0; i < srcList.Count; i++)
        {
            for (int j = 0; j < candList.Count; j++)
            {
                string sa = srcList[i];
                string sb = candList[j];
                double sim;
                if (sa == sb)
                    sim = (i == 0 || j == 0) ? 1.0 : 0.9;
                else if (sa.Length >= 3 && sb.Length >= 3 && (sa.Contains(sb, StringComparison.Ordinal) || sb.Contains(sa, StringComparison.Ordinal)))
                    sim = 0.82;
                else
                    sim = BigramDice(sa, sb);

                if (sim > best) best = sim;
            }
        }
        return best;
    }

    private static double ComputeDurationSimilarity(int srcMs, int candMs)
    {
        if (srcMs <= 0 || candMs <= 0) return 0.5;
        double diffSec = Math.Abs(srcMs - candMs) / 1000.0;
        return Math.Clamp(1.0 - diffSec / 30.0, 0.0, 1.0);
    }

    private static bool HasVersionMismatch(string srcTitle, string candTitle)
    {
        var srcWords = FoldAlnumWords(srcTitle).Split(' ', StringSplitOptions.RemoveEmptyEntries).ToHashSet(StringComparer.Ordinal);
        var candWords = FoldAlnumWords(candTitle).Split(' ', StringSplitOptions.RemoveEmptyEntries).ToHashSet(StringComparer.Ordinal);

        foreach (var tok in VersionTokens)
        {
            if (srcWords.Contains(tok) != candWords.Contains(tok))
                return true;
        }
        return false;
    }

    private static double BigramDice(string a, string b)
    {
        if (string.IsNullOrEmpty(a) || string.IsNullOrEmpty(b)) return 0.0;
        if (a == b) return 1.0;
        if (a.Length < 2 || b.Length < 2) return a == b ? 1.0 : 0.0;

        var mapA = new Dictionary<string, int>(StringComparer.Ordinal);
        for (int i = 0; i < a.Length - 1; i++)
        {
            var bg = a.Substring(i, 2);
            mapA[bg] = mapA.GetValueOrDefault(bg) + 1;
        }

        int intersection = 0;
        for (int i = 0; i < b.Length - 1; i++)
        {
            var bg = b.Substring(i, 2);
            if (mapA.TryGetValue(bg, out int cnt) && cnt > 0)
            {
                intersection++;
                mapA[bg] = cnt - 1;
            }
        }

        return (2.0 * intersection) / ((a.Length - 1) + (b.Length - 1));
    }

    private static string StripParentheticals(string? s)
    {
        if (string.IsNullOrWhiteSpace(s)) return "";
        var stripped = Regex.Replace(s, @"\s*[\(\[][^\)\]]*[\)\]]", " ");
        stripped = Regex.Replace(stripped, @"\s+-\s+(?:remaster(?:ed)?|radio edit|single version|album version|bonus track).*$", "", RegexOptions.IgnoreCase);
        stripped = Regex.Replace(stripped, @"\s+(?:feat\.?|ft\.?|featuring)\s+.*$", "", RegexOptions.IgnoreCase);
        return Regex.Replace(stripped, @"\s+", " ").Trim();
    }

    private static List<string> SplitArtists(string? line)
    {
        if (string.IsNullOrWhiteSpace(line)) return [];
        return Regex.Split(line, @"\s*(?:,|&|;|\bx\b|\bfeat\.?\b|\bft\.?\b|\bfeaturing\b)\s*", RegexOptions.IgnoreCase)
            .Select(s => s.Trim())
            .Where(s => s.Length > 0)
            .ToList();
    }

    private static string FoldAlnumWords(string? s)
    {
        var folded = RuleListsService.FoldText(s);
        if (string.IsNullOrEmpty(folded)) return "";
        var sb = new StringBuilder(folded.Length);
        bool prevSpace = true;
        foreach (char c in folded)
        {
            if (char.IsLetterOrDigit(c))
            {
                sb.Append(c);
                prevSpace = false;
            }
            else if (!prevSpace)
            {
                sb.Append(' ');
                prevSpace = true;
            }
        }
        return sb.ToString().Trim();
    }

    // ---- External Source Fetchers -------------------------------------------------------------------------

    public async Task<ExternalCollectionData> FetchExternalCollectionAsync(ParsedExternalLink link, CancellationToken ct = default)
    {
        return link.Service switch
        {
            ExternalMusicService.YouTube => await FetchYouTubeAsync(link, ct).ConfigureAwait(false),
            ExternalMusicService.Deezer => await FetchDeezerAsync(link, ct).ConfigureAwait(false),
            ExternalMusicService.AppleMusic => await FetchAppleMusicAsync(link, ct).ConfigureAwait(false),
            ExternalMusicService.Tidal => await FetchTidalAsync(link, ct).ConfigureAwait(false),
            _ => new ExternalCollectionData { Error = "Unsupported service" }
        };
    }

    // ---- YouTube / YTM ------------------------------------------------------------------------------------

    private async Task<ExternalCollectionData> FetchYouTubeAsync(ParsedExternalLink link, CancellationToken ct)
    {
        var res = new ExternalCollectionData
        {
            Service = ExternalMusicService.YouTube,
            Kind = link.Kind,
            SourceUrl = link.NormalizedUrl
        };

        try
        {
            if (link.Kind == ExternalEntityKind.Track)
            {
                var v = await _yt.Videos.GetAsync(link.Id, ct).ConfigureAwait(false);
                var cover = v.Thumbnails.OrderByDescending(t => t.Resolution.Width).FirstOrDefault()?.Url ?? "";
                var track = new Track
                {
                    Id = $"yt:{v.Id.Value}",
                    VideoId = v.Id.Value,
                    Name = v.Title,
                    Artists = [new ArtistRef { Name = v.Author.ChannelTitle }],
                    Album = new AlbumRef
                    {
                        Name = "YouTube",
                        Images = string.IsNullOrEmpty(cover) ? [] : [new MediaImage { Url = cover, Width = 480, Height = 360 }]
                    },
                    DurationMs = (int)(v.Duration?.TotalMilliseconds ?? 0)
                };
                res.Name = v.Title;
                res.CoverUrl = cover;
                res.Tracks.Add(ToExternalTrack(track));
                return res;
            }

            if (link.Kind == ExternalEntityKind.Album &&
                (link.Id.StartsWith("MPRE", StringComparison.Ordinal) || link.Id.StartsWith("OLAK", StringComparison.Ordinal)))
            {
                var alb = await _ytm.GetAlbumAsync(link.Id, ct).ConfigureAwait(false);
                if (alb != null && alb.Tracks.Count > 0)
                {
                    res.Name = alb.Name;
                    res.CoverUrl = MediaImage.Pick(alb.Images, 500)?.Url ?? "";
                    foreach (var t in alb.Tracks) res.Tracks.Add(ToExternalTrack(t));
                    return res;
                }
            }

            bool preferYtm = link.NormalizedUrl.Contains("music.youtube.com", StringComparison.OrdinalIgnoreCase)
                          || link.Id.StartsWith("VL", StringComparison.Ordinal)
                          || link.Id.StartsWith("OLAK", StringComparison.Ordinal);

            if (preferYtm)
            {
                var pl = await _ytm.GetPlaylistAsync(link.Id, ct).ConfigureAwait(false);
                if (pl != null && pl.Tracks.Count > 0)
                {
                    for (int page = 0; page < 15 && !string.IsNullOrEmpty(pl.ContinuationToken); page++)
                    {
                        ct.ThrowIfCancellationRequested();
                        var more = await _ytm.GetPlaylistMoreAsync(pl, ct).ConfigureAwait(false);
                        if (more == null) break;
                    }
                    res.Name = pl.Name;
                    res.Description = pl.Description;
                    res.CoverUrl = MediaImage.Pick(pl.Images, 500)?.Url ?? "";
                    foreach (var t in pl.Tracks) res.Tracks.Add(ToExternalTrack(t));
                    return res;
                }
            }

            var ytPlId = link.Id.StartsWith("VL", StringComparison.Ordinal) ? link.Id[2..] : link.Id;
            var ytPl = await _yt.Playlists.GetAsync(ytPlId, ct).ConfigureAwait(false);
            res.Name = ytPl.Title;
            res.Description = ytPl.Description;
            res.CoverUrl = ytPl.Thumbnails.OrderByDescending(t => t.Resolution.Width).FirstOrDefault()?.Url ?? "";

            await foreach (var v in _yt.Playlists.GetVideosAsync(ytPlId, ct).ConfigureAwait(false))
            {
                var thumb = v.Thumbnails.OrderByDescending(t => t.Resolution.Width).FirstOrDefault()?.Url ?? "";
                var track = new Track
                {
                    Id = $"yt:{v.Id.Value}",
                    VideoId = v.Id.Value,
                    Name = v.Title,
                    Artists = [new ArtistRef { Name = v.Author.ChannelTitle }],
                    Album = new AlbumRef
                    {
                        Name = res.Name,
                        Images = string.IsNullOrEmpty(thumb) ? [] : [new MediaImage { Url = thumb, Width = 480, Height = 360 }]
                    },
                    DurationMs = (int)(v.Duration?.TotalMilliseconds ?? 0)
                };
                res.Tracks.Add(ToExternalTrack(track));
                if (res.Tracks.Count >= 2000) { res.Partial = true; break; }
            }

            if (string.IsNullOrEmpty(res.CoverUrl) && res.Tracks.Count > 0)
                res.CoverUrl = res.Tracks[0].CoverUrl;
        }
        catch (OperationCanceledException) { throw; }
        catch (Exception ex)
        {
            res.Error = $"YouTube import failed: {ex.Message}";
            res.Partial = res.Tracks.Count > 0;
        }
        return res;
    }

    private static ExternalTrack ToExternalTrack(Track t) => new()
    {
        Id = t.Id,
        Title = t.Name,
        Artist = t.ArtistLine,
        Artists = t.Artists.Select(a => a.Name).Where(n => !string.IsNullOrWhiteSpace(n)).ToList(),
        Album = t.Album.Name,
        DurationMs = t.DurationMs,
        Year = t.Year,
        ExplicitContent = t.ExplicitContent,
        CoverUrl = MediaImage.Pick(t.Album.Images, 500)?.Url ?? "",
        DirectTrack = t
    };

    // ---- Deezer (with shortlink redirect resolution) ------------------------------------------------------

    private async Task<ExternalCollectionData> FetchDeezerAsync(ParsedExternalLink link, CancellationToken ct)
    {
        var res = new ExternalCollectionData
        {
            Service = ExternalMusicService.Deezer,
            Kind = link.Kind,
            SourceUrl = link.NormalizedUrl
        };

        try
        {
            var resolved = link;
            if (resolved.Kind == ExternalEntityKind.Unknown || string.IsNullOrEmpty(resolved.Id))
            {
                resolved = await ResolveDeezerShortlinkAsync(link.NormalizedUrl, ct).ConfigureAwait(false);
                if (resolved == null || resolved.Kind == ExternalEntityKind.Unknown || string.IsNullOrEmpty(resolved.Id))
                {
                    res.Error = "Could not resolve Deezer link target.";
                    return res;
                }
                res.Kind = resolved.Kind;
                res.SourceUrl = resolved.NormalizedUrl;
            }

            if (resolved.Kind == ExternalEntityKind.Track)
            {
                var json = await FetchStringAsync($"https://api.deezer.com/track/{resolved.Id}", ct).ConfigureAwait(false);
                using var doc = JsonDocument.Parse(json);
                var tr = ParseDeezerTrack(doc.RootElement);
                if (tr != null)
                {
                    res.Name = tr.Title;
                    res.CoverUrl = tr.CoverUrl;
                    res.Tracks.Add(tr);
                }
                return res;
            }

            if (resolved.Kind == ExternalEntityKind.Album)
            {
                var json = await FetchStringAsync($"https://api.deezer.com/album/{resolved.Id}", ct).ConfigureAwait(false);
                using var doc = JsonDocument.Parse(json);
                var root = doc.RootElement;
                res.Name = Str(root, "title");
                res.CoverUrl = FirstNonEmpty(Str(root, "cover_xl"), Str(root, "cover_big"), Str(root, "cover_medium"));
                string albArtist = root.TryGetProperty("artist", out var aEl) ? Str(aEl, "name") : "";
                int year = ParseYear(Str(root, "release_date"));

                if (root.TryGetProperty("tracks", out var tracksObj) && tracksObj.TryGetProperty("data", out var data))
                {
                    foreach (var item in data.EnumerateArray())
                    {
                        var tr = ParseDeezerTrack(item, res.Name, albArtist, res.CoverUrl, year);
                        if (tr != null) res.Tracks.Add(tr);
                    }
                }

                int total = Int(root, "nb_tracks");
                if (total > res.Tracks.Count)
                {
                    await PaginateDeezerTracksAsync(
                        $"https://api.deezer.com/album/{resolved.Id}/tracks?index={res.Tracks.Count}&limit=100",
                        res.Tracks, res.Name, albArtist, res.CoverUrl, year, ct).ConfigureAwait(false);
                }
                return res;
            }

            // Playlist
            {
                var json = await FetchStringAsync($"https://api.deezer.com/playlist/{resolved.Id}", ct).ConfigureAwait(false);
                using var doc = JsonDocument.Parse(json);
                var root = doc.RootElement;
                if (root.TryGetProperty("error", out var err))
                {
                    res.Error = Str(err, "message");
                    return res;
                }

                res.Name = Str(root, "title");
                res.Description = Str(root, "description");
                res.CoverUrl = FirstNonEmpty(Str(root, "picture_xl"), Str(root, "picture_big"), Str(root, "picture_medium"));

                string? nextUrl = null;
                if (root.TryGetProperty("tracks", out var tracksObj))
                {
                    if (tracksObj.TryGetProperty("data", out var data))
                    {
                        foreach (var item in data.EnumerateArray())
                        {
                            var tr = ParseDeezerTrack(item);
                            if (tr != null) res.Tracks.Add(tr);
                        }
                    }
                    nextUrl = Str(tracksObj, "next");
                }

                if (!string.IsNullOrEmpty(nextUrl))
                    await PaginateDeezerTracksAsync(nextUrl, res.Tracks, "", "", "", 0, ct).ConfigureAwait(false);
            }
        }
        catch (OperationCanceledException) { throw; }
        catch (Exception ex)
        {
            res.Error = $"Deezer import failed: {ex.Message}";
            res.Partial = res.Tracks.Count > 0;
        }
        return res;
    }

    private async Task PaginateDeezerTracksAsync(
        string firstNextUrl,
        List<ExternalTrack> dest,
        string fallbackAlbum,
        string fallbackArtist,
        string fallbackCover,
        int fallbackYear,
        CancellationToken ct)
    {
        string? url = firstNextUrl;
        for (int page = 0; page < 40 && !string.IsNullOrEmpty(url); page++)
        {
            ct.ThrowIfCancellationRequested();
            var json = await FetchStringAsync(url, ct).ConfigureAwait(false);
            using var doc = JsonDocument.Parse(json);
            var root = doc.RootElement;
            if (!root.TryGetProperty("data", out var data) || data.ValueKind != JsonValueKind.Array || data.GetArrayLength() == 0)
                break;

            foreach (var item in data.EnumerateArray())
            {
                var tr = ParseDeezerTrack(item, fallbackAlbum, fallbackArtist, fallbackCover, fallbackYear);
                if (tr != null) dest.Add(tr);
            }
            url = Str(root, "next");
        }
    }

    private async Task<ParsedExternalLink?> ResolveDeezerShortlinkAsync(string url, CancellationToken ct)
    {
        using var req = new HttpRequestMessage(HttpMethod.Get, url);
        req.Headers.TryAddWithoutValidation("User-Agent", BrowserUa);
        using var resp = await HttpHelper.NeutralClient.SendAsync(req, ct).ConfigureAwait(false);

        var finalUri = resp.RequestMessage?.RequestUri?.AbsoluteUri;
        if (!string.IsNullOrEmpty(finalUri))
        {
            var mFinal = DeezerPathRx.Match(finalUri);
            if (mFinal.Success)
            {
                return new ParsedExternalLink(
                    ExternalMusicService.Deezer,
                    ParseEntityKind(mFinal.Groups[1].Value),
                    mFinal.Groups[2].Value,
                    "",
                    finalUri);
            }
        }

        var html = await resp.Content.ReadAsStringAsync(ct).ConfigureAwait(false);
        var patterns = new[]
        {
            @"<link[^>]+rel\s*=\s*[""']canonical[""'][^>]+href\s*=\s*[""']([^""']+)[""']",
            @"<meta[^>]+property\s*=\s*[""']og:url[""'][^>]+content\s*=\s*[""']([^""']+)[""']",
            @"<meta[^>]+http-equiv\s*=\s*[""']refresh[""'][^>]+content\s*=\s*[""'][^""']*url=([^""'\s;]+)",
            @"(https?://(?:www\.)?deezer\.com/(?:[a-z]{2}/)?(?:playlist|album|track)/\d+)"
        };

        foreach (var pat in patterns)
        {
            var m = Regex.Match(html, pat, RegexOptions.IgnoreCase);
            if (m.Success)
            {
                var candidate = WebUtility.HtmlDecode(m.Groups[1].Value);
                var dm = DeezerPathRx.Match(candidate);
                if (dm.Success)
                {
                    return new ParsedExternalLink(
                        ExternalMusicService.Deezer,
                        ParseEntityKind(dm.Groups[1].Value),
                        dm.Groups[2].Value,
                        "",
                        candidate);
                }
            }
        }
        return null;
    }

    private static ExternalTrack? ParseDeezerTrack(
        JsonElement el,
        string fallbackAlbum = "",
        string fallbackArtist = "",
        string fallbackCover = "",
        int fallbackYear = 0)
    {
        var title = Str(el, "title");
        if (string.IsNullOrWhiteSpace(title)) return null;

        var artists = new List<string>();
        if (el.TryGetProperty("contributors", out var contribs) && contribs.ValueKind == JsonValueKind.Array)
        {
            foreach (var c in contribs.EnumerateArray())
            {
                var cn = Str(c, "name");
                if (!string.IsNullOrWhiteSpace(cn) && !artists.Contains(cn, StringComparer.OrdinalIgnoreCase))
                    artists.Add(cn);
            }
        }
        if (el.TryGetProperty("artist", out var art))
        {
            var an = Str(art, "name");
            if (!string.IsNullOrWhiteSpace(an) && !artists.Contains(an, StringComparer.OrdinalIgnoreCase))
                artists.Insert(0, an);
        }
        if (artists.Count == 0 && !string.IsNullOrWhiteSpace(fallbackArtist))
            artists.Add(fallbackArtist);

        string albumName = fallbackAlbum;
        string cover = fallbackCover;
        if (el.TryGetProperty("album", out var alb) && alb.ValueKind == JsonValueKind.Object)
        {
            var an = Str(alb, "title");
            if (!string.IsNullOrEmpty(an)) albumName = an;
            var cv = FirstNonEmpty(Str(alb, "cover_xl"), Str(alb, "cover_big"), Str(alb, "cover_medium"));
            if (!string.IsNullOrEmpty(cv)) cover = cv;
        }

        int durSec = Int(el, "duration");
        int yr = ParseYear(Str(el, "release_date"));
        if (yr <= 0) yr = fallbackYear;

        return new ExternalTrack
        {
            Id = $"dz:{LongStr(el, "id")}",
            Title = title,
            Artist = artists.Count > 0 ? string.Join(", ", artists) : "",
            Artists = artists,
            Album = albumName,
            DurationMs = durSec > 0 ? durSec * 1000 : 0,
            Isrc = Str(el, "isrc"),
            Year = yr,
            ExplicitContent = el.TryGetProperty("explicit_lyrics", out var exp) && exp.ValueKind == JsonValueKind.True,
            CoverUrl = cover
        };
    }

    // ---- Apple Music (WebPlayKid JWT + amp-api + serialized-server-data HTML fallback) ---------------------

    private async Task<ExternalCollectionData> FetchAppleMusicAsync(ParsedExternalLink link, CancellationToken ct)
    {
        var res = new ExternalCollectionData
        {
            Service = ExternalMusicService.AppleMusic,
            Kind = link.Kind,
            SourceUrl = link.NormalizedUrl
        };

        try
        {
            var html = await FetchStringAsync(link.NormalizedUrl, ct).ConfigureAwait(false);

            // 1. Primary path: WebPlayKid JWT -> amp-api.music.apple.com
            var jwt = await EnsureAppleJwtAsync(html, forceRefresh: false, ct).ConfigureAwait(false);
            if (!string.IsNullOrEmpty(jwt))
            {
                bool ok = await TryFetchAppleAmpApiAsync(link, jwt, res, ct).ConfigureAwait(false);
                if (!ok && res.Tracks.Count == 0)
                {
                    // Token may have just rotated; re-scrape once
                    jwt = await EnsureAppleJwtAsync(html, forceRefresh: true, ct).ConfigureAwait(false);
                    if (!string.IsNullOrEmpty(jwt))
                        ok = await TryFetchAppleAmpApiAsync(link, jwt, res, ct).ConfigureAwait(false);
                }
                if (ok && res.Tracks.Count > 0)
                    return res;
            }

            // 2. Fallback path: HTML <script id="serialized-server-data"> (up to 300 songs)
            if (ParseAppleSerializedServerData(html, res))
                return res;

            if (res.Tracks.Count == 0 && string.IsNullOrEmpty(res.Error))
                res.Error = "Could not extract Apple Music tracks from amp-api or serialized page data.";
        }
        catch (OperationCanceledException) { throw; }
        catch (Exception ex)
        {
            res.Error = $"Apple Music import failed: {ex.Message}";
            res.Partial = res.Tracks.Count > 0;
        }
        return res;
    }

    private async Task<string?> EnsureAppleJwtAsync(string pageHtml, bool forceRefresh, CancellationToken ct)
    {
        long now = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
        await _appleAuthLock.WaitAsync(ct).ConfigureAwait(false);
        try
        {
            if (!forceRefresh && !string.IsNullOrEmpty(_appleJwt) && _appleJwtExpUnix > now + 120)
                return _appleJwt;

            var bundleMatches = Regex.Matches(pageHtml, @"(/assets/index[^""'\s<>]+\.js)", RegexOptions.IgnoreCase)
                .Select(m => "https://music.apple.com" + m.Groups[1].Value)
                .Distinct(StringComparer.Ordinal)
                .Take(4)
                .ToList();

            foreach (var jsUrl in bundleMatches)
            {
                try
                {
                    var js = await FetchStringAsync(jsUrl, ct).ConfigureAwait(false);
                    // Prefer JWT located near WebPlayKid or developerToken
                    var wpkMatch = Regex.Match(js, @"WebPlayKid.{0,400}?(eyJ[A-Za-z0-9_\-]{10,}\.[A-Za-z0-9_\-]{10,}\.[A-Za-z0-9_\-]{10,})", RegexOptions.Singleline);
                    var token = wpkMatch.Success ? wpkMatch.Groups[1].Value : null;

                    if (string.IsNullOrEmpty(token))
                    {
                        foreach (Match jm in JwtRx.Matches(js))
                        {
                            long exp = ReadJwtExpiry(jm.Value);
                            if (exp > now) { token = jm.Value; break; }
                        }
                    }

                    if (!string.IsNullOrEmpty(token))
                    {
                        _appleJwt = token;
                        long exp = ReadJwtExpiry(token);
                        _appleJwtExpUnix = exp > now ? exp : now + 3600;
                        return _appleJwt;
                    }
                }
                catch { }
            }
            return null;
        }
        finally
        {
            _appleAuthLock.Release();
        }
    }

    private async Task<bool> TryFetchAppleAmpApiAsync(
        ParsedExternalLink link, string jwt, ExternalCollectionData res, CancellationToken ct)
    {
        string store = string.IsNullOrEmpty(link.Storefront) ? "us" : link.Storefront;
        string endpoint = link.Kind switch
        {
            ExternalEntityKind.Track => $"https://amp-api.music.apple.com/v1/catalog/{store}/songs/{Uri.EscapeDataString(link.Id)}",
            ExternalEntityKind.Album => $"https://amp-api.music.apple.com/v1/catalog/{store}/albums/{Uri.EscapeDataString(link.Id)}?include=tracks",
            _ => $"https://amp-api.music.apple.com/v1/catalog/{store}/playlists/{Uri.EscapeDataString(link.Id)}?include=tracks"
        };

        using var req = BuildAppleApiRequest(endpoint, jwt);
        using var resp = await HttpHelper.NeutralClient.SendAsync(req, ct).ConfigureAwait(false);
        if (!resp.IsSuccessStatusCode) return false;

        var json = await resp.Content.ReadAsStringAsync(ct).ConfigureAwait(false);
        using var doc = JsonDocument.Parse(json);
        if (!doc.RootElement.TryGetProperty("data", out var data) || data.ValueKind != JsonValueKind.Array || data.GetArrayLength() == 0)
            return false;

        var item = data[0];
        var attr = item.TryGetProperty("attributes", out var aEl) ? aEl : default;
        res.Name = Str(attr, "name");
        if (attr.ValueKind == JsonValueKind.Object && attr.TryGetProperty("description", out var descEl))
            res.Description = descEl.ValueKind == JsonValueKind.Object ? Str(descEl, "standard") : (descEl.GetString() ?? "");
        if (attr.ValueKind == JsonValueKind.Object && attr.TryGetProperty("artwork", out var artEl))
            res.CoverUrl = FormatAppleArtwork(Str(artEl, "url"));

        if (link.Kind == ExternalEntityKind.Track)
        {
            var tr = ParseAppleSongNode(item, res.CoverUrl);
            if (tr != null) res.Tracks.Add(tr);
            return res.Tracks.Count > 0;
        }

        string? nextPath = null;
        if (item.TryGetProperty("relationships", out var rels) && rels.TryGetProperty("tracks", out var trRel))
        {
            if (trRel.TryGetProperty("data", out var trData) && trData.ValueKind == JsonValueKind.Array)
            {
                foreach (var node in trData.EnumerateArray())
                {
                    var tr = ParseAppleSongNode(node, res.CoverUrl);
                    if (tr != null) res.Tracks.Add(tr);
                }
            }
            nextPath = Str(trRel, "next");
        }

        for (int page = 0; page < 40 && !string.IsNullOrEmpty(nextPath); page++)
        {
            ct.ThrowIfCancellationRequested();
            var nextUrl = nextPath.StartsWith("http", StringComparison.OrdinalIgnoreCase)
                ? nextPath
                : "https://amp-api.music.apple.com" + nextPath;
            using var nreq = BuildAppleApiRequest(nextUrl, jwt);
            using var nresp = await HttpHelper.NeutralClient.SendAsync(nreq, ct).ConfigureAwait(false);
            if (!nresp.IsSuccessStatusCode) { res.Partial = true; break; }

            using var ndoc = JsonDocument.Parse(await nresp.Content.ReadAsStringAsync(ct).ConfigureAwait(false));
            if (ndoc.RootElement.TryGetProperty("data", out var ndata) && ndata.ValueKind == JsonValueKind.Array)
            {
                foreach (var node in ndata.EnumerateArray())
                {
                    var tr = ParseAppleSongNode(node, res.CoverUrl);
                    if (tr != null) res.Tracks.Add(tr);
                }
            }
            nextPath = Str(ndoc.RootElement, "next");
        }

        return res.Tracks.Count > 0;
    }

    private static HttpRequestMessage BuildAppleApiRequest(string url, string jwt)
    {
        var req = new HttpRequestMessage(HttpMethod.Get, url);
        req.Headers.Authorization = new AuthenticationHeaderValue("Bearer", jwt);
        req.Headers.TryAddWithoutValidation("User-Agent", BrowserUa);
        req.Headers.TryAddWithoutValidation("Origin", "https://music.apple.com");
        req.Headers.TryAddWithoutValidation("Referer", "https://music.apple.com/");
        return req;
    }

    private static ExternalTrack? ParseAppleSongNode(JsonElement node, string fallbackCover)
    {
        if (!node.TryGetProperty("attributes", out var attr) || attr.ValueKind != JsonValueKind.Object) return null;
        var title = Str(attr, "name");
        if (string.IsNullOrWhiteSpace(title)) return null;

        var artistLine = Str(attr, "artistName");
        var cover = attr.TryGetProperty("artwork", out var art) ? FormatAppleArtwork(Str(art, "url")) : "";
        if (string.IsNullOrEmpty(cover)) cover = fallbackCover;

        return new ExternalTrack
        {
            Id = $"am:{Str(node, "id")}",
            Title = title,
            Artist = artistLine,
            Artists = SplitArtists(artistLine),
            Album = Str(attr, "albumName"),
            DurationMs = Int(attr, "durationInMillis"),
            Isrc = Str(attr, "isrc"),
            Year = ParseYear(Str(attr, "releaseDate")),
            ExplicitContent = Str(attr, "contentRating").Equals("explicit", StringComparison.OrdinalIgnoreCase),
            CoverUrl = cover
        };
    }

    private static bool ParseAppleSerializedServerData(string html, ExternalCollectionData res)
    {
        var m = Regex.Match(
            html,
            @"<script[^>]*id\s*=\s*[""']serialized-server-data[""'][^>]*>(.*?)</script>",
            RegexOptions.IgnoreCase | RegexOptions.Singleline);
        if (!m.Success) return false;

        try
        {
            using var doc = JsonDocument.Parse(m.Groups[1].Value);
            var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);

            void Walk(JsonElement el)
            {
                if (res.Tracks.Count >= MaxAppleFallbackSongs) return;

                if (el.ValueKind == JsonValueKind.Object)
                {
                    if (string.IsNullOrEmpty(res.Name) && el.TryGetProperty("seoData", out var seo) && seo.ValueKind == JsonValueKind.Object)
                    {
                        var pageTitle = Str(seo, "pageTitle");
                        if (!string.IsNullOrEmpty(pageTitle)) res.Name = pageTitle;
                        var desc = Str(seo, "description");
                        if (!string.IsNullOrEmpty(desc)) res.Description = desc;
                        var ogImg = Str(seo, "artworkUrl");
                        if (!string.IsNullOrEmpty(ogImg)) res.CoverUrl = FormatAppleArtwork(ogImg);
                    }

                    // Track lockup node inside serialized-server-data
                    bool looksLikeTrack =
                        (Str(el, "itemKind").Equals("trackLockup", StringComparison.OrdinalIgnoreCase) ||
                         Str(el, "type").Equals("songs", StringComparison.OrdinalIgnoreCase) ||
                         (el.TryGetProperty("duration", out var dProp) && dProp.ValueKind == JsonValueKind.Number &&
                          el.TryGetProperty("title", out _) &&
                          (el.TryGetProperty("artistName", out _) || el.TryGetProperty("subtitleLinks", out _))));

                    if (looksLikeTrack)
                    {
                        var title = Str(el, "title");
                        if (string.IsNullOrEmpty(title)) title = Str(el, "name");
                        var artist = Str(el, "artistName");
                        if (string.IsNullOrEmpty(artist) && el.TryGetProperty("subtitleLinks", out var subs) && subs.ValueKind == JsonValueKind.Array)
                        {
                            artist = string.Join(", ", subs.EnumerateArray().Select(s => Str(s, "title")).Where(s => !string.IsNullOrEmpty(s)));
                        }

                        if (!string.IsNullOrWhiteSpace(title) && !string.IsNullOrWhiteSpace(artist))
                        {
                            int dur = Int(el, "duration");
                            int durMs = dur > 10_000 ? dur : (dur > 0 ? dur * 1000 : Int(el, "durationInMillis"));
                            var id = Str(el, "id");
                            var key = !string.IsNullOrEmpty(id) ? id : $"{title}|{artist}";
                            if (seen.Add(key))
                            {
                                var cover = el.TryGetProperty("artwork", out var art) ? FormatAppleArtwork(Str(art, "dictionary", "url")) : "";
                                if (string.IsNullOrEmpty(cover) && el.TryGetProperty("artwork", out var art2))
                                    cover = FormatAppleArtwork(Str(art2, "url"));

                                res.Tracks.Add(new ExternalTrack
                                {
                                    Id = string.IsNullOrEmpty(id) ? "" : $"am:{id}",
                                    Title = title,
                                    Artist = artist,
                                    Artists = SplitArtists(artist),
                                    Album = Str(el, "albumName"),
                                    DurationMs = durMs,
                                    CoverUrl = cover
                                });
                            }
                        }
                    }

                    foreach (var prop in el.EnumerateObject())
                        Walk(prop.Value);
                }
                else if (el.ValueKind == JsonValueKind.Array)
                {
                    foreach (var item in el.EnumerateArray())
                        Walk(item);
                }
            }

            Walk(doc.RootElement);
            if (res.Tracks.Count >= MaxAppleFallbackSongs) res.Partial = true;
            if (string.IsNullOrEmpty(res.Name)) res.Name = ExtractOgMeta(html, "og:title") ?? "";
            if (string.IsNullOrEmpty(res.CoverUrl)) res.CoverUrl = ExtractOgMeta(html, "og:image") ?? "";
            return res.Tracks.Count > 0;
        }
        catch
        {
            return false;
        }
    }

    private static string FormatAppleArtwork(string? urlTemplate)
    {
        if (string.IsNullOrWhiteSpace(urlTemplate)) return "";
        return urlTemplate
            .Replace("{w}", "600", StringComparison.Ordinal)
            .Replace("{h}", "600", StringComparison.Ordinal)
            .Replace("{f}", "jpg", StringComparison.Ordinal);
    }

    // ---- TIDAL (auth.tidal.com OAuth w/ web client secret scrape -> openapi.tidal.com/v2) -----------------

    private async Task<ExternalCollectionData> FetchTidalAsync(ParsedExternalLink link, CancellationToken ct)
    {
        var res = new ExternalCollectionData
        {
            Service = ExternalMusicService.Tidal,
            Kind = link.Kind,
            SourceUrl = link.NormalizedUrl
        };

        try
        {
            var token = await EnsureTidalTokenAsync(forceRefresh: false, ct).ConfigureAwait(false);
            if (!string.IsNullOrEmpty(token))
            {
                bool ok = await TryFetchTidalOpenApiAsync(link, token, res, ct).ConfigureAwait(false);
                if (!ok && res.Tracks.Count == 0)
                {
                    token = await EnsureTidalTokenAsync(forceRefresh: true, ct).ConfigureAwait(false);
                    if (!string.IsNullOrEmpty(token))
                        ok = await TryFetchTidalOpenApiAsync(link, token, res, ct).ConfigureAwait(false);
                }
                if (ok && res.Tracks.Count > 0)
                    return res;
            }

            // Fallback: HTML OpenGraph / JSON-LD metadata when OAuth client credentials are unavailable
            if (await TryFetchTidalHtmlFallbackAsync(link, res, ct).ConfigureAwait(false))
                return res;

            if (res.Tracks.Count == 0 && string.IsNullOrEmpty(res.Error))
                res.Error = "Could not authorize with TIDAL API or extract playlist tracks.";
        }
        catch (OperationCanceledException) { throw; }
        catch (Exception ex)
        {
            res.Error = $"TIDAL import failed: {ex.Message}";
            res.Partial = res.Tracks.Count > 0;
        }
        return res;
    }

    private async Task<string?> EnsureTidalTokenAsync(bool forceRefresh, CancellationToken ct)
    {
        long now = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
        await _tidalAuthLock.WaitAsync(ct).ConfigureAwait(false);
        try
        {
            if (!forceRefresh && !string.IsNullOrEmpty(_tidalBearerToken) && _tidalTokenExpUnix > now + 60)
                return _tidalBearerToken;

            if (forceRefresh || string.IsNullOrEmpty(_tidalClientId) || string.IsNullOrEmpty(_tidalClientSecret))
            {
                var scraped = await ScrapeTidalWebCredentialsAsync(ct).ConfigureAwait(false);
                if (scraped.HasValue)
                {
                    _tidalClientId = scraped.Value.ClientId;
                    _tidalClientSecret = scraped.Value.ClientSecret;
                }
            }

            if (string.IsNullOrEmpty(_tidalClientId) || string.IsNullOrEmpty(_tidalClientSecret))
                return null;

            var creds = Convert.ToBase64String(Encoding.UTF8.GetBytes($"{_tidalClientId}:{_tidalClientSecret}"));
            using var req = new HttpRequestMessage(HttpMethod.Post, "https://auth.tidal.com/v1/oauth2/token")
            {
                Content = new FormUrlEncodedContent([new KeyValuePair<string, string>("grant_type", "client_credentials")])
            };
            req.Headers.Authorization = new AuthenticationHeaderValue("Basic", creds);
            req.Headers.TryAddWithoutValidation("User-Agent", BrowserUa);

            using var resp = await HttpHelper.NeutralClient.SendAsync(req, ct).ConfigureAwait(false);
            if (!resp.IsSuccessStatusCode) return null;

            using var doc = JsonDocument.Parse(await resp.Content.ReadAsStringAsync(ct).ConfigureAwait(false));
            var tok = Str(doc.RootElement, "access_token");
            int expiresIn = Int(doc.RootElement, "expires_in");
            if (!string.IsNullOrEmpty(tok))
            {
                _tidalBearerToken = tok;
                _tidalTokenExpUnix = now + (expiresIn > 0 ? expiresIn : 3600);
                return tok;
            }
            return null;
        }
        finally
        {
            _tidalAuthLock.Release();
        }
    }

    private static async Task<(string ClientId, string ClientSecret)?> ScrapeTidalWebCredentialsAsync(CancellationToken ct)
    {
        try
        {
            var html = await FetchStringAsync("https://listen.tidal.com/", ct).ConfigureAwait(false);
            var jsUrls = Regex.Matches(html, @"(?:src|href)\s*=\s*[""']([^""']+\.js)[""']", RegexOptions.IgnoreCase)
                .Select(m => m.Groups[1].Value)
                .Select(s => s.StartsWith("http", StringComparison.OrdinalIgnoreCase) ? s
                    : "https://listen.tidal.com/" + s.TrimStart('/'))
                .Distinct(StringComparer.Ordinal)
                .Take(8)
                .ToList();

            foreach (var jsUrl in jsUrls)
            {
                try
                {
                    var js = await FetchStringAsync(jsUrl, ct).ConfigureAwait(false);
                    var mPair = Regex.Match(
                        js,
                        @"clientId\s*[:=]\s*[""']([A-Za-z0-9_\-]{10,40})[""'][^}]{0,250}?clientSecret\s*[:=]\s*[""']([A-Za-z0-9_=+\/\-]{16,80})[""']",
                        RegexOptions.Singleline);
                    if (mPair.Success)
                        return (mPair.Groups[1].Value, mPair.Groups[2].Value);

                    var mCid = Regex.Match(js, @"(?:TIDAL_CLIENT_ID|clientId)\s*[:=]\s*[""']([A-Za-z0-9_\-]{10,40})[""']");
                    var mCsec = Regex.Match(js, @"(?:TIDAL_CLIENT_SECRET|clientSecret)\s*[:=]\s*[""']([A-Za-z0-9_=+\/\-]{20,80})[""']");
                    if (mCid.Success && mCsec.Success)
                        return (mCid.Groups[1].Value, mCsec.Groups[1].Value);
                }
                catch { }
            }
        }
        catch { }
        return null;
    }

    private async Task<bool> TryFetchTidalOpenApiAsync(
        ParsedExternalLink link, string bearerToken, ExternalCollectionData res, CancellationToken ct)
    {
        string baseUrl = link.Kind switch
        {
            ExternalEntityKind.Track => $"https://openapi.tidal.com/v2/tracks/{Uri.EscapeDataString(link.Id)}?countryCode={_countryCode}&include=artists,albums",
            ExternalEntityKind.Album => $"https://openapi.tidal.com/v2/albums/{Uri.EscapeDataString(link.Id)}?countryCode={_countryCode}&include=items,artists,coverArt",
            _ => $"https://openapi.tidal.com/v2/playlists/{Uri.EscapeDataString(link.Id)}?countryCode={_countryCode}&include=items,coverArt,owners"
        };

        using var req = BuildTidalRequest(baseUrl, bearerToken);
        using var resp = await HttpHelper.NeutralClient.SendAsync(req, ct).ConfigureAwait(false);
        if (!resp.IsSuccessStatusCode) return false;

        using var doc = JsonDocument.Parse(await resp.Content.ReadAsStringAsync(ct).ConfigureAwait(false));
        var root = doc.RootElement;
        if (!root.TryGetProperty("data", out var data) || data.ValueKind != JsonValueKind.Object)
            return false;

        var included = IndexJsonApiIncluded(root);
        var attr = data.TryGetProperty("attributes", out var aEl) ? aEl : default;
        res.Name = FirstNonEmpty(Str(attr, "name"), Str(attr, "title"));
        res.Description = Str(attr, "description");
        res.CoverUrl = ResolveTidalArtworkFromRelationships(data, included);

        if (link.Kind == ExternalEntityKind.Track)
        {
            var tr = ParseTidalTrackNode(data, included, res.CoverUrl);
            if (tr != null) res.Tracks.Add(tr);
            return res.Tracks.Count > 0;
        }

        string? nextUrl = null;
        if (data.TryGetProperty("relationships", out var rels) && rels.TryGetProperty("items", out var itemsRel))
        {
            AppendTidalRelationshipTracks(itemsRel, included, res);
            if (itemsRel.TryGetProperty("links", out var links))
                nextUrl = Str(links, "next");
        }

        for (int page = 0; page < 40 && !string.IsNullOrEmpty(nextUrl); page++)
        {
            ct.ThrowIfCancellationRequested();
            var fullNext = nextUrl.StartsWith("http", StringComparison.OrdinalIgnoreCase)
                ? nextUrl
                : "https://openapi.tidal.com/v2" + (nextUrl.StartsWith('/') ? nextUrl : "/" + nextUrl);
            if (!fullNext.Contains("include=", StringComparison.OrdinalIgnoreCase))
                fullNext += (fullNext.Contains('?') ? "&" : "?") + "include=items,artists,albums";

            using var nreq = BuildTidalRequest(fullNext, bearerToken);
            using var nresp = await HttpHelper.NeutralClient.SendAsync(nreq, ct).ConfigureAwait(false);
            if (!nresp.IsSuccessStatusCode) { res.Partial = true; break; }

            using var ndoc = JsonDocument.Parse(await nresp.Content.ReadAsStringAsync(ct).ConfigureAwait(false));
            var nIncluded = IndexJsonApiIncluded(ndoc.RootElement);
            foreach (var kv in nIncluded) included[kv.Key] = kv.Value;

            AppendTidalRelationshipTracks(ndoc.RootElement, included, res);
            nextUrl = ndoc.RootElement.TryGetProperty("links", out var nl) ? Str(nl, "next") : null;
        }

        return res.Tracks.Count > 0;
    }

    private static HttpRequestMessage BuildTidalRequest(string url, string token)
    {
        var req = new HttpRequestMessage(HttpMethod.Get, url);
        req.Headers.Authorization = new AuthenticationHeaderValue("Bearer", token);
        req.Headers.TryAddWithoutValidation("Accept", "application/vnd.api+json");
        req.Headers.TryAddWithoutValidation("User-Agent", BrowserUa);
        return req;
    }

    private static Dictionary<string, JsonElement> IndexJsonApiIncluded(JsonElement root)
    {
        var map = new Dictionary<string, JsonElement>(StringComparer.OrdinalIgnoreCase);
        if (root.TryGetProperty("included", out var inc) && inc.ValueKind == JsonValueKind.Array)
        {
            foreach (var item in inc.EnumerateArray())
            {
                var type = Str(item, "type");
                var id = Str(item, "id");
                if (!string.IsNullOrEmpty(type) && !string.IsNullOrEmpty(id))
                    map[$"{type}:{id}"] = item.Clone();
            }
        }
        return map;
    }

    private static void AppendTidalRelationshipTracks(
        JsonElement container, Dictionary<string, JsonElement> included, ExternalCollectionData res)
    {
        if (!container.TryGetProperty("data", out var dataArr) || dataArr.ValueKind != JsonValueKind.Array) return;
        foreach (var itemRef in dataArr.EnumerateArray())
        {
            var type = Str(itemRef, "type");
            var id = Str(itemRef, "id");
            if (string.IsNullOrEmpty(id)) continue;

            if (included.TryGetValue($"{type}:{id}", out var node) || included.TryGetValue($"tracks:{id}", out node))
            {
                var tr = ParseTidalTrackNode(node, included, res.CoverUrl);
                if (tr != null) res.Tracks.Add(tr);
            }
        }
    }

    private static ExternalTrack? ParseTidalTrackNode(
        JsonElement node, Dictionary<string, JsonElement> included, string fallbackCover)
    {
        if (!node.TryGetProperty("attributes", out var attr) || attr.ValueKind != JsonValueKind.Object) return null;
        var title = Str(attr, "title");
        if (string.IsNullOrWhiteSpace(title)) return null;

        var artists = new List<string>();
        string albumName = "";
        string cover = fallbackCover;

        if (node.TryGetProperty("relationships", out var rels) && rels.ValueKind == JsonValueKind.Object)
        {
            if (rels.TryGetProperty("artists", out var aRel) && aRel.TryGetProperty("data", out var aData) && aData.ValueKind == JsonValueKind.Array)
            {
                foreach (var ar in aData.EnumerateArray())
                {
                    var key = $"{Str(ar, "type")}:{Str(ar, "id")}";
                    if (included.TryGetValue(key, out var aNode) && aNode.TryGetProperty("attributes", out var aa))
                    {
                        var nm = Str(aa, "name");
                        if (!string.IsNullOrWhiteSpace(nm) && !artists.Contains(nm, StringComparer.OrdinalIgnoreCase))
                            artists.Add(nm);
                    }
                }
            }
            if (rels.TryGetProperty("albums", out var alRel) && alRel.TryGetProperty("data", out var alData) && alData.ValueKind == JsonValueKind.Array)
            {
                foreach (var al in alData.EnumerateArray())
                {
                    var key = $"{Str(al, "type")}:{Str(al, "id")}";
                    if (included.TryGetValue(key, out var alNode))
                    {
                        if (alNode.TryGetProperty("attributes", out var ala))
                            albumName = Str(ala, "title");
                        var c = ResolveTidalArtworkFromRelationships(alNode, included);
                        if (!string.IsNullOrEmpty(c)) cover = c;
                        break;
                    }
                }
            }
        }

        return new ExternalTrack
        {
            Id = $"tidal:{Str(node, "id")}",
            Title = title,
            Artist = string.Join(", ", artists),
            Artists = artists,
            Album = albumName,
            DurationMs = ParseIso8601DurationMs(Str(attr, "duration")),
            Isrc = Str(attr, "isrc"),
            ExplicitContent = attr.TryGetProperty("explicit", out var exp) && exp.ValueKind == JsonValueKind.True,
            CoverUrl = cover
        };
    }

    private static string ResolveTidalArtworkFromRelationships(
        JsonElement node, Dictionary<string, JsonElement> included)
    {
        if (!node.TryGetProperty("relationships", out var rels)) return "";
        if (!rels.TryGetProperty("coverArt", out var ca) || !ca.TryGetProperty("data", out var data) || data.ValueKind != JsonValueKind.Array)
            return "";

        foreach (var item in data.EnumerateArray())
        {
            var key = $"{Str(item, "type")}:{Str(item, "id")}";
            if (!included.TryGetValue(key, out var artNode) || !artNode.TryGetProperty("attributes", out var attr))
                continue;
            if (attr.TryGetProperty("files", out var files) && files.ValueKind == JsonValueKind.Array)
            {
                string bestUrl = "";
                int bestW = -1;
                foreach (var f in files.EnumerateArray())
                {
                    var href = Str(f, "href");
                    int w = f.TryGetProperty("meta", out var meta) ? Int(meta, "width") : 0;
                    if (!string.IsNullOrEmpty(href) && w > bestW)
                    {
                        bestW = w;
                        bestUrl = href;
                    }
                }
                if (!string.IsNullOrEmpty(bestUrl)) return bestUrl;
            }
        }
        return "";
    }

    private static async Task<bool> TryFetchTidalHtmlFallbackAsync(
        ParsedExternalLink link, ExternalCollectionData res, CancellationToken ct)
    {
        try
        {
            var html = await FetchStringAsync(link.NormalizedUrl, ct).ConfigureAwait(false);
            res.Name = FirstNonEmpty(res.Name, ExtractOgMeta(html, "og:title") ?? "");
            res.Description = FirstNonEmpty(res.Description, ExtractOgMeta(html, "og:description") ?? "");
            res.CoverUrl = FirstNonEmpty(res.CoverUrl, ExtractOgMeta(html, "og:image") ?? "");

            foreach (Match m in Regex.Matches(html, @"<script[^>]*type\s*=\s*[""']application/ld\+json[""'][^>]*>(.*?)</script>", RegexOptions.IgnoreCase | RegexOptions.Singleline))
            {
                using var doc = JsonDocument.Parse(m.Groups[1].Value);
                var root = doc.RootElement;
                if (root.TryGetProperty("track", out var tracksEl) && tracksEl.ValueKind == JsonValueKind.Array)
                {
                    foreach (var t in tracksEl.EnumerateArray())
                    {
                        var title = Str(t, "name");
                        var artist = t.TryGetProperty("byArtist", out var ba)
                            ? (ba.ValueKind == JsonValueKind.Array && ba.GetArrayLength() > 0 ? Str(ba[0], "name") : Str(ba, "name"))
                            : "";
                        if (!string.IsNullOrWhiteSpace(title))
                        {
                            res.Tracks.Add(new ExternalTrack
                            {
                                Title = title,
                                Artist = artist,
                                Artists = SplitArtists(artist),
                                DurationMs = ParseIso8601DurationMs(Str(t, "duration"))
                            });
                        }
                    }
                }
            }
            return res.Tracks.Count > 0;
        }
        catch
        {
            return false;
        }
    }

    // ---- Cover Download & Square JPEG Hook ---------------------------------------------------------------

    public static async Task<byte[]?> DownloadAndEncodeCoverAsync(
        string? coverUrl,
        Func<byte[], byte[]?>? encodeSquareJpeg = null,
        CancellationToken ct = default)
    {
        if (string.IsNullOrWhiteSpace(coverUrl)) return null;
        if (!Uri.TryCreate(coverUrl.Trim(), UriKind.Absolute, out var uri) ||
            (uri.Scheme != Uri.UriSchemeHttp && uri.Scheme != Uri.UriSchemeHttps))
            return null;

        try
        {
            using var req = new HttpRequestMessage(HttpMethod.Get, uri);
            req.Headers.TryAddWithoutValidation("User-Agent", BrowserUa);
            using var resp = await HttpHelper.NeutralClient.SendAsync(req, HttpCompletionOption.ResponseHeadersRead, ct).ConfigureAwait(false);
            if (!resp.IsSuccessStatusCode) return null;
            if (resp.Content.Headers.ContentLength is > MaxCoverBytes) return null;

            var bytes = await resp.Content.ReadAsByteArrayAsync(ct).ConfigureAwait(false);
            if (bytes.Length == 0 || bytes.Length > MaxCoverBytes || !LooksLikeImage(bytes))
                return null;

            if (encodeSquareJpeg != null)
            {
                try
                {
                    var encoded = encodeSquareJpeg(bytes);
                    if (encoded is { Length: > 0 }) return encoded;
                }
                catch { }
            }

            // Without a custom SkiaSharp encoder, pass through JPEG bytes as-is
            return IsJpeg(bytes) ? bytes : null;
        }
        catch (OperationCanceledException) { throw; }
        catch
        {
            return null;
        }
    }

    private static bool IsJpeg(byte[] b) =>
        b.Length >= 3 && b[0] == 0xFF && b[1] == 0xD8 && b[2] == 0xFF;

    private static bool LooksLikeImage(byte[] b)
    {
        if (IsJpeg(b)) return true;
        if (b.Length >= 4 && b[0] == 0x89 && b[1] == 0x50 && b[2] == 0x4E && b[3] == 0x47) return true; // PNG
        if (b.Length >= 12 && b[0] == 'R' && b[1] == 'I' && b[2] == 'F' && b[3] == 'F' &&
            b[8] == 'W' && b[9] == 'E' && b[10] == 'B' && b[11] == 'P') return true; // WebP
        if (b.Length >= 3 && b[0] == 'G' && b[1] == 'I' && b[2] == 'F') return true; // GIF
        if (b.Length >= 2 && b[0] == 'B' && b[1] == 'M') return true; // BMP
        return false;
    }

    // ---- Shared Utilities ---------------------------------------------------------------------------------

    private static async Task<string> FetchStringAsync(string url, CancellationToken ct)
    {
        using var req = new HttpRequestMessage(HttpMethod.Get, url);
        req.Headers.TryAddWithoutValidation("User-Agent", BrowserUa);
        using var resp = await HttpHelper.NeutralClient.SendAsync(req, ct).ConfigureAwait(false);
        resp.EnsureSuccessStatusCode();
        return await resp.Content.ReadAsStringAsync(ct).ConfigureAwait(false);
    }

    private static Dictionary<string, string> ParseQueryString(string query)
    {
        var dict = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        if (string.IsNullOrWhiteSpace(query)) return dict;
        foreach (var pair in query.TrimStart('?').Split('&', StringSplitOptions.RemoveEmptyEntries))
        {
            int eq = pair.IndexOf('=');
            if (eq < 0)
                dict[Uri.UnescapeDataString(pair)] = "";
            else
                dict[Uri.UnescapeDataString(pair[..eq])] = Uri.UnescapeDataString(pair[(eq + 1)..].Replace('+', ' '));
        }
        return dict;
    }

    private static string? ExtractOgMeta(string html, string propertyName)
    {
        var pat = $@"<meta[^>]+(?:property|name)\s*=\s*[""']{Regex.Escape(propertyName)}[""'][^>]+content\s*=\s*[""']([^""']*)[""']";
        var m = Regex.Match(html, pat, RegexOptions.IgnoreCase);
        if (!m.Success)
        {
            pat = $@"<meta[^>]+content\s*=\s*[""']([^""']*)[""'][^>]+(?:property|name)\s*=\s*[""']{Regex.Escape(propertyName)}[""']";
            m = Regex.Match(html, pat, RegexOptions.IgnoreCase);
        }
        return m.Success ? WebUtility.HtmlDecode(m.Groups[1].Value).Trim() : null;
    }

    private static long ReadJwtExpiry(string jwt)
    {
        try
        {
            var parts = jwt.Split('.');
            if (parts.Length < 2) return 0;
            var payload = parts[1].Replace('-', '+').Replace('_', '/');
            payload = payload.PadRight(payload.Length + (4 - payload.Length % 4) % 4, '=');
            var json = Encoding.UTF8.GetString(Convert.FromBase64String(payload));
            using var doc = JsonDocument.Parse(json);
            if (doc.RootElement.TryGetProperty("exp", out var exp) && exp.ValueKind == JsonValueKind.Number)
                return exp.GetInt64();
        }
        catch { }
        return 0;
    }

    private static int ParseIso8601DurationMs(string? iso)
    {
        if (string.IsNullOrWhiteSpace(iso)) return 0;
        var m = Regex.Match(iso.Trim(), @"^PT(?:(\d+)H)?(?:(\d+)M)?(?:(\d+(?:\.\d+)?)S)?$", RegexOptions.IgnoreCase);
        if (!m.Success) return 0;
        int h = m.Groups[1].Success ? int.Parse(m.Groups[1].Value, CultureInfo.InvariantCulture) : 0;
        int min = m.Groups[2].Success ? int.Parse(m.Groups[2].Value, CultureInfo.InvariantCulture) : 0;
        double sec = m.Groups[3].Success ? double.Parse(m.Groups[3].Value, CultureInfo.InvariantCulture) : 0;
        return (int)Math.Round((h * 3600 + min * 60 + sec) * 1000.0);
    }

    private static int ParseYear(string? dateStr)
    {
        if (string.IsNullOrWhiteSpace(dateStr) || dateStr.Length < 4) return 0;
        return int.TryParse(dateStr[..4], NumberStyles.None, CultureInfo.InvariantCulture, out int yr) ? yr : 0;
    }

    private static string Str(JsonElement el, params string[] path)
    {
        var cur = el;
        foreach (var p in path)
        {
            if (cur.ValueKind != JsonValueKind.Object || !cur.TryGetProperty(p, out cur)) return "";
        }
        return cur.ValueKind == JsonValueKind.String ? (cur.GetString() ?? "") : "";
    }

    private static string LongStr(JsonElement el, string prop)
    {
        if (el.ValueKind != JsonValueKind.Object || !el.TryGetProperty(prop, out var v)) return "";
        if (v.ValueKind == JsonValueKind.Number && v.TryGetInt64(out long l)) return l.ToString(CultureInfo.InvariantCulture);
        return v.ValueKind == JsonValueKind.String ? (v.GetString() ?? "") : "";
    }

    private static int Int(JsonElement el, string prop) =>
        el.ValueKind == JsonValueKind.Object && el.TryGetProperty(prop, out var v) && v.ValueKind == JsonValueKind.Number && v.TryGetInt32(out int val)
            ? val : 0;

    private static string FirstNonEmpty(params string[] values) =>
        values.FirstOrDefault(v => !string.IsNullOrWhiteSpace(v)) ?? "";
}
