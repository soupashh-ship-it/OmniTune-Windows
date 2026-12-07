using System;
using System.Collections.Concurrent;
using System.IO;
using System.Linq;
using System.Net;
using System.Net.Sockets;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Threading;
using System.Threading.Tasks;
using OmniTune.Audio;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Core.Storage;
using QRCoder;

namespace OmniTune.Services.Social;

public sealed class PhoneRemoteServer : IDisposable
{
    private readonly PlaybackController _player;
    private HttpListener? _listener;
    private CancellationTokenSource? _cts;
    private string _pairSecret = Convert.ToHexString(RandomNumberGenerator.GetBytes(12)).ToLowerInvariant();
    private readonly ConcurrentDictionary<string, byte> _pairedTokens = new(StringComparer.Ordinal);

    public int ActivePort { get; private set; }
    public string BaseUrl { get; private set; } = "";
    public string PairUrl => string.IsNullOrEmpty(BaseUrl) ? "" : $"{BaseUrl}#p={_pairSecret}";
    public bool IsRunning => _listener?.IsListening == true;

    public PhoneRemoteServer(PlaybackController player) => _player = player;

    public void Start()
    {
        if (IsRunning) return;
        _pairSecret = Convert.ToHexString(RandomNumberGenerator.GetBytes(12)).ToLowerInvariant();
        _pairedTokens.Clear();

        int startPort = AppSettings.Current.RemotePort;
        for (int p = startPort; p < startPort + 10; p++)
        {
            try
            {
                var l = new HttpListener();
                l.Prefixes.Add($"http://+:{p}/");
                l.Start();
                _listener = l;
                ActivePort = p;
                break;
            }
            catch { }
        }
        if (_listener == null)
        {
            try
            {
                var l = new HttpListener();
                l.Prefixes.Add($"http://localhost:{startPort}/");
                l.Start();
                _listener = l;
                ActivePort = startPort;
            }
            catch { return; }
        }

        var ip = GetLocalIPv4();
        BaseUrl = $"http://{ip}:{ActivePort}/";
        _cts = new CancellationTokenSource();
        _ = Task.Run(() => ServeLoopAsync(_cts.Token));
    }

    public byte[] GenerateQrPngBytes()
    {
        var url = PairUrl;
        if (string.IsNullOrEmpty(url)) return [];
        using var gen = new QRCodeGenerator();
        using var data = gen.CreateQrCode(url, QRCodeGenerator.ECCLevel.M);
        using var qr = new PngByteQRCode(data);
        return qr.GetGraphic(8);
    }

    private async Task ServeLoopAsync(CancellationToken ct)
    {
        while (!ct.IsCancellationRequested && _listener != null && _listener.IsListening)
        {
            try
            {
                var ctx = await _listener.GetContextAsync();
                _ = Task.Run(() => HandleRequestAsync(ctx), ct);
            }
            catch { break; }
        }
    }

    private bool CheckAuth(HttpListenerRequest req)
    {
        var tok = req.Headers["X-Remote-Token"]
               ?? req.Headers["Authorization"]?.Replace("Bearer ", "", StringComparison.OrdinalIgnoreCase)
               ?? "";
        return !string.IsNullOrEmpty(tok) && _pairedTokens.ContainsKey(tok.Trim());
    }

    private object BuildStatePayload()
    {
        var t = _player.CurrentTrack;
        var q = _player.ActiveQueue;
        return new
        {
            status = _player.Status.ToString().ToLowerInvariant(),
            playing = _player.Status == PlaybackStatus.Playing,
            positionMs = _player.PositionMs,
            durationMs = _player.DurationMs,
            volume = _player.Volume,
            speed = _player.Speed,
            shuffle = _player.Shuffle,
            repeat = _player.Repeat.ToString().ToLowerInvariant(),
            track = t == null ? null : new { id = t.Id, title = t.Name, artist = t.ArtistLine, album = t.Album.Name, art = MediaImage.Pick(t.Album.Images, 300)?.Url ?? "" },
            queue = q.Order.Skip(Math.Max(0, q.CurrentOrderIndex)).Take(25).Select(idx =>
            {
                var qt = q.Items[idx];
                return new { id = qt.Id, title = qt.Name, artist = qt.ArtistLine, durationMs = qt.DurationMs, cover = MediaImage.Pick(qt.Album.Images, 120)?.Url ?? "" };
            }).ToArray()
        };
    }

    private void DispatchCommand(string cmd, long posMs = 0, float? val = null)
    {
        switch (cmd.ToLowerInvariant())
        {
            case "toggle":
            case "playpause": _player.TogglePause(); break;
            case "play": if (_player.Status != PlaybackStatus.Playing) _player.TogglePause(); break;
            case "pause": if (_player.Status == PlaybackStatus.Playing) _player.TogglePause(); break;
            case "next": _player.Next(); break;
            case "prev":
            case "previous": _player.Previous(); break;
            case "shuffle": _player.ToggleShuffle(); break;
            case "repeat": _player.CycleRepeat(); break;
            case "seek": _player.Seek(posMs); break;
            case "volume": if (val.HasValue) _player.Volume = Math.Clamp(val.Value, 0f, 1f); break;
        }
    }

    private async Task HandleRequestAsync(HttpListenerContext ctx)
    {
        try
        {
            var path = ctx.Request.Url?.AbsolutePath ?? "/";
            if (path == "/api/pair" && ctx.Request.HttpMethod == "POST")
            {
                using var sr = new StreamReader(ctx.Request.InputStream);
                var body = await sr.ReadToEndAsync();
                string? code = null;
                try { using var doc = JsonDocument.Parse(body); if (doc.RootElement.TryGetProperty("secret", out var s)) code = s.GetString(); } catch { }
                if (!string.IsNullOrEmpty(code) &&
                    CryptographicOperations.FixedTimeEquals(Encoding.UTF8.GetBytes(code), Encoding.UTF8.GetBytes(_pairSecret)))
                {
                    var tok = Convert.ToHexString(RandomNumberGenerator.GetBytes(16)).ToLowerInvariant();
                    _pairedTokens[tok] = 0;
                    await WriteJsonAsync(ctx.Response, new { token = tok });
                }
                else ctx.Response.StatusCode = 403;
            }
            else if (path == "/api/i18n")
            {
                await WriteJsonAsync(ctx.Response, new
                {
                    now = I18n.Tr("Şimdi çalan"),
                    queue = I18n.Tr("Sıra"),
                    cancel = I18n.Tr("İptal"),
                    play = I18n.Tr("Oynat"),
                    pause = I18n.Tr("Duraklat"),
                    next = I18n.Tr("Sonraki"),
                    prev = I18n.Tr("Önceki")
                });
            }
            else if (path == "/api/state")
            {
                if (!CheckAuth(ctx.Request)) { ctx.Response.StatusCode = 401; return; }
                var st = BuildStatePayload();
                await WriteJsonAsync(ctx.Response, new { state = st, playing = _player.Status == PlaybackStatus.Playing, positionMs = _player.PositionMs, durationMs = _player.DurationMs });
            }
            else if (path == "/api/events")
            {
                if (!CheckAuth(ctx.Request)) { ctx.Response.StatusCode = 401; return; }
                ctx.Response.ContentType = "text/event-stream; charset=utf-8";
                ctx.Response.Headers["Cache-Control"] = "no-cache";
                var initJson = JsonSerializer.Serialize(BuildStatePayload());
                var chunk = Encoding.UTF8.GetBytes($"event: state\ndata: {initJson}\n\n");
                await ctx.Response.OutputStream.WriteAsync(chunk);
                await ctx.Response.OutputStream.FlushAsync();
            }
            else if (path == "/api/cmd" && ctx.Request.HttpMethod == "POST")
            {
                if (!CheckAuth(ctx.Request)) { ctx.Response.StatusCode = 401; return; }
                using var sr = new StreamReader(ctx.Request.InputStream);
                using var doc = JsonDocument.Parse(await sr.ReadToEndAsync());
                var cmd = doc.RootElement.TryGetProperty("cmd", out var cEl) ? (cEl.GetString() ?? "")
                        : doc.RootElement.TryGetProperty("command", out var c2) ? (c2.GetString() ?? "") : "";
                long posMs = doc.RootElement.TryGetProperty("positionMs", out var pm) ? pm.GetInt64() : 0;
                float? vol = doc.RootElement.TryGetProperty("volume", out var vEl) ? (float)vEl.GetDouble() : null;
                DispatchCommand(cmd, posMs, vol);
                ctx.Response.StatusCode = 200;
            }
            else if (path.StartsWith("/api/command/", StringComparison.OrdinalIgnoreCase))
            {
                if (!CheckAuth(ctx.Request)) { ctx.Response.StatusCode = 401; return; }
                var cmd = path["/api/command/".Length..];
                DispatchCommand(cmd);
                ctx.Response.StatusCode = 200;
            }
            else
            {
                var file = path == "/" ? "index.html" : path.TrimStart('/');
                var fullRemote = Path.GetFullPath(Path.Combine(AppPaths.AssetsDir, "remote"));
                var disk = Path.GetFullPath(Path.Combine(fullRemote, file));
                if (disk.StartsWith(fullRemote, StringComparison.OrdinalIgnoreCase) && File.Exists(disk))
                {
                    ctx.Response.ContentType = file.EndsWith(".css") ? "text/css" : file.EndsWith(".js") ? "application/javascript" : "text/html";
                    var bytes = await File.ReadAllBytesAsync(disk);
                    await ctx.Response.OutputStream.WriteAsync(bytes);
                }
                else
                {
                    ctx.Response.StatusCode = 404;
                }
            }
        }
        catch { }
        finally { try { ctx.Response.Close(); } catch { } }
    }

    private static async Task WriteJsonAsync(HttpListenerResponse resp, object payload)
    {
        var bytes = Encoding.UTF8.GetBytes(JsonSerializer.Serialize(payload));
        resp.ContentType = "application/json; charset=utf-8";
        await resp.OutputStream.WriteAsync(bytes);
    }

    public static string GetLocalIPv4()
    {
        if (!string.IsNullOrWhiteSpace(AppSettings.Current.RemoteAddress))
            return AppSettings.Current.RemoteAddress;
        foreach (var addr in Dns.GetHostAddresses(Dns.GetHostName()))
        {
            if (addr.AddressFamily == AddressFamily.InterNetwork && !IPAddress.IsLoopback(addr))
                return addr.ToString();
        }
        return "127.0.0.1";
    }

    public void Stop()
    {
        _cts?.Cancel();
        try { _listener?.Stop(); } catch { }
        _listener = null;
        _pairedTokens.Clear();
    }

    public void Dispose() => Stop();
}
