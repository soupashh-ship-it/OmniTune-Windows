using System;
using System.Collections.Concurrent;
using System.IO;
using System.Net;
using System.Net.Http;
using System.Net.Sockets;
using System.Security.Cryptography;
using System.Threading;
using System.Threading.Tasks;
using NAudio.Wave;
using OmniTune.Core;

namespace OmniTune.Services.Cast;

/// <summary>
/// Serves audio tracks (local files, cached/transcoded WAV, or proxied remote streams with HTTP byte ranges and DLNA headers)
/// over a random-token LAN endpoint so Chromecast / DLNA / Sonos renderers can fetch them directly.
/// </summary>
public sealed class CastMediaServer : IDisposable
{
    private sealed record PublishedItem(string PathOrUrl, string ContentType, bool IsLocal, bool IsTranscodedWav);

    private HttpListener? _listener;
    private CancellationTokenSource? _cts;
    private string _token = Convert.ToHexString(RandomNumberGenerator.GetBytes(8)).ToLowerInvariant();
    private long _nextId = 1;
    private readonly ConcurrentDictionary<string, PublishedItem> _items = new(StringComparer.Ordinal);

    public string HostIp { get; private set; } = "";
    public int Port { get; private set; }
    public bool IsRunning => _listener?.IsListening == true;

    public bool Start(string? targetDeviceIp = null)
    {
        if (IsRunning) return true;
        _token = Convert.ToHexString(RandomNumberGenerator.GetBytes(8)).ToLowerInvariant();
        HostIp = SelectBindIp(targetDeviceIp);

        for (int p = 49100; p < 49140; p++)
        {
            try
            {
                var l = new HttpListener();
                l.Prefixes.Add($"http://+:{p}/");
                l.Start();
                _listener = l;
                Port = p;
                break;
            }
            catch { }
        }
        if (_listener == null) return false;

        _cts = new CancellationTokenSource();
        _ = Task.Run(() => AcceptLoopAsync(_cts.Token));
        return true;
    }

    public string PublishFile(string localPath, string mime, string ext)
    {
        var key = $"{Interlocked.Increment(ref _nextId)}.{ext.TrimStart('.')}";
        _items[key] = new PublishedItem(localPath, mime, IsLocal: true, IsTranscodedWav: false);
        return $"http://{HostIp}:{Port}/{_token}/{key}";
    }

    public string PublishTranscodedWav(string sourcePathOrUrl, string wavCachePath)
    {
        if (!File.Exists(wavCachePath))
        {
            using var reader = new MediaFoundationReader(sourcePathOrUrl);
            WaveFileWriter.CreateWaveFile16(wavCachePath, reader.ToSampleProvider());
        }
        var key = $"{Interlocked.Increment(ref _nextId)}.wav";
        _items[key] = new PublishedItem(wavCachePath, "audio/wav", IsLocal: true, IsTranscodedWav: true);
        return $"http://{HostIp}:{Port}/{_token}/{key}";
    }

    public string PublishRemoteProxy(string remoteUrl, string mime, string ext)
    {
        var key = $"{Interlocked.Increment(ref _nextId)}.{ext.TrimStart('.')}";
        _items[key] = new PublishedItem(remoteUrl, mime, IsLocal: false, IsTranscodedWav: false);
        return $"http://{HostIp}:{Port}/{_token}/{key}";
    }

    private async Task AcceptLoopAsync(CancellationToken ct)
    {
        while (!ct.IsCancellationRequested && _listener?.IsListening == true)
        {
            try
            {
                var ctx = await _listener.GetContextAsync();
                _ = Task.Run(() => ServeAsync(ctx, ct), ct);
            }
            catch { break; }
        }
    }

    private async Task ServeAsync(HttpListenerContext ctx, CancellationToken ct)
    {
        try
        {
            var abs = ctx.Request.Url?.AbsolutePath ?? "";
            var prefix = $"/{_token}/";
            if (!abs.StartsWith(prefix, StringComparison.Ordinal))
            {
                ctx.Response.StatusCode = 404;
                return;
            }
            var key = abs[prefix.Length..];
            if (!_items.TryGetValue(key, out var item))
            {
                ctx.Response.StatusCode = 404;
                return;
            }

            ctx.Response.ContentType = item.ContentType;
            ctx.Response.Headers["Accept-Ranges"] = "bytes";
            ctx.Response.Headers["transferMode.dlna.org"] = "Streaming";
            ctx.Response.Headers["contentFeatures.dlna.org"] = item.IsTranscodedWav
                ? "DLNA.ORG_OP=01;DLNA.ORG_CI=1;DLNA.ORG_FLAGS=01700000000000000000000000000000"
                : "DLNA.ORG_OP=01;DLNA.ORG_CI=0;DLNA.ORG_FLAGS=01700000000000000000000000000000";

            if (item.IsLocal && File.Exists(item.PathOrUrl))
            {
                await ServeLocalFileAsync(ctx, item.PathOrUrl, ct);
            }
            else if (!item.IsLocal)
            {
                using var req = new HttpRequestMessage(ctx.Request.HttpMethod == "HEAD" ? HttpMethod.Head : HttpMethod.Get, item.PathOrUrl);
                var rangeHdr = ctx.Request.Headers["Range"];
                if (!string.IsNullOrEmpty(rangeHdr)) req.Headers.TryAddWithoutValidation("Range", rangeHdr);
                using var resp = await HttpHelper.Client.SendAsync(req, HttpCompletionOption.ResponseHeadersRead, ct);
                ctx.Response.StatusCode = (int)resp.StatusCode;
                if (resp.Content.Headers.ContentLength.HasValue)
                    ctx.Response.ContentLength64 = resp.Content.Headers.ContentLength.Value;
                if (resp.Content.Headers.ContentRange != null)
                    ctx.Response.Headers["Content-Range"] = resp.Content.Headers.ContentRange.ToString();
                if (ctx.Request.HttpMethod != "HEAD")
                {
                    await using var s = await resp.Content.ReadAsStreamAsync(ct);
                    await s.CopyToAsync(ctx.Response.OutputStream, ct);
                }
            }
            else ctx.Response.StatusCode = 404;
        }
        catch { }
        finally { try { ctx.Response.Close(); } catch { } }
    }

    private static async Task ServeLocalFileAsync(HttpListenerContext ctx, string filePath, CancellationToken ct)
    {
        var fi = new FileInfo(filePath);
        long total = fi.Length;
        long start = 0, end = total - 1;
        bool hasRange = false;

        var rangeHdr = ctx.Request.Headers["Range"];
        if (!string.IsNullOrEmpty(rangeHdr) && rangeHdr.StartsWith("bytes=", StringComparison.OrdinalIgnoreCase))
        {
            var spec = rangeHdr["bytes=".Length..].Split(',')[0].Trim();
            var dash = spec.IndexOf('-');
            if (dash >= 0)
            {
                hasRange = true;
                var a = spec[..dash].Trim();
                var b = spec[(dash + 1)..].Trim();
                if (string.IsNullOrEmpty(a) && long.TryParse(b, out long tail))
                    start = Math.Max(0, total - tail);
                else
                {
                    long.TryParse(a, out start);
                    if (long.TryParse(b, out long e)) end = Math.Min(total - 1, e);
                }
            }
        }

        if (start < 0 || start >= total || end < start)
        {
            ctx.Response.StatusCode = 416;
            ctx.Response.Headers["Content-Range"] = $"bytes */{total}";
            return;
        }

        long len = end - start + 1;
        ctx.Response.StatusCode = hasRange ? 206 : 200;
        ctx.Response.ContentLength64 = len;
        if (hasRange) ctx.Response.Headers["Content-Range"] = $"bytes {start}-{end}/{total}";

        if (ctx.Request.HttpMethod == "HEAD") return;

        await using var fs = new FileStream(filePath, FileMode.Open, FileAccess.Read, FileShare.ReadWrite, 65536, true);
        fs.Seek(start, SeekOrigin.Begin);
        var buf = new byte[65536];
        long left = len;
        while (left > 0 && !ct.IsCancellationRequested)
        {
            int n = await fs.ReadAsync(buf.AsMemory(0, (int)Math.Min(buf.Length, left)), ct);
            if (n <= 0) break;
            await ctx.Response.OutputStream.WriteAsync(buf.AsMemory(0, n), ct);
            left -= n;
        }
    }

    private static string SelectBindIp(string? targetDeviceIp)
    {
        if (!string.IsNullOrEmpty(targetDeviceIp) && IPAddress.TryParse(targetDeviceIp, out var dest))
        {
            try
            {
                using var s = new Socket(AddressFamily.InterNetwork, SocketType.Dgram, ProtocolType.Udp);
                s.Connect(dest, 80);
                if (s.LocalEndPoint is IPEndPoint ep) return ep.Address.ToString();
            }
            catch { }
        }
        return OmniTune.Services.Social.PhoneRemoteServer.GetLocalIPv4();
    }

    public void Stop()
    {
        _cts?.Cancel();
        try { _listener?.Stop(); } catch { }
        _listener = null;
        _items.Clear();
    }

    public void Dispose() => Stop();
}
