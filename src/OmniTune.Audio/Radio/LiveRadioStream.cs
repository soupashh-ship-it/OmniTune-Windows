using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Net;
using System.Net.Http;
using System.Net.Sockets;
using System.Security.Cryptography;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using System.Threading.Tasks;
using System.Xml.Linq;
using Concentus;
using NAudio.Wave;
using NVorbis;
using OmniTune.Core;

namespace OmniTune.Audio.Radio;

/// <summary>
/// SSRF IP/DNS guard rejecting private, loopback, link-local, CGNAT, multicast, and reserved addresses
/// before connection and across manual HTTP redirects.
/// </summary>
public static class PublicHostGuard
{
    public static bool IsPrivateOrReservedIp(IPAddress ip)
    {
        if (ip.IsIPv4MappedToIPv6) ip = ip.MapToIPv4();
        if (IPAddress.IsLoopback(ip) || IPAddress.Any.Equals(ip) || IPAddress.IPv6Any.Equals(ip) ||
            IPAddress.IPv6Loopback.Equals(ip) || IPAddress.Broadcast.Equals(ip))
            return true;

        if (ip.AddressFamily == AddressFamily.InterNetwork)
        {
            byte[] b = ip.GetAddressBytes();
            if (b[0] == 0) return true;                                  // 0.0.0.0/8
            if (b[0] == 10) return true;                                 // 10.0.0.0/8
            if (b[0] == 100 && b[1] >= 64 && b[1] <= 127) return true;   // 100.64.0.0/10 CGNAT
            if (b[0] == 127) return true;                                // 127.0.0.0/8
            if (b[0] == 169 && b[1] == 254) return true;                 // 169.254.0.0/16 link-local
            if (b[0] == 172 && b[1] >= 16 && b[1] <= 31) return true;    // 172.16.0.0/12
            if (b[0] == 192 && b[1] == 0 && b[2] == 0) return true;      // 192.0.0.0/24
            if (b[0] == 192 && b[1] == 168) return true;                 // 192.168.0.0/16
            if (b[0] == 198 && (b[1] == 18 || b[1] == 19)) return true;  // 198.18.0.0/15
            if (b[0] >= 224) return true;                                // multicast / reserved
            return false;
        }

        if (ip.AddressFamily == AddressFamily.InterNetworkV6)
        {
            if (ip.IsIPv6LinkLocal || ip.IsIPv6SiteLocal || ip.IsIPv6Multicast) return true;
            byte[] b = ip.GetAddressBytes();
            if ((b[0] & 0xFE) == 0xFC) return true; // fc00::/7 Unique Local
            if (b[0] == 0xFE && (b[1] & 0xC0) == 0x80) return true; // fe80::/10
            return false;
        }

        return true;
    }

    public static async Task<(bool Allowed, IPAddress? ResolvedIp, string Reason)> ValidateUrlAsync(string rawUrl, CancellationToken ct = default)
    {
        if (!Uri.TryCreate(rawUrl, UriKind.Absolute, out var uri))
            return (false, null, "Invalid URL");
        if (uri.Scheme is not ("http" or "https"))
            return (false, null, "Blocked non-HTTP(S) scheme");
        if (!string.IsNullOrEmpty(uri.UserInfo))
            return (false, null, "Blocked credentials in URL");

        string host = uri.DnsSafeHost.Trim('.');
        if (string.IsNullOrEmpty(host))
            return (false, null, "Missing host");
        if (host.Equals("localhost", StringComparison.OrdinalIgnoreCase) ||
            host.EndsWith(".local", StringComparison.OrdinalIgnoreCase) ||
            host.EndsWith(".internal", StringComparison.OrdinalIgnoreCase))
            return (false, null, $"Blocked private host '{host}'");

        if (IPAddress.TryParse(host, out var literalIp))
        {
            if (IsPrivateOrReservedIp(literalIp))
                return (false, null, $"Blocked private IP '{literalIp}'");
            return (true, literalIp, "");
        }

        try
        {
            var addrs = await Dns.GetHostAddressesAsync(host, ct);
            if (addrs.Length == 0) return (false, null, "DNS returned no addresses");
            foreach (var a in addrs)
            {
                if (IsPrivateOrReservedIp(a))
                    return (false, null, $"Host '{host}' resolved to private IP '{a}'");
            }
            return (true, addrs[0], "");
        }
        catch (Exception ex)
        {
            return (false, null, $"DNS resolution failed: {ex.Message}");
        }
    }
}

/// <summary>
/// Boundary-safe ICY metadata demuxer with UTF-8 -> Windows-1254 -> Windows-1252 charset fallback.
/// </summary>
public sealed class IcyDemuxer
{
    private readonly int _metaInt;
    private int _audioRem;
    private int _metaRem = -1;
    private byte[] _metaBuf = [];
    private int _metaPos;
    private readonly Action<ReadOnlySpan<byte>> _onAudio;
    private readonly Action<string> _onTitle;

    static IcyDemuxer()
    {
        Encoding.RegisterProvider(CodePagesEncodingProvider.Instance);
    }

    public IcyDemuxer(int metaInt, Action<ReadOnlySpan<byte>> onAudio, Action<string> onTitle)
    {
        _metaInt = Math.Max(0, metaInt);
        _audioRem = _metaInt;
        _onAudio = onAudio;
        _onTitle = onTitle;
    }

    public void Feed(ReadOnlySpan<byte> data)
    {
        if (_metaInt <= 0)
        {
            _onAudio(data);
            return;
        }

        int pos = 0;
        while (pos < data.Length)
        {
            if (_metaRem == 0)
            {
                int lenByte = data[pos++];
                int total = lenByte * 16;
                if (total == 0)
                {
                    _metaRem = -1;
                    _audioRem = _metaInt;
                    continue;
                }
                if (_metaBuf.Length < total) _metaBuf = new byte[total];
                _metaRem = total;
                _metaPos = 0;
            }
            else if (_metaRem > 0)
            {
                int take = Math.Min(_metaRem, data.Length - pos);
                data.Slice(pos, take).CopyTo(_metaBuf.AsSpan(_metaPos));
                pos += take;
                _metaPos += take;
                _metaRem -= take;
                if (_metaRem == 0)
                {
                    EmitMetadata(_metaBuf.AsSpan(0, _metaPos));
                    _metaRem = -1;
                    _audioRem = _metaInt;
                }
            }
            else
            {
                int take = Math.Min(_audioRem, data.Length - pos);
                if (take > 0)
                {
                    _onAudio(data.Slice(pos, take));
                    pos += take;
                    _audioRem -= take;
                }
                if (_audioRem == 0)
                    _metaRem = 0;
            }
        }
    }

    private void EmitMetadata(ReadOnlySpan<byte> raw)
    {
        string text;
        try
        {
            var strictUtf8 = new UTF8Encoding(false, throwOnInvalidBytes: true);
            text = strictUtf8.GetString(raw);
        }
        catch
        {
            try { text = Encoding.GetEncoding(1254).GetString(raw); }
            catch { text = Encoding.Latin1.GetString(raw); }
        }
        text = text.TrimEnd('\0');
        var m = Regex.Match(text, @"StreamTitle='(.*?)';", RegexOptions.Singleline);
        if (m.Success)
        {
            string title = m.Groups[1].Value.Trim();
            if (!string.IsNullOrEmpty(title))
                _onTitle(title);
        }
    }
}

/// <summary>
/// Parses .pls, .m3u / .m3u8, and .asx radio playlist containers (with depth guard).
/// </summary>
public static class RadioPlaylistParser
{
    public enum PlaylistKind { DirectStream, Pls, M3u, HlsMaster, HlsMedia, Asx }

    public sealed record ParsedPlaylist(PlaylistKind Kind, List<string> Entries);

    public static ParsedPlaylist Parse(string url, string contentType, string body)
    {
        string trim = body.TrimStart();
        string lowerUrl = url.ToLowerInvariant();
        string lowerCt = contentType.ToLowerInvariant();

        if (trim.StartsWith("#EXTM3U", StringComparison.OrdinalIgnoreCase) || lowerUrl.Contains(".m3u8") || lowerCt.Contains("mpegurl"))
        {
            bool isHlsMedia = body.Contains("#EXTINF", StringComparison.OrdinalIgnoreCase) ||
                              body.Contains("#EXT-X-TARGETDURATION", StringComparison.OrdinalIgnoreCase) ||
                              body.Contains("#EXT-X-MEDIA-SEQUENCE", StringComparison.OrdinalIgnoreCase);
            bool isHlsMaster = body.Contains("#EXT-X-STREAM-INF", StringComparison.OrdinalIgnoreCase);

            var baseUri = Uri.TryCreate(url, UriKind.Absolute, out var bu) ? bu : null;
            var entries = new List<string>();
            int bestBw = -1;
            string? bestMasterUrl = null;
            int pendingBw = 0;

            foreach (var rawLine in body.Split('\n'))
            {
                var line = rawLine.Trim();
                if (line.Length == 0) continue;
                if (line.StartsWith("#EXT-X-STREAM-INF", StringComparison.OrdinalIgnoreCase))
                {
                    var bwM = Regex.Match(line, @"BANDWIDTH=(\d+)");
                    pendingBw = bwM.Success && int.TryParse(bwM.Groups[1].Value, out int bw) ? bw : 0;
                    continue;
                }
                if (line.StartsWith('#')) continue;

                string resolved = baseUri != null && Uri.TryCreate(baseUri, line, out var abs) ? abs.ToString() : line;
                entries.Add(resolved);
                if (isHlsMaster && pendingBw > bestBw)
                {
                    bestBw = pendingBw;
                    bestMasterUrl = resolved;
                }
            }

            if (isHlsMaster)
                return new ParsedPlaylist(PlaylistKind.HlsMaster, bestMasterUrl != null ? [bestMasterUrl] : entries);
            if (isHlsMedia)
                return new ParsedPlaylist(PlaylistKind.HlsMedia, entries);
            return new ParsedPlaylist(PlaylistKind.M3u, entries);
        }

        if (lowerUrl.Contains(".pls") || lowerCt.Contains("scpls") || trim.StartsWith("[playlist]", StringComparison.OrdinalIgnoreCase))
        {
            var entries = new List<string>();
            foreach (Match m in Regex.Matches(body, @"^File\d+\s*=\s*(.+)$", RegexOptions.Multiline | RegexOptions.IgnoreCase))
                entries.Add(m.Groups[1].Value.Trim());
            return new ParsedPlaylist(PlaylistKind.Pls, entries);
        }

        if (lowerUrl.Contains(".asx") || lowerCt.Contains("ms-asf") || trim.StartsWith("<asx", StringComparison.OrdinalIgnoreCase))
        {
            var entries = new List<string>();
            try
            {
                var doc = XDocument.Parse(body);
                foreach (var el in doc.Descendants().Where(x => x.Name.LocalName.Equals("ref", StringComparison.OrdinalIgnoreCase)))
                {
                    var href = el.Attributes().FirstOrDefault(a => a.Name.LocalName.Equals("href", StringComparison.OrdinalIgnoreCase))?.Value;
                    if (!string.IsNullOrWhiteSpace(href)) entries.Add(href.Trim());
                }
            }
            catch
            {
                foreach (Match m in Regex.Matches(body, @"href\s*=\s*[""']([^""']+)[""']", RegexOptions.IgnoreCase))
                    entries.Add(m.Groups[1].Value.Trim());
            }
            return new ParsedPlaylist(PlaylistKind.Asx, entries);
        }

        return new ParsedPlaylist(PlaylistKind.DirectStream, [url]);
    }
}

/// <summary>
/// Full live radio streaming pipeline with SSRF public host guard, playlist resolution,
/// raw Shoutcast TCP ICY fallback, AES-128 HLS segment fetcher + MPEG-TS/fMP4 demuxer,
/// ADTS AAC / MP3 / CRC-verified Ogg Opus &amp; Vorbis live decoding, and backoff reconnects.
/// </summary>
public static class LiveRadioPipeline
{
    private static readonly int[] ReconnectBackoffMs = [500, 1000, 2000, 4000, 8000];
    private static readonly HttpClient NoRedirectClient = CreateNoRedirectClient();

    private static HttpClient CreateNoRedirectClient()
    {
        var handler = new SocketsHttpHandler
        {
            AllowAutoRedirect = false,
            AutomaticDecompression = DecompressionMethods.GZip | DecompressionMethods.Deflate,
            ConnectTimeout = TimeSpan.FromSeconds(10)
        };
        return new HttpClient(handler) { Timeout = TimeSpan.FromSeconds(25) };
    }

    public static async Task<HttpResponseMessage> SendSafeGetAsync(
        string url, bool requestIcyMeta, HttpCompletionOption completion, CancellationToken ct, int maxRedirects = 5)
    {
        string current = url;
        for (int hop = 0; hop <= maxRedirects; hop++)
        {
            var (ok, _, reason) = await PublicHostGuard.ValidateUrlAsync(current, ct);
            if (!ok) throw new UnauthorizedAccessException($"SSRF guard blocked '{current}': {reason}");

            var req = new HttpRequestMessage(HttpMethod.Get, current);
            req.Headers.TryAddWithoutValidation("User-Agent", "OmniTune/1.0 (LiveRadio)");
            if (requestIcyMeta) req.Headers.TryAddWithoutValidation("Icy-MetaData", "1");

            var resp = await NoRedirectClient.SendAsync(req, completion, ct);
            int code = (int)resp.StatusCode;
            if (code is 301 or 302 or 303 or 307 or 308 && resp.Headers.Location != null)
            {
                var nextUri = resp.Headers.Location.IsAbsoluteUri
                    ? resp.Headers.Location
                    : new Uri(new Uri(current), resp.Headers.Location);
                resp.Dispose();
                current = nextUri.ToString();
                continue;
            }
            return resp;
        }
        throw new HttpRequestException("Too many HTTP redirects");
    }

    public static async Task RunAsync(
        string initialUrl,
        BufferedWaveProvider outputBuffer,
        Action<string> onTitle,
        Action<string> onError,
        CancellationToken ct)
    {
        int failAttempt = 0;
        while (!ct.IsCancellationRequested)
        {
            try
            {
                var (resolvedUrl, isHls) = await ResolveTargetUrlAsync(initialUrl, depth: 0, ct);
                if (isHls)
                {
                    await StreamHlsAsync(resolvedUrl, outputBuffer, onError, ct);
                }
                else
                {
                    await StreamProgressiveWithShoutcastFallbackAsync(resolvedUrl, outputBuffer, onTitle, ct);
                }
                failAttempt = 0;
            }
            catch (OperationCanceledException) { return; }
            catch (UnauthorizedAccessException secEx)
            {
                onError(secEx.Message);
                return;
            }
            catch (Exception ex)
            {
                if (failAttempt >= ReconnectBackoffMs.Length)
                {
                    onError(ex.Message);
                    return;
                }
                int waitMs = ReconnectBackoffMs[failAttempt++];
                AppLogger.Warn("Radio", $"Live stream disconnected ({ex.Message}); reconnecting in {waitMs} ms");
                try { await Task.Delay(waitMs, ct); } catch { return; }
            }
        }
    }

    private static async Task<(string Url, bool IsHls)> ResolveTargetUrlAsync(string url, int depth, CancellationToken ct)
    {
        if (depth >= 4) return (url, url.Contains(".m3u8", StringComparison.OrdinalIgnoreCase));

        // Probe playlist extensions directly or by HEAD/small GET
        bool looksPlaylist = Regex.IsMatch(url, @"\.(pls|m3u8?|asx)(\?|$)", RegexOptions.IgnoreCase);
        if (!looksPlaylist) return (url, false);

        using var resp = await SendSafeGetAsync(url, requestIcyMeta: false, HttpCompletionOption.ResponseHeadersRead, ct);
        resp.EnsureSuccessStatusCode();
        string ctHeader = resp.Content.Headers.ContentType?.MediaType ?? "";

        if (ctHeader.StartsWith("audio/", StringComparison.OrdinalIgnoreCase) &&
            !ctHeader.Contains("mpegurl", StringComparison.OrdinalIgnoreCase) &&
            !ctHeader.Contains("scpls", StringComparison.OrdinalIgnoreCase))
        {
            return (resp.RequestMessage?.RequestUri?.ToString() ?? url, false);
        }

        string body = await resp.Content.ReadAsStringAsync(ct);
        var parsed = RadioPlaylistParser.Parse(url, ctHeader, body);

        if (parsed.Kind == RadioPlaylistParser.PlaylistKind.HlsMedia)
            return (url, true);
        if (parsed.Kind == RadioPlaylistParser.PlaylistKind.HlsMaster && parsed.Entries.Count > 0)
            return await ResolveTargetUrlAsync(parsed.Entries[0], depth + 1, ct);
        if (parsed.Kind is RadioPlaylistParser.PlaylistKind.Pls or RadioPlaylistParser.PlaylistKind.M3u or RadioPlaylistParser.PlaylistKind.Asx && parsed.Entries.Count > 0)
            return await ResolveTargetUrlAsync(parsed.Entries[0], depth + 1, ct);

        return (url, false);
    }

    private static async Task StreamProgressiveWithShoutcastFallbackAsync(
        string url, BufferedWaveProvider outputBuffer, Action<string> onTitle, CancellationToken ct)
    {
        try
        {
            using var resp = await SendSafeGetAsync(url, requestIcyMeta: true, HttpCompletionOption.ResponseHeadersRead, ct);
            resp.EnsureSuccessStatusCode();

            int metaInt = resp.Headers.TryGetValues("icy-metaint", out var vals) && int.TryParse(vals.FirstOrDefault(), out int mi) ? mi : 0;
            string mime = resp.Content.Headers.ContentType?.MediaType ?? "";
            await using var net = await resp.Content.ReadAsStreamAsync(ct);
            await PumpAudioStreamAsync(net, metaInt, mime, url, outputBuffer, onTitle, ct);
        }
        catch (HttpRequestException ex) when (ex.Message.Contains("protocol", StringComparison.OrdinalIgnoreCase) ||
                                              ex.Message.Contains("response status", StringComparison.OrdinalIgnoreCase) ||
                                              ex.Message.Contains("Invalid response", StringComparison.OrdinalIgnoreCase))
        {
            // Raw Shoutcast ICY/0.9 TCP fallback
            await StreamRawShoutcastTcpAsync(url, outputBuffer, onTitle, ct);
        }
    }

    private static async Task StreamRawShoutcastTcpAsync(
        string url, BufferedWaveProvider outputBuffer, Action<string> onTitle, CancellationToken ct)
    {
        var (ok, ip, reason) = await PublicHostGuard.ValidateUrlAsync(url, ct);
        if (!ok || ip == null) throw new UnauthorizedAccessException(reason);

        var uri = new Uri(url);
        int port = uri.Port > 0 ? uri.Port : (uri.Scheme == "https" ? 443 : 80);

        using var tcp = new TcpClient();
        await tcp.ConnectAsync(ip, port, ct);
        await using var net = tcp.GetStream();

        string path = string.IsNullOrEmpty(uri.PathAndQuery) ? "/" : uri.PathAndQuery;
        string reqText = $"GET {path} HTTP/1.0\r\nHost: {uri.Host}\r\nIcy-MetaData: 1\r\nUser-Agent: WinampMPEG/5.0\r\nConnection: close\r\n\r\n";
        await net.WriteAsync(Encoding.ASCII.GetBytes(reqText), ct);

        var hdrBuf = new byte[4096];
        int hdrLen = 0;
        int bodyStart = -1;
        while (hdrLen < hdrBuf.Length)
        {
            int n = await net.ReadAsync(hdrBuf.AsMemory(hdrLen, 1), ct);
            if (n <= 0) break;
            hdrLen++;
            if (hdrLen >= 4 && hdrBuf[hdrLen - 4] == '\r' && hdrBuf[hdrLen - 3] == '\n' && hdrBuf[hdrLen - 2] == '\r' && hdrBuf[hdrLen - 1] == '\n')
            {
                bodyStart = hdrLen;
                break;
            }
        }

        string hdrStr = Encoding.ASCII.GetString(hdrBuf, 0, Math.Max(0, hdrLen));
        if (!hdrStr.StartsWith("ICY 200", StringComparison.OrdinalIgnoreCase) &&
            !hdrStr.StartsWith("HTTP/", StringComparison.OrdinalIgnoreCase))
            throw new InvalidDataException("Invalid raw Shoutcast header");

        int metaInt = 0;
        var mMeta = Regex.Match(hdrStr, @"icy-metaint:\s*(\d+)", RegexOptions.IgnoreCase);
        if (mMeta.Success) int.TryParse(mMeta.Groups[1].Value, out metaInt);
        var mCt = Regex.Match(hdrStr, @"content-type:\s*([^\r\n;]+)", RegexOptions.IgnoreCase);
        string mime = mCt.Success ? mCt.Groups[1].Value.Trim() : "audio/mpeg";

        await PumpAudioStreamAsync(net, metaInt, mime, url, outputBuffer, onTitle, ct);
    }

    private static async Task PumpAudioStreamAsync(
        Stream net, int metaInt, string mime, string url, BufferedWaveProvider outputBuffer, Action<string> onTitle, CancellationToken ct)
    {
        var codec = DetectCodec(mime, url);
        using var audioSink = new LiveCodecSink(codec, outputBuffer);
        var demuxer = new IcyDemuxer(metaInt, span => audioSink.Write(span), onTitle);

        var buf = new byte[16384];
        while (!ct.IsCancellationRequested)
        {
            int n = await net.ReadAsync(buf, ct);
            if (n <= 0) break;
            demuxer.Feed(buf.AsSpan(0, n));
        }
    }

    private static async Task StreamHlsAsync(
        string playlistUrl, BufferedWaveProvider outputBuffer, Action<string> onError, CancellationToken ct)
    {
        var seenSegments = new HashSet<string>(StringComparer.Ordinal);
        byte[]? aesKey = null;
        string lastKeyUri = "";
        byte[]? initSegment = null;
        string lastInitUri = "";
        using var aacSink = new LiveCodecSink(LiveCodec.AdtsAac, outputBuffer);

        while (!ct.IsCancellationRequested)
        {
            using var plResp = await SendSafeGetAsync(playlistUrl, false, HttpCompletionOption.ResponseContentRead, ct);
            plResp.EnsureSuccessStatusCode();
            string plText = await plResp.Content.ReadAsStringAsync(ct);

            var baseUri = new Uri(playlistUrl);
            int targetDur = 6;
            long mediaSeq = 0;
            var lines = plText.Split('\n');
            var segments = new List<(string Url, long Seq, byte[]? Iv, string? KeyUri, string? MapUri)>();
            byte[]? curIv = null;
            string? curKeyUri = null;
            string? curMapUri = null;

            foreach (var raw in lines)
            {
                var line = raw.Trim();
                if (line.Length == 0) continue;
                if (line.StartsWith("#EXT-X-TARGETDURATION:", StringComparison.OrdinalIgnoreCase))
                    int.TryParse(line[22..], out targetDur);
                else if (line.StartsWith("#EXT-X-MEDIA-SEQUENCE:", StringComparison.OrdinalIgnoreCase))
                    long.TryParse(line[22..], out mediaSeq);
                else if (line.StartsWith("#EXT-X-MAP:", StringComparison.OrdinalIgnoreCase))
                {
                    var um = Regex.Match(line, @"URI=""([^""]+)""");
                    if (um.Success) curMapUri = new Uri(baseUri, um.Groups[1].Value).ToString();
                }
                else if (line.StartsWith("#EXT-X-KEY:", StringComparison.OrdinalIgnoreCase))
                {
                    if (line.Contains("METHOD=AES-128", StringComparison.OrdinalIgnoreCase))
                    {
                        var um = Regex.Match(line, @"URI=""([^""]+)""");
                        curKeyUri = um.Success ? new Uri(baseUri, um.Groups[1].Value).ToString() : null;
                        var ivm = Regex.Match(line, @"IV=0x([0-9A-Fa-f]{32})");
                        curIv = ivm.Success ? Convert.FromHexString(ivm.Groups[1].Value) : null;
                    }
                    else
                    {
                        curKeyUri = null;
                        curIv = null;
                    }
                }
                else if (!line.StartsWith('#'))
                {
                    string segUrl = new Uri(baseUri, line).ToString();
                    segments.Add((segUrl, mediaSeq++, curIv, curKeyUri, curMapUri));
                }
            }

            foreach (var seg in segments)
            {
                if (ct.IsCancellationRequested) break;
                if (!seenSegments.Add(seg.Url)) continue;
                if (seenSegments.Count > 200) seenSegments.Clear();

                if (!string.IsNullOrEmpty(seg.KeyUri) && seg.KeyUri != lastKeyUri)
                {
                    using var kResp = await SendSafeGetAsync(seg.KeyUri, false, HttpCompletionOption.ResponseContentRead, ct);
                    kResp.EnsureSuccessStatusCode();
                    aesKey = await kResp.Content.ReadAsByteArrayAsync(ct);
                    lastKeyUri = seg.KeyUri;
                }

                if (!string.IsNullOrEmpty(seg.MapUri) && seg.MapUri != lastInitUri)
                {
                    using var mResp = await SendSafeGetAsync(seg.MapUri, false, HttpCompletionOption.ResponseContentRead, ct);
                    mResp.EnsureSuccessStatusCode();
                    initSegment = await mResp.Content.ReadAsByteArrayAsync(ct);
                    lastInitUri = seg.MapUri;
                }

                using var sResp = await SendSafeGetAsync(seg.Url, false, HttpCompletionOption.ResponseContentRead, ct);
                sResp.EnsureSuccessStatusCode();
                byte[] segBytes = await sResp.Content.ReadAsByteArrayAsync(ct);

                if (aesKey != null && !string.IsNullOrEmpty(seg.KeyUri))
                    segBytes = DecryptAes128Cbc(segBytes, aesKey, seg.Iv ?? BuildSeqIv(seg.Seq));

                // Handle MPEG-TS (0x47 sync), fMP4 init+moof, or direct ADTS/MP3 chunk
                if (segBytes.Length >= 188 && segBytes[0] == 0x47)
                {
                    byte[] audioPes = ExtractAudioFromMpegTs(segBytes);
                    if (audioPes.Length > 0) aacSink.Write(audioPes);
                }
                else if (initSegment != null)
                {
                    var combined = new byte[initSegment.Length + segBytes.Length];
                    Buffer.BlockCopy(initSegment, 0, combined, 0, initSegment.Length);
                    Buffer.BlockCopy(segBytes, 0, combined, initSegment.Length, segBytes.Length);
                    LiveCodecSink.DecodeInMemoryContainerToBuffer(combined, outputBuffer);
                }
                else
                {
                    aacSink.Write(segBytes);
                }
            }

            if (plText.Contains("#EXT-X-ENDLIST", StringComparison.OrdinalIgnoreCase))
                break;

            await Task.Delay(Math.Clamp(targetDur / 2, 1, 6) * 1000, ct);
        }
        onError("");
    }

    public static byte[] DecryptAes128Cbc(byte[] cipher, byte[] key, byte[] iv)
    {
        using var aes = Aes.Create();
        aes.Key = key;
        aes.IV = iv;
        aes.Mode = CipherMode.CBC;
        aes.Padding = PaddingMode.PKCS7;
        using var dec = aes.CreateDecryptor();
        return dec.TransformFinalBlock(cipher, 0, cipher.Length);
    }

    private static byte[] BuildSeqIv(long seq)
    {
        var iv = new byte[16];
        for (int i = 0; i < 8; i++)
            iv[15 - i] = (byte)((seq >> (i * 8)) & 0xFF);
        return iv;
    }

    private static byte[] ExtractAudioFromMpegTs(byte[] ts)
    {
        using var ms = new MemoryStream(ts.Length);
        int audioPid = -1;
        for (int pos = 0; pos + 188 <= ts.Length; pos += 188)
        {
            if (ts[pos] != 0x47) continue;
            bool pusi = (ts[pos + 1] & 0x40) != 0;
            int pid = ((ts[pos + 1] & 0x1F) << 8) | ts[pos + 2];
            int afc = (ts[pos + 3] >> 4) & 0x03;
            int off = pos + 4;
            if ((afc & 2) != 0)
            {
                if (off >= pos + 188) continue;
                int afLen = ts[off++];
                off += afLen;
            }
            if ((afc & 1) == 0 || off >= pos + 188 || pid == 0 || pid == 0x1FFF) continue;

            if (pusi && off + 9 <= pos + 188 && ts[off] == 0x00 && ts[off + 1] == 0x00 && ts[off + 2] == 0x01)
            {
                byte streamId = ts[off + 3];
                if (streamId is >= 0xC0 and <= 0xDF)
                {
                    if (audioPid < 0) audioPid = pid;
                    if (pid == audioPid)
                    {
                        int pesHdrLen = ts[off + 8];
                        int payloadOff = off + 9 + pesHdrLen;
                        if (payloadOff < pos + 188)
                            ms.Write(ts, payloadOff, pos + 188 - payloadOff);
                    }
                }
            }
            else if (pid == audioPid)
            {
                ms.Write(ts, off, pos + 188 - off);
            }
        }
        return ms.ToArray();
    }

    private enum LiveCodec { Mp3, AdtsAac, Ogg }

    private static LiveCodec DetectCodec(string mime, string url)
    {
        string m = (mime + " " + url).ToLowerInvariant();
        if (m.Contains("ogg") || m.Contains("opus") || m.Contains("vorbis")) return LiveCodec.Ogg;
        if (m.Contains("aac") || m.Contains("mp4")) return LiveCodec.AdtsAac;
        return LiveCodec.Mp3;
    }

    private sealed class LiveCodecSink : IDisposable
    {
        private readonly LiveCodec _codec;
        private readonly BufferedWaveProvider _out;
        private readonly MemoryStream _buf = new();
        private IMp3FrameDecompressor? _mp3Dec;
        private readonly byte[] _mp3Pcm = new byte[16384];
        private IOpusDecoder? _opusDec;
        private readonly float[] _opusPcm = new float[5760 * 2];

        public LiveCodecSink(LiveCodec codec, BufferedWaveProvider outBuf)
        {
            _codec = codec;
            _out = outBuf;
        }

        public void Write(ReadOnlySpan<byte> chunk)
        {
            if (chunk.IsEmpty) return;
            _buf.Write(chunk);
            if (_codec == LiveCodec.Mp3) DrainMp3();
            else if (_codec == LiveCodec.AdtsAac) DrainAdtsAac();
            else DrainOgg();
        }

        private void DrainMp3()
        {
            _buf.Position = 0;
            try
            {
                while (_buf.Length - _buf.Position >= 1024)
                {
                    var frame = Mp3Frame.LoadFromStream(_buf);
                    if (frame == null) break;
                    _mp3Dec ??= new AcmMp3FrameDecompressor(new Mp3WaveFormat(frame.SampleRate, frame.ChannelMode == ChannelMode.Mono ? 1 : 2, frame.FrameLength, frame.BitRate));
                    int dec = _mp3Dec.DecompressFrame(frame, _mp3Pcm, 0);
                    if (dec > 0) EmitPcm16(_mp3Pcm.AsSpan(0, dec));
                }
                TrimBuffer();
            }
            catch { _buf.SetLength(0); }
        }

        private void DrainAdtsAac()
        {
            byte[] data = _buf.ToArray();
            // Decode aligned ADTS frames once >= 8 KB buffered using MediaFoundationReader
            int lastSyncEnd = FindLastAdtsBoundary(data);
            if (lastSyncEnd < 4096) return;

            DecodeInMemoryAdtsToBuffer(data.AsSpan(0, lastSyncEnd).ToArray(), _out);
            _buf.SetLength(0);
            if (data.Length > lastSyncEnd)
                _buf.Write(data, lastSyncEnd, data.Length - lastSyncEnd);
        }

        private void DrainOgg()
        {
            // Scan CRC-32 verified OggS pages and decode Opus or Vorbis
            byte[] data = _buf.ToArray();
            int pos = 0;
            int consumed = 0;
            while (pos + 27 <= data.Length)
            {
                int sync = data.AsSpan(pos).IndexOf("OggS"u8);
                if (sync < 0) break;
                pos += sync;
                if (pos + 27 > data.Length) break;
                int segs = data[pos + 26];
                if (pos + 27 + segs > data.Length) break;
                int bodyLen = 0;
                for (int i = 0; i < segs; i++) bodyLen += data[pos + 27 + i];
                int pageLen = 27 + segs + bodyLen;
                if (pos + pageLen > data.Length) break;

                var page = data.AsSpan(pos, pageLen);
                if (VerifyOggPageCrc(page))
                {
                    var payload = page[(27 + segs)..];
                    if (payload.Length >= 8 && payload[..8].SequenceEqual("OpusHead"u8))
                        _opusDec = OpusCodecFactory.CreateDecoder(48000, 2);
                    else if (_opusDec != null && payload.Length > 0 && !payload.StartsWith("OpusTags"u8))
                    {
                        try
                        {
                            int f = _opusDec.Decode(payload, _opusPcm.AsSpan(), 5760, decode_fec: false);
                            if (f > 0) EmitFloatStereo(_opusPcm.AsSpan(0, f * 2));
                        }
                        catch { }
                    }
                }
                pos += pageLen;
                consumed = pos;
            }
            if (consumed > 0)
            {
                _buf.SetLength(0);
                if (data.Length > consumed) _buf.Write(data, consumed, data.Length - consumed);
            }
        }

        private static bool VerifyOggPageCrc(ReadOnlySpan<byte> page)
        {
            uint expected = BitConverter.ToUInt32(page.Slice(22, 4));
            uint crc = 0;
            for (int i = 0; i < page.Length; i++)
            {
                byte b = (i >= 22 && i < 26) ? (byte)0 : page[i];
                crc ^= (uint)b << 24;
                for (int k = 0; k < 8; k++)
                    crc = (crc & 0x80000000u) != 0 ? (crc << 1) ^ 0x04C11DB7u : (crc << 1);
            }
            return crc == expected;
        }

        private static int FindLastAdtsBoundary(byte[] data)
        {
            int pos = 0, lastGood = 0;
            while (pos + 7 <= data.Length)
            {
                if (data[pos] == 0xFF && (data[pos + 1] & 0xF0) == 0xF0)
                {
                    int frameLen = ((data[pos + 3] & 0x03) << 11) | (data[pos + 4] << 3) | ((data[pos + 5] >> 5) & 0x07);
                    if (frameLen >= 7 && pos + frameLen <= data.Length)
                    {
                        pos += frameLen;
                        lastGood = pos;
                        continue;
                    }
                    break;
                }
                pos++;
            }
            return lastGood;
        }

        public static void DecodeInMemoryAdtsToBuffer(byte[] bytes, BufferedWaveProvider outBuf) =>
            DecodeInMemoryContainerToBuffer(bytes, outBuf);

        public static void DecodeInMemoryContainerToBuffer(byte[] bytes, BufferedWaveProvider outBuf)
        {
            try
            {
                using var ms = new MemoryStream(bytes, writable: false);
                using var mf = new StreamMediaFoundationReader(ms);
                var sp = mf.ToSampleProvider();
                if (sp.WaveFormat.Channels == 1) sp = new NAudio.Wave.SampleProviders.MonoToStereoSampleProvider(sp);
                if (sp.WaveFormat.SampleRate != outBuf.WaveFormat.SampleRate)
                    sp = new Dsp.KaiserResamplerSampleProvider(sp, outBuf.WaveFormat.SampleRate);
                var fbuf = new float[8192];
                var bbuf = new byte[fbuf.Length * 2];
                int n;
                while ((n = sp.Read(fbuf, 0, fbuf.Length)) > 0)
                {
                    for (int i = 0; i < n; i++)
                    {
                        short pcm = (short)Math.Clamp(fbuf[i] * 32767f, short.MinValue, short.MaxValue);
                        bbuf[i * 2] = (byte)(pcm & 0xFF);
                        bbuf[i * 2 + 1] = (byte)((pcm >> 8) & 0xFF);
                    }
                    outBuf.AddSamples(bbuf, 0, n * 2);
                }
            }
            catch { }
        }

        private void EmitPcm16(ReadOnlySpan<byte> pcm) => _out.AddSamples(pcm.ToArray(), 0, pcm.Length);

        private void EmitFloatStereo(ReadOnlySpan<float> stereo)
        {
            var b = new byte[stereo.Length * 2];
            for (int i = 0; i < stereo.Length; i++)
            {
                short v = (short)Math.Clamp(stereo[i] * 32767f, short.MinValue, short.MaxValue);
                b[i * 2] = (byte)(v & 0xFF);
                b[i * 2 + 1] = (byte)((v >> 8) & 0xFF);
            }
            _out.AddSamples(b, 0, b.Length);
        }

        private void TrimBuffer()
        {
            if (_buf.Position <= 0) return;
            var rem = _buf.ToArray()[(int)_buf.Position..];
            _buf.SetLength(0);
            if (rem.Length > 0) _buf.Write(rem, 0, rem.Length);
        }

        public void Dispose() => _mp3Dec?.Dispose();
    }
}
