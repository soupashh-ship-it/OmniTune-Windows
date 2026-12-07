using System;
using System.IO;
using System.Net.Http;
using System.Net.Security;
using System.Net.Sockets;
using System.Text;
using System.Text.Json;
using System.Threading;
using System.Threading.Tasks;
using OmniTune.Audio;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Core.Storage;
using OmniTune.Services.YouTube;

namespace OmniTune.Services.Cast;

public enum CastPlayState { Idle, Loading, Playing, Paused, Ended }

public sealed class CastStatus
{
    public bool Connected { get; set; }
    public CastPlayState State { get; set; } = CastPlayState.Idle;
    public long PositionMs { get; set; }
    public long DurationMs { get; set; }
    public int VolumePercent { get; set; } = 70;
    public bool Muted { get; set; }
}

public sealed class CastingService : IDisposable
{
    private const string NsConnection = "urn:x-cast:com.google.cast.tp.connection";
    private const string NsHeartbeat = "urn:x-cast:com.google.cast.tp.heartbeat";
    private const string NsReceiver = "urn:x-cast:com.google.cast.receiver";
    private const string NsMedia = "urn:x-cast:com.google.cast.media";
    private const string DefaultMediaReceiverId = "CC1AD845";

    private readonly CastDiscoveryService _discovery;
    private readonly YouTubeStreamService _yt;
    private readonly CastMediaServer _server = new();

    private TcpClient? _castTcp;
    private SslStream? _castSsl;
    private CancellationTokenSource? _sessionCts;
    private string _mediaTransportId = "";
    private long _mediaSessionId;
    private int _requestId = 1;
    private int _loadedGeneration;
    private readonly SemaphoreSlim _sendLock = new(1, 1);

    public CastDevice? ActiveDevice { get; private set; }
    public CastStatus Status { get; } = new();
    public bool IsConnected => ActiveDevice != null && Status.Connected;

    public event Action? OnChanged;
    public event Action? OnTrackEnded;
    public event Action<string, bool>? OnToast;

    public CastingService(CastDiscoveryService discovery, YouTubeStreamService yt)
    {
        _discovery = discovery;
        _yt = yt;
    }

    public Task<List<CastDevice>> DiscoverAsync(CancellationToken ct = default) => _discovery.DiscoverAsync(ct);

    public async Task<bool> ConnectAsync(CastDevice device, Track? currentTrack = null, long startMs = 0, bool autoplay = false)
    {
        await DisconnectAsync(stopDevicePlayback: false);
        ActiveDevice = device;
        Status.Connected = true;
        Status.State = CastPlayState.Idle;
        Status.PositionMs = startMs;
        AppSettings.Current.CastDevice = device.Id;
        AppSettings.Current.CastDeviceName = device.Name;
        AppSettings.Current.CastDeviceAddress = device.Address;
        AppSettings.Current.CastDeviceKind = device.Kind;
        AppSettings.Current.MarkDirty();

        if (!_server.Start(device.Ip))
        {
            await DisconnectAsync(false);
            OnToast?.Invoke("Failed to start local Cast media server", true);
            return false;
        }

        _sessionCts = new CancellationTokenSource();
        var ct = _sessionCts.Token;

        if (device.Kind == "cast")
        {
            if (!await ConnectCastv2Async(device, ct))
            {
                await DisconnectAsync(false);
                OnToast?.Invoke($"Could not reach Chromecast '{device.Name}'", true);
                return false;
            }
            _ = Task.Run(() => Castv2LoopAsync(ct), ct);
        }
        else
        {
            await UpnpInitStateAsync(device, ct);
            _ = Task.Run(() => UpnpPollLoopAsync(device, ct), ct);
        }

        OnChanged?.Invoke();
        if (currentTrack != null)
            await PlayTrackAsync(currentTrack, startMs, autoplay);
        return true;
    }

    public async Task PlayTrackAsync(Track track, long startMs = 0, bool autoplay = true)
    {
        if (ActiveDevice == null || _sessionCts == null) return;
        int gen = Interlocked.Increment(ref _loadedGeneration);
        Status.State = CastPlayState.Loading;
        Status.PositionMs = startMs;
        Status.DurationMs = track.DurationMs;
        OnChanged?.Invoke();

        string mediaUrl = "";
        string mime = "audio/mp4";

        if (track.IsRadio && !string.IsNullOrEmpty(track.StreamUrl))
        {
            mediaUrl = track.StreamUrl;
            mime = "audio/mpeg";
        }
        else if (!string.IsNullOrEmpty(track.LocalPath) && File.Exists(track.LocalPath))
        {
            var ext = Path.GetExtension(track.LocalPath).ToLowerInvariant();
            mime = ext switch { ".mp3" => "audio/mpeg", ".flac" => "audio/flac", ".wav" => "audio/wav", ".ogg" => "audio/ogg", ".webm" => "audio/webm", _ => "audio/mp4" };
            mediaUrl = _server.PublishFile(track.LocalPath, mime, ext);
        }
        else
        {
            var res = await _yt.ResolveAudioStreamAsync(track, AudioQuality.High, _sessionCts.Token);
            if (res == null || gen != _loadedGeneration) return;
            mime = res.Value.MimeType;
            var ext = mime.Contains("webm", StringComparison.OrdinalIgnoreCase) ? "webm" : "m4a";
            mediaUrl = _server.PublishRemoteProxy(res.Value.Url, mime, ext);
        }

        var cover = MediaImage.Pick(track.Album.Images, 500)?.Url ?? "";
        if (ActiveDevice.Kind == "cast")
            await Castv2LoadAsync(track, mediaUrl, mime, cover, startMs, autoplay);
        else
            await UpnpLoadAsync(ActiveDevice, track, mediaUrl, mime, cover, startMs, autoplay);
    }

    private async Task UpnpLoadAsync(CastDevice d, Track track, string mediaUrl, string mime, string cover, long startMs, bool autoplay)
    {
        var meta = CastProtocol.BuildDidlLite(track.Name, track.ArtistLine, track.Album.Name, cover, mediaUrl, mime, track.DurationMs, track.IsRadio);
        var (ok, _, _) = await SendSoapAsync(d.AvTransportUrl, CastProtocol.AvTransportService, "SetAVTransportURI",
            [("InstanceID", "0"), ("CurrentURI", mediaUrl), ("CurrentURIMetaData", meta)]);

        // If the DLNA/Sonos renderer rejects the original container, decode/transcode to 16-bit WAV and retry
        if (!ok && !track.IsRadio && !mime.Equals("audio/wav", StringComparison.OrdinalIgnoreCase) &&
            !string.IsNullOrEmpty(track.LocalPath) && File.Exists(track.LocalPath))
        {
            try
            {
                var wavCache = Path.Combine(AppPaths.AudioCacheDir, $"cast_{Math.Abs(track.LocalPath.GetHashCode()):X8}.wav");
                var wavUrl = _server.PublishTranscodedWav(track.LocalPath, wavCache);
                var wavMeta = CastProtocol.BuildDidlLite(track.Name, track.ArtistLine, track.Album.Name, cover, wavUrl, "audio/wav", track.DurationMs, false);
                (ok, _, _) = await SendSoapAsync(d.AvTransportUrl, CastProtocol.AvTransportService, "SetAVTransportURI",
                    [("InstanceID", "0"), ("CurrentURI", wavUrl), ("CurrentURIMetaData", wavMeta)]);
            }
            catch { }
        }

        if (startMs > 2000)
            await SendSoapAsync(d.AvTransportUrl, CastProtocol.AvTransportService, "Seek",
                [("InstanceID", "0"), ("Unit", "REL_TIME"), ("Target", CastProtocol.FormatHms(startMs))]);
        if (autoplay)
            await SendSoapAsync(d.AvTransportUrl, CastProtocol.AvTransportService, "Play", [("InstanceID", "0"), ("Speed", "1")]);
        Status.State = autoplay ? CastPlayState.Playing : CastPlayState.Paused;
        OnChanged?.Invoke();
    }

    public async Task TogglePauseAsync()
    {
        if (ActiveDevice == null) return;
        bool pause = Status.State == CastPlayState.Playing;
        if (ActiveDevice.Kind == "cast")
            await SendMediaCommandAsync(pause ? "PAUSE" : "PLAY");
        else
            await SendSoapAsync(ActiveDevice.AvTransportUrl, CastProtocol.AvTransportService, pause ? "Pause" : "Play",
                pause ? [("InstanceID", "0")] : [("InstanceID", "0"), ("Speed", "1")]);
        Status.State = pause ? CastPlayState.Paused : CastPlayState.Playing;
        OnChanged?.Invoke();
    }

    public async Task SeekAsync(long ms)
    {
        if (ActiveDevice == null) return;
        if (ActiveDevice.Kind == "cast")
            await SendMediaCommandAsync("SEEK", currentTime: ms / 1000.0);
        else
            await SendSoapAsync(ActiveDevice.AvTransportUrl, CastProtocol.AvTransportService, "Seek",
                [("InstanceID", "0"), ("Unit", "REL_TIME"), ("Target", CastProtocol.FormatHms(ms))]);
        Status.PositionMs = ms;
        OnChanged?.Invoke();
    }

    public async Task SetVolumeAsync(int percent)
    {
        if (ActiveDevice == null) return;
        percent = Math.Clamp(percent, 0, 100);
        if (ActiveDevice.Kind == "cast")
        {
            int rid = Interlocked.Increment(ref _requestId);
            await SendCastAsync("sender-0", "receiver-0", NsReceiver,
                JsonSerializer.Serialize(new { type = "SET_VOLUME", volume = new { level = percent / 100.0 }, requestId = rid }));
        }
        else if (!string.IsNullOrEmpty(ActiveDevice.RenderingControlUrl))
        {
            await SendSoapAsync(ActiveDevice.RenderingControlUrl, CastProtocol.RenderingControlService, "SetVolume",
                [("InstanceID", "0"), ("Channel", "Master"), ("DesiredVolume", percent.ToString())]);
        }
        Status.VolumePercent = percent;
        OnChanged?.Invoke();
    }

    public async Task DisconnectAsync(bool stopDevicePlayback = true)
    {
        _sessionCts?.Cancel();
        if (ActiveDevice != null && stopDevicePlayback)
        {
            try
            {
                if (ActiveDevice.Kind == "cast")
                    await SendCastAsync("sender-0", "receiver-0", NsReceiver, JsonSerializer.Serialize(new { type = "STOP", requestId = Interlocked.Increment(ref _requestId) }));
                else
                    await SendSoapAsync(ActiveDevice.AvTransportUrl, CastProtocol.AvTransportService, "Stop", [("InstanceID", "0")]);
            }
            catch { }
        }
        try { _castSsl?.Dispose(); } catch { }
        try { _castTcp?.Dispose(); } catch { }
        _castSsl = null; _castTcp = null;
        _mediaTransportId = ""; _mediaSessionId = 0;
        ActiveDevice = null;
        Status.Connected = false;
        Status.State = CastPlayState.Idle;
        _server.Stop();
        OnChanged?.Invoke();
    }

    // ---- CASTV2 internals ----
    private async Task<bool> ConnectCastv2Async(CastDevice d, CancellationToken ct)
    {
        try
        {
            _castTcp = new TcpClient();
            using var conCts = CancellationTokenSource.CreateLinkedTokenSource(ct);
            conCts.CancelAfter(4000);
            await _castTcp.ConnectAsync(d.Ip, d.Port > 0 ? d.Port : 8009, conCts.Token);
            _castSsl = new SslStream(_castTcp.GetStream(), false, (_, _, _, _) => true);
            await _castSsl.AuthenticateAsClientAsync(d.Ip);
            await SendCastAsync("sender-0", "receiver-0", NsConnection, """{"type":"CONNECT"}""");
            await SendCastAsync("sender-0", "receiver-0", NsReceiver, JsonSerializer.Serialize(new { type = "GET_STATUS", requestId = Interlocked.Increment(ref _requestId) }));
            return true;
        }
        catch { return false; }
    }

    private async Task Castv2LoadAsync(Track track, string mediaUrl, string mime, string cover, long startMs, bool autoplay)
    {
        if (string.IsNullOrEmpty(_mediaTransportId))
        {
            int rid = Interlocked.Increment(ref _requestId);
            await SendCastAsync("sender-0", "receiver-0", NsReceiver,
                JsonSerializer.Serialize(new { type = "LAUNCH", appId = DefaultMediaReceiverId, requestId = rid }));
            for (int i = 0; i < 30 && string.IsNullOrEmpty(_mediaTransportId); i++)
                await Task.Delay(150);
        }
        if (string.IsNullOrEmpty(_mediaTransportId)) return;

        await SendCastAsync("sender-0", _mediaTransportId, NsConnection, """{"type":"CONNECT"}""");
        int loadId = Interlocked.Increment(ref _requestId);
        var payload = new
        {
            type = "LOAD",
            requestId = loadId,
            autoplay,
            currentTime = startMs / 1000.0,
            media = new
            {
                contentId = mediaUrl,
                contentType = mime,
                streamType = track.IsRadio ? "LIVE" : "BUFFERED",
                duration = track.DurationMs > 0 ? track.DurationMs / 1000.0 : (double?)null,
                metadata = new
                {
                    metadataType = 3,
                    title = track.Name,
                    artist = track.ArtistLine,
                    albumName = track.Album.Name,
                    images = string.IsNullOrEmpty(cover) ? Array.Empty<object>() : [new { url = cover }]
                }
            }
        };
        await SendCastAsync("sender-0", _mediaTransportId, NsMedia, JsonSerializer.Serialize(payload));
    }

    private async Task SendMediaCommandAsync(string type, double? currentTime = null)
    {
        if (string.IsNullOrEmpty(_mediaTransportId) || _mediaSessionId == 0) return;
        int rid = Interlocked.Increment(ref _requestId);
        object body = currentTime.HasValue
            ? new { type, mediaSessionId = _mediaSessionId, currentTime = currentTime.Value, requestId = rid }
            : new { type, mediaSessionId = _mediaSessionId, requestId = rid };
        await SendCastAsync("sender-0", _mediaTransportId, NsMedia, JsonSerializer.Serialize(body));
    }

    private async Task SendCastAsync(string src, string dst, string ns, string json)
    {
        if (_castSsl == null) return;
        await _sendLock.WaitAsync();
        try
        {
            var bytes = CastProtocol.EncodeCastMessage(src, dst, ns, json);
            await _castSsl.WriteAsync(bytes);
            await _castSsl.FlushAsync();
        }
        catch { }
        finally { _sendLock.Release(); }
    }

    private async Task Castv2LoopAsync(CancellationToken ct)
    {
        var hbTask = Task.Run(async () =>
        {
            while (!ct.IsCancellationRequested && _castSsl != null)
            {
                await SendCastAsync("sender-0", "receiver-0", NsHeartbeat, """{"type":"PING"}""");
                try { await Task.Delay(5000, ct); } catch { break; }
            }
        }, ct);

        try
        {
            var hdr = new byte[4];
            while (!ct.IsCancellationRequested && _castSsl != null)
            {
                int r = await ReadExactAsync(_castSsl, hdr, ct);
                if (r < 4) break;
                int len = (hdr[0] << 24) | (hdr[1] << 16) | (hdr[2] << 8) | hdr[3];
                if (len <= 0 || len > 1_048_576) break;
                var body = new byte[len];
                if (await ReadExactAsync(_castSsl, body, ct) < len) break;

                var dec = CastProtocol.DecodeCastMessage(body);
                if (dec == null) continue;
                HandleCastMessage(dec.Value.Namespace, dec.Value.Payload);
            }
        }
        catch { }
        if (!ct.IsCancellationRequested && ActiveDevice?.Kind == "cast")
        {
            _ = DisconnectAsync(false);
            OnToast?.Invoke("Cast device disconnected", true);
        }
    }

    private void HandleCastMessage(string ns, string json)
    {
        try
        {
            using var doc = JsonDocument.Parse(json);
            var root = doc.RootElement;
            var type = root.TryGetProperty("type", out var tEl) ? (tEl.GetString() ?? "") : "";
            if (ns == NsHeartbeat && type == "PING")
            {
                _ = SendCastAsync("sender-0", "receiver-0", NsHeartbeat, """{"type":"PONG"}""");
            }
            else if (ns == NsReceiver && type == "RECEIVER_STATUS" && root.TryGetProperty("status", out var st))
            {
                if (st.TryGetProperty("volume", out var vol) && vol.TryGetProperty("level", out var lvl))
                    Status.VolumePercent = Math.Clamp((int)Math.Round(lvl.GetDouble() * 100), 0, 100);
                if (st.TryGetProperty("applications", out var apps) && apps.ValueKind == JsonValueKind.Array)
                {
                    foreach (var app in apps.EnumerateArray())
                    {
                        if (app.TryGetProperty("appId", out var aid) && aid.GetString() == DefaultMediaReceiverId &&
                            app.TryGetProperty("transportId", out var tid))
                        {
                            _mediaTransportId = tid.GetString() ?? "";
                        }
                    }
                }
                OnChanged?.Invoke();
            }
            else if (ns == NsMedia && type == "MEDIA_STATUS" && root.TryGetProperty("status", out var list) && list.ValueKind == JsonValueKind.Array)
            {
                foreach (var ms in list.EnumerateArray())
                {
                    if (ms.TryGetProperty("mediaSessionId", out var sid)) _mediaSessionId = sid.GetInt64();
                    if (ms.TryGetProperty("currentTime", out var ctEl)) Status.PositionMs = (long)(ctEl.GetDouble() * 1000);
                    var pState = ms.TryGetProperty("playerState", out var ps) ? (ps.GetString() ?? "") : "";
                    var idle = ms.TryGetProperty("idleReason", out var ir) ? (ir.GetString() ?? "") : "";
                    Status.State = pState switch
                    {
                        "PLAYING" => CastPlayState.Playing,
                        "PAUSED" => CastPlayState.Paused,
                        "BUFFERING" => CastPlayState.Loading,
                        _ => CastPlayState.Idle
                    };
                    if (pState == "IDLE" && idle == "FINISHED")
                    {
                        Status.State = CastPlayState.Ended;
                        OnTrackEnded?.Invoke();
                    }
                    OnChanged?.Invoke();
                }
            }
        }
        catch { }
    }

    private static async Task<int> ReadExactAsync(Stream s, byte[] buf, CancellationToken ct)
    {
        int total = 0;
        while (total < buf.Length)
        {
            int n = await s.ReadAsync(buf.AsMemory(total, buf.Length - total), ct);
            if (n <= 0) return total;
            total += n;
        }
        return total;
    }

    // ---- UPnP / DLNA / Sonos internals ----
    private async Task UpnpInitStateAsync(CastDevice d, CancellationToken ct)
    {
        if (!string.IsNullOrEmpty(d.RenderingControlUrl))
        {
            var (_, vals, _) = await SendSoapAsync(d.RenderingControlUrl, CastProtocol.RenderingControlService, "GetVolume",
                [("InstanceID", "0"), ("Channel", "Master")], ct);
            if (vals.TryGetValue("CurrentVolume", out var cv) && int.TryParse(cv, out int v))
                Status.VolumePercent = Math.Clamp(v, 0, 100);
        }
    }

    private async Task UpnpPollLoopAsync(CastDevice d, CancellationToken ct)
    {
        while (!ct.IsCancellationRequested && ActiveDevice?.Id == d.Id)
        {
            try
            {
                await Task.Delay(1000, ct);
                var (okT, valsT, _) = await SendSoapAsync(d.AvTransportUrl, CastProtocol.AvTransportService, "GetTransportInfo", [("InstanceID", "0")], ct);
                var (okP, valsP, _) = await SendSoapAsync(d.AvTransportUrl, CastProtocol.AvTransportService, "GetPositionInfo", [("InstanceID", "0")], ct);
                if (!okT) continue;
                var ts = valsT.GetValueOrDefault("CurrentTransportState", "");
                if (okP && valsP.TryGetValue("RelTime", out var rt))
                {
                    long ms = CastProtocol.ParseHms(rt);
                    if (ms >= 0) Status.PositionMs = ms;
                }
                var prev = Status.State;
                Status.State = ts switch
                {
                    "PLAYING" => CastPlayState.Playing,
                    "PAUSED_PLAYBACK" => CastPlayState.Paused,
                    "TRANSITIONING" => CastPlayState.Loading,
                    _ => CastPlayState.Idle
                };
                if (prev == CastPlayState.Playing && Status.State == CastPlayState.Idle &&
                    Status.DurationMs > 0 && Status.PositionMs + 5000 >= Status.DurationMs)
                {
                    Status.State = CastPlayState.Ended;
                    OnTrackEnded?.Invoke();
                }
                OnChanged?.Invoke();
            }
            catch { }
        }
    }

    private static async Task<(bool Ok, System.Collections.Generic.Dictionary<string, string> Values, string Error)> SendSoapAsync(
        string controlUrl, string serviceType, string action, (string Name, string Value)[] args, CancellationToken ct = default)
    {
        if (string.IsNullOrEmpty(controlUrl)) return (false, [], "No control URL");
        try
        {
            var env = CastProtocol.BuildSoapEnvelope(serviceType, action, args);
            using var req = new HttpRequestMessage(HttpMethod.Post, controlUrl)
            {
                Content = new StringContent(env, Encoding.UTF8, "text/xml")
            };
            req.Headers.TryAddWithoutValidation("SOAPACTION", $"\"{serviceType}#{action}\"");
            using var resp = await HttpHelper.Client.SendAsync(req, ct);
            var body = await resp.Content.ReadAsStringAsync(ct);
            return CastProtocol.ParseSoapAnswer(body);
        }
        catch (Exception ex) { return (false, [], ex.Message); }
    }

    public void Dispose()
    {
        _sessionCts?.Cancel();
        _server.Dispose();
    }
}
