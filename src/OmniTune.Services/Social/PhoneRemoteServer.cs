using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Net;
using System.Net.NetworkInformation;
using System.Net.Sockets;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.Json.Serialization;
using System.Text.RegularExpressions;
using System.Threading;
using System.Threading.Tasks;
using OmniTune.Audio;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Core.Storage;
using QRCoder;

namespace OmniTune.Services.Social;

public sealed record LanAdapterInfo(string Ip, string Name, string Description, bool IsVirtual, string Kind);

public sealed class RemoteDevice
{
    public string Id { get; set; } = "";
    public string Name { get; set; } = "Phone";
    public string TokenHash { get; set; } = "";
    public long PairedAt { get; set; }
    public long LastSeen { get; set; }
}

public sealed class RemoteLibrarySnapshot
{
    public List<Playlist> Playlists { get; init; } = [];
    public List<Album> Albums { get; init; } = [];
    public List<Artist> Artists { get; init; } = [];
}

public sealed class RemoteHostBridge
{
    public Func<Track, bool>? IsLiked { get; init; }
    public Func<Track, bool>? CanLike { get; init; }
    public Action<Track>? ToggleLike { get; init; }
    public Action? ToggleSmartShuffle { get; init; }
    public Func<string>? GetShuffleMode { get; init; }
    public Func<string>? GetContextName { get; init; }
    public Func<string?>? GetCastDeviceName { get; init; }
    public Func<(string DarkBase, string DarkOn, string LightBase, string LightOn)>? GetAccentHex { get; init; }
    public Func<string?>? GetCurrentLyricLine { get; init; }
    public Func<string, string?>? Translate { get; init; }
    public Func<RemoteLibrarySnapshot>? GetLibrary { get; init; }
    public Func<string, CancellationToken, Task<(List<Track> Tracks, List<Album> Albums, List<Artist> Artists)>>? SearchAsync { get; init; }
    public Func<string, CancellationToken, Task<Album?>>? GetAlbumAsync { get; init; }
    public Func<string, CancellationToken, Task<(Playlist? Meta, List<Track> Tracks, int Total)>>? GetPlaylistAsync { get; init; }
    public Func<string, CancellationToken, Task<ArtistPageData?>>? GetArtistAsync { get; init; }
    public Func<Func<Task>, Task>? DispatchUiAsync { get; init; }
    public Action<string>? ShowToast { get; init; }
}

/// <summary>
/// DPAPI-protected remote device store persisted at AppPaths.BaseDir/remote.dat.
/// </summary>
public sealed class RemoteDeviceStore
{
    private sealed class StoreDto
    {
        public int v { get; set; } = 1;
        public string secret { get; set; } = "";
        public List<RemoteDevice> devices { get; set; } = [];
    }

    private readonly string _path;
    private readonly object _lock = new();
    private string _pairingSecret = "";
    private readonly List<RemoteDevice> _devices = [];
    private bool _dirty;
    private long _lastSavedUnix;

    public RemoteDeviceStore(string? path = null)
    {
        _path = path ?? Path.Combine(AppPaths.BaseDir, "remote.dat");
    }

    public string PairingSecret
    {
        get { lock (_lock) { EnsureLoaded(); return _pairingSecret; } }
    }

    public List<RemoteDevice> GetDevices()
    {
        lock (_lock)
        {
            EnsureLoaded();
            return _devices.Select(d => new RemoteDevice
            {
                Id = d.Id,
                Name = d.Name,
                TokenHash = d.TokenHash,
                PairedAt = d.PairedAt,
                LastSeen = d.LastSeen
            }).ToList();
        }
    }

    public void Load()
    {
        lock (_lock)
        {
            LoadLocked();
        }
    }

    private void EnsureLoaded()
    {
        if (string.IsNullOrEmpty(_pairingSecret))
            LoadLocked();
    }

    private void LoadLocked()
    {
        _devices.Clear();
        if (File.Exists(_path))
        {
            try
            {
                var enc = File.ReadAllBytes(_path);
                var plain = UnprotectBytes(enc);
                if (plain.Length > 0)
                {
                    var dto = JsonSerializer.Deserialize<StoreDto>(plain);
                    if (dto != null)
                    {
                        _pairingSecret = dto.secret ?? "";
                        if (dto.devices != null) _devices.AddRange(dto.devices.Where(d => !string.IsNullOrEmpty(d.Id) && !string.IsNullOrEmpty(d.TokenHash)));
                    }
                }
            }
            catch (Exception ex)
            {
                AppLogger.Warn("RemoteAuth", $"Could not read remote.dat: {ex.Message}");
            }
        }
        if (string.IsNullOrEmpty(_pairingSecret))
        {
            _pairingSecret = RandomBase64Url(16);
            SaveLocked();
        }
    }

    public void RotateSecret()
    {
        lock (_lock)
        {
            _pairingSecret = RandomBase64Url(16);
            SaveLocked();
        }
    }

    public (string Token, RemoteDevice Device)? Pair(string secret, string deviceName, long nowUnix)
    {
        lock (_lock)
        {
            EnsureLoaded();
            if (string.IsNullOrEmpty(secret)) return null;
            byte[] given = Encoding.UTF8.GetBytes(secret.Trim());
            byte[] expected = Encoding.UTF8.GetBytes(_pairingSecret);
            if (given.Length != expected.Length || !CryptographicOperations.FixedTimeEquals(given, expected))
                return null;

            string token = RandomBase64Url(32);
            string hash = Sha256Hex(token);
            var dev = new RemoteDevice
            {
                Id = Convert.ToHexString(RandomNumberGenerator.GetBytes(8)).ToLowerInvariant(),
                Name = string.IsNullOrWhiteSpace(deviceName) ? "Phone" : deviceName,
                TokenHash = hash,
                PairedAt = nowUnix,
                LastSeen = nowUnix
            };
            _devices.Add(dev);
            while (_devices.Count > 32) _devices.RemoveAt(0);
            SaveLocked();
            return (token, dev);
        }
    }

    public RemoteDevice? Authenticate(string? bearerToken, long nowUnix)
    {
        if (string.IsNullOrWhiteSpace(bearerToken)) return null;
        string hash = Sha256Hex(bearerToken.Trim());
        byte[] target = Encoding.ASCII.GetBytes(hash);

        lock (_lock)
        {
            EnsureLoaded();
            foreach (var d in _devices)
            {
                byte[] candidate = Encoding.ASCII.GetBytes(d.TokenHash);
                if (candidate.Length == target.Length && CryptographicOperations.FixedTimeEquals(candidate, target))
                {
                    if (nowUnix - d.LastSeen >= 60)
                    {
                        d.LastSeen = nowUnix;
                        _dirty = true;
                    }
                    return d;
                }
            }
        }
        return null;
    }

    public bool Revoke(string deviceId)
    {
        lock (_lock)
        {
            EnsureLoaded();
            int removed = _devices.RemoveAll(d => string.Equals(d.Id, deviceId, StringComparison.Ordinal));
            if (removed > 0) SaveLocked();
            return removed > 0;
        }
    }

    public void SaveIfDirty(long nowUnix, long intervalSec = 300)
    {
        lock (_lock)
        {
            if (_dirty && nowUnix - _lastSavedUnix >= intervalSec)
                SaveLocked();
        }
    }

    private void SaveLocked()
    {
        try
        {
            var dir = Path.GetDirectoryName(_path);
            if (!string.IsNullOrEmpty(dir)) Directory.CreateDirectory(dir);
            var json = JsonSerializer.SerializeToUtf8Bytes(new StoreDto
            {
                v = 1,
                secret = _pairingSecret,
                devices = _devices
            });
            var enc = ProtectBytes(json);
            var tmp = _path + ".tmp";
            File.WriteAllBytes(tmp, enc);
            File.Move(tmp, _path, overwrite: true);
            _dirty = false;
            _lastSavedUnix = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
        }
        catch (Exception ex)
        {
            AppLogger.Warn("RemoteAuth", $"Could not persist remote.dat: {ex.Message}");
        }
    }

    public static string RandomBase64Url(int bytes)
    {
        var b = RandomNumberGenerator.GetBytes(bytes);
        return Convert.ToBase64String(b).TrimEnd('=').Replace('+', '-').Replace('/', '_');
    }

    public static string Sha256Hex(string input)
    {
        var hash = SHA256.HashData(Encoding.UTF8.GetBytes(input));
        return Convert.ToHexString(hash).ToLowerInvariant();
    }

    public static string DeviceNameFromUserAgent(string? ua)
    {
        if (string.IsNullOrWhiteSpace(ua)) return "Phone";
        string os = ua.Contains("iPhone", StringComparison.OrdinalIgnoreCase) ? "iPhone"
            : ua.Contains("iPad", StringComparison.OrdinalIgnoreCase) ? "iPad"
            : ua.Contains("Android", StringComparison.OrdinalIgnoreCase) ? "Android"
            : ua.Contains("Macintosh", StringComparison.OrdinalIgnoreCase) || ua.Contains("Mac OS X", StringComparison.OrdinalIgnoreCase) ? "Mac"
            : ua.Contains("Windows", StringComparison.OrdinalIgnoreCase) ? "Windows"
            : ua.Contains("Linux", StringComparison.OrdinalIgnoreCase) ? "Linux" : "";

        string browser = ua.Contains("EdgiOS/", StringComparison.OrdinalIgnoreCase) || ua.Contains("EdgA/", StringComparison.OrdinalIgnoreCase) || ua.Contains("Edg/", StringComparison.OrdinalIgnoreCase) ? "Edge"
            : ua.Contains("SamsungBrowser/", StringComparison.OrdinalIgnoreCase) ? "Samsung Internet"
            : ua.Contains("OPR/", StringComparison.OrdinalIgnoreCase) || ua.Contains("OPT/", StringComparison.OrdinalIgnoreCase) ? "Opera"
            : ua.Contains("FxiOS/", StringComparison.OrdinalIgnoreCase) || ua.Contains("Firefox/", StringComparison.OrdinalIgnoreCase) ? "Firefox"
            : ua.Contains("CriOS/", StringComparison.OrdinalIgnoreCase) || ua.Contains("Chrome/", StringComparison.OrdinalIgnoreCase) ? "Chrome"
            : ua.Contains("Safari/", StringComparison.OrdinalIgnoreCase) ? "Safari" : "";

        if (!string.IsNullOrEmpty(os) && !string.IsNullOrEmpty(browser)) return $"{os} · {browser}";
        if (!string.IsNullOrEmpty(os)) return os;
        if (!string.IsNullOrEmpty(browser)) return browser;
        return "Phone";
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct DATA_BLOB { public int cbData; public IntPtr pbData; }

    [DllImport("crypt32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    private static extern bool CryptProtectData(ref DATA_BLOB pDataIn, string szDataDescr, IntPtr pOptionalEntropy, IntPtr pvReserved, IntPtr pPromptStruct, int dwFlags, out DATA_BLOB pDataOut);

    [DllImport("crypt32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    private static extern bool CryptUnprotectData(ref DATA_BLOB pDataIn, IntPtr ppszDataDescr, IntPtr pOptionalEntropy, IntPtr pvReserved, IntPtr pPromptStruct, int dwFlags, out DATA_BLOB pDataOut);

    [DllImport("kernel32.dll")]
    private static extern IntPtr LocalFree(IntPtr hMem);

    private static byte[] ProtectBytes(byte[] plain)
    {
        if (!OperatingSystem.IsWindows()) return plain;
        var inHandle = GCHandle.Alloc(plain, GCHandleType.Pinned);
        var outBlob = new DATA_BLOB();
        try
        {
            var inBlob = new DATA_BLOB { cbData = plain.Length, pbData = inHandle.AddrOfPinnedObject() };
            if (!CryptProtectData(ref inBlob, "OmniTune remote", IntPtr.Zero, IntPtr.Zero, IntPtr.Zero, 0x01 /* CRYPTPROTECT_UI_FORBIDDEN */, out outBlob))
                throw new InvalidOperationException("DPAPI CryptProtectData failed");
            var res = new byte[outBlob.cbData];
            Marshal.Copy(outBlob.pbData, res, 0, res.Length);
            return res;
        }
        finally
        {
            inHandle.Free();
            if (outBlob.pbData != IntPtr.Zero) LocalFree(outBlob.pbData);
        }
    }

    private static byte[] UnprotectBytes(byte[] cipher)
    {
        if (!OperatingSystem.IsWindows()) return cipher;
        var inHandle = GCHandle.Alloc(cipher, GCHandleType.Pinned);
        var outBlob = new DATA_BLOB();
        try
        {
            var inBlob = new DATA_BLOB { cbData = cipher.Length, pbData = inHandle.AddrOfPinnedObject() };
            if (!CryptUnprotectData(ref inBlob, IntPtr.Zero, IntPtr.Zero, IntPtr.Zero, IntPtr.Zero, 0x01 /* CRYPTPROTECT_UI_FORBIDDEN */, out outBlob))
                return [];
            var res = new byte[outBlob.cbData];
            Marshal.Copy(outBlob.pbData, res, 0, res.Length);
            return res;
        }
        finally
        {
            inHandle.Free();
            if (outBlob.pbData != IntPtr.Zero) LocalFree(outBlob.pbData);
        }
    }
}

/// <summary>
/// Real-time LAN Phone Remote HTTP + persistent SSE server with DPAPI device pairing,
/// brute-force rate limiting, DNS-rebinding Host validation, dynamic theme CSS, and
/// complete catalog/search/library/cover endpoints.
/// </summary>
public sealed class PhoneRemoteServer : IDisposable
{
    private const string CspHeader =
        "default-src 'none'; script-src 'self'; style-src 'self'; font-src 'self'; connect-src 'self'; " +
        "img-src 'self' blob: data: https: http:; base-uri 'none'; form-action 'none'; frame-ancestors 'none'";

    private sealed class SseClient
    {
        public required string ClientId { get; init; }
        public required string DeviceId { get; init; }
        public required string DeviceName { get; init; }
        public required TcpClient Tcp { get; init; }
        public required Stream Output { get; init; }
        public SemaphoreSlim WriteGate { get; } = new(1, 1);
        public long LastSentMs;
        public volatile bool Closed;
    }

    private sealed class HttpReq
    {
        public required string Method { get; init; }
        public required string Path { get; init; }
        public required string RawQuery { get; init; }
        public required Dictionary<string, string> Headers { get; init; }
        public required string PeerIp { get; init; }
        public required byte[] Body { get; init; }

        public string Header(string name) => Headers.TryGetValue(name, out var v) ? v : "";
        public string Query(string key)
        {
            if (string.IsNullOrEmpty(RawQuery)) return "";
            foreach (var part in RawQuery.Split('&', StringSplitOptions.RemoveEmptyEntries))
            {
                int eq = part.IndexOf('=');
                string k = eq >= 0 ? Uri.UnescapeDataString(part[..eq].Replace('+', ' ')) : Uri.UnescapeDataString(part.Replace('+', ' '));
                if (string.Equals(k, key, StringComparison.Ordinal))
                    return eq >= 0 ? Uri.UnescapeDataString(part[(eq + 1)..].Replace('+', ' ')) : "";
            }
            return "";
        }
    }

    private sealed class HttpResp
    {
        public int Status { get; set; } = 200;
        public string ContentType { get; set; } = "";
        public byte[] Body { get; set; } = [];
        public Dictionary<string, string> Headers { get; } = new(StringComparer.OrdinalIgnoreCase);
    }

    private sealed class CachedList
    {
        public uint Handle { get; init; }
        public PlayContext Context { get; init; } = new();
        public List<Track> Tracks { get; init; } = [];
    }

    private sealed class AuthFailureState
    {
        public int Count;
        public long BlockedUntilMs;
    }

    private readonly PlaybackController _player;
    private readonly RemoteHostBridge _bridge;
    private readonly RemoteDeviceStore _store;
    private readonly string _assetsRemoteDir;

    private TcpListener? _listener;
    private CancellationTokenSource? _cts;
    private readonly ConcurrentDictionary<string, SseClient> _sseClients = new();
    private readonly ConcurrentDictionary<string, AuthFailureState> _throttle = new(StringComparer.OrdinalIgnoreCase);
    private readonly ConcurrentDictionary<string, string> _covers = new(StringComparer.OrdinalIgnoreCase);
    private readonly LinkedList<CachedList> _lists = [];
    private readonly object _listLock = new();
    private uint _nextListHandle = 1;
    private string _lastStateSignature = "";
    private string _lastQueueSignature = "";
    private string _cachedThemeCss = "";

    public bool IsRunning { get; private set; }
    public bool PortInUse { get; private set; }
    public string LanIp { get; private set; } = "127.0.0.1";
    public int Port => AppSettings.Current.RemotePort;
    public string PairCode => _store.PairingSecret;
    public string BaseUrl => IsRunning && !string.IsNullOrEmpty(LanIp) ? $"http://{LanIp}:{Port}" : "";
    public string PairUrl => IsRunning ? $"{BaseUrl}/#p={_store.PairingSecret}" : "";

    public event Action? OnClientsChanged;

    public PhoneRemoteServer(PlaybackController player, RemoteHostBridge? bridge = null, RemoteDeviceStore? store = null)
    {
        _player = player;
        _bridge = bridge ?? new RemoteHostBridge();
        _store = store ?? new RemoteDeviceStore();
        _assetsRemoteDir = Path.Combine(AppPaths.AssetsDir, "remote");
    }

    public List<RemoteDevice> GetPairedDevices() => _store.GetDevices();

    public List<string> GetConnectedStreamNames() =>
        _sseClients.Values.Where(c => !c.Closed).Select(c => c.DeviceName).ToList();

    public void RotateSecret()
    {
        _store.RotateSecret();
        OnClientsChanged?.Invoke();
    }

    public void RevokeDevice(string deviceId)
    {
        _store.Revoke(deviceId);
        foreach (var kv in _sseClients)
        {
            if (string.Equals(kv.Value.DeviceId, deviceId, StringComparison.Ordinal))
                _ = CloseSseClientAsync(kv.Value, sendRevokedEvent: true);
        }
        OnClientsChanged?.Invoke();
    }

    public void RefreshLanAddress()
    {
        var adapters = GetLanAdapters();
        var want = AppSettings.Current.RemoteAddress;
        var picked = !string.IsNullOrWhiteSpace(want)
            ? adapters.FirstOrDefault(a => string.Equals(a.Ip, want, StringComparison.Ordinal))
            : null;
        LanIp = (picked ?? adapters.FirstOrDefault())?.Ip ?? "127.0.0.1";
    }

    public static string GetLocalIPv4() => GetLanAdapters().FirstOrDefault()?.Ip ?? "127.0.0.1";

    public static List<LanAdapterInfo> GetLanAdapters()
    {
        string[] virtualWords =
        [
            "virtual", "vmware", "virtualbox", "hyper-v", "vethernet", "wsl", "docker", "vpn",
            "tap-", "tap adapter", "wireguard", "zerotier", "tailscale", "hamachi", "npcap",
            "loopback", "pseudo", "teredo", "bluetooth", "vbox", "parallels", "openvpn", "fortinet"
        ];
        var ranked = new List<(int Score, LanAdapterInfo Info)>();
        try
        {
            foreach (var ni in NetworkInterface.GetAllNetworkInterfaces())
            {
                if (ni.OperationalStatus != OperationalStatus.Up) continue;
                if (ni.NetworkInterfaceType is NetworkInterfaceType.Loopback or NetworkInterfaceType.Tunnel) continue;
                var props = ni.GetIPProperties();
                bool hasGw = props.GatewayAddresses.Any(g => g.Address.AddressFamily == AddressFamily.InterNetwork && !IPAddress.IsLoopback(g.Address));
                var desc = $"{ni.Name} {ni.Description}".ToLowerInvariant();
                bool isVirt = virtualWords.Any(w => desc.Contains(w, StringComparison.Ordinal));
                string kind = ni.NetworkInterfaceType == NetworkInterfaceType.Wireless80211 ? "Wi-Fi"
                    : ni.NetworkInterfaceType == NetworkInterfaceType.Ethernet ? "Ethernet" : "Network";

                foreach (var ua in props.UnicastAddresses)
                {
                    if (ua.Address.AddressFamily != AddressFamily.InterNetwork || IPAddress.IsLoopback(ua.Address)) continue;
                    string ip = ua.Address.ToString();
                    var bytes = ua.Address.GetAddressBytes();
                    bool isPriv = bytes[0] == 10 || (bytes[0] == 172 && bytes[1] >= 16 && bytes[1] <= 31) || (bytes[0] == 192 && bytes[1] == 168);
                    bool isCgnat = bytes[0] == 100 && bytes[1] >= 64 && bytes[1] <= 127;

                    int score = 0;
                    if (kind == "Wi-Fi") score += 30;
                    if (kind == "Ethernet") score += 25;
                    if (hasGw) score += 40;
                    if (isPriv) score += 10;
                    if (isVirt) score -= 100;
                    if (isCgnat) score -= 20;
                    ranked.Add((score, new LanAdapterInfo(ip, ni.Name, ni.Description, isVirt, kind)));
                }
            }
        }
        catch { }
        return ranked.OrderByDescending(x => x.Score).Select(x => x.Info).ToList();
    }

    public void Start()
    {
        if (IsRunning) return;
        _store.Load();
        RefreshLanAddress();
        PortInUse = false;

        try
        {
            _cts = new CancellationTokenSource();
            int port = Port > 1024 ? Port : 48484;
            _listener = new TcpListener(IPAddress.Any, port);
            _listener.Server.SetSocketOption(SocketOptionLevel.Socket, SocketOptionName.ReuseAddress, true);
            _listener.Start(64);

            IsRunning = true;
            _ = Task.Run(() => ListenLoopAsync(_cts.Token));
            _ = Task.Run(() => SseHeartbeatLoopAsync(_cts.Token));
            AppLogger.Info("Remote", $"Phone remote listening at {BaseUrl} (LAN {LanIp}:{port})");
            OnClientsChanged?.Invoke();
        }
        catch (SocketException ex)
        {
            PortInUse = ex.SocketErrorCode is SocketError.AddressAlreadyInUse or SocketError.AccessDenied;
            AppLogger.Warn("Remote", $"Phone remote failed to start on port {Port}: {ex.Message}");
            Stop();
        }
        catch (Exception ex)
        {
            PortInUse = true;
            AppLogger.Warn("Remote", $"Phone remote failed to start: {ex.Message}");
            Stop();
        }
    }

    public void Stop()
    {
        bool wasRunning = IsRunning;
        IsRunning = false;
        _cts?.Cancel();
        foreach (var kv in _sseClients)
            _ = CloseSseClientAsync(kv.Value, sendRevokedEvent: false);
        _sseClients.Clear();
        try { _listener?.Stop(); } catch { }
        _listener = null;
        if (wasRunning) OnClientsChanged?.Invoke();
    }

    public void BroadcastStateChanged(bool force = false)
    {
        if (!IsRunning || _sseClients.IsEmpty) return;
        var nowState = BuildStateJson();
        var stateSig = BuildStateJson(zeroPos: true);
        if (force || stateSig != _lastStateSignature)
        {
            _lastStateSignature = stateSig;
            _ = BroadcastEventAsync("state", nowState);
        }

        var nowQueue = BuildQueueJson();
        if (force || nowQueue != _lastQueueSignature)
        {
            _lastQueueSignature = nowQueue;
            _ = BroadcastEventAsync("queue", nowQueue);
        }
    }

    public byte[] GenerateQrPngBytes()
    {
        using var gen = new QRCodeGenerator();
        using var data = gen.CreateQrCode(PairUrl, QRCodeGenerator.ECCLevel.M);
        var png = new PngByteQRCode(data);
        return png.GetGraphic(8);
    }

    public static bool IsAllowedHost(string? host)
    {
        if (string.IsNullOrWhiteSpace(host)) return false;
        var span = host.Trim();
        int colon = span.LastIndexOf(':');
        if (colon >= 0)
        {
            var portPart = span[(colon + 1)..];
            if (portPart.Length == 0 || portPart.Length > 5 || !portPart.All(char.IsDigit))
                return false;
            span = span[..colon];
        }
        if (string.Equals(span, "localhost", StringComparison.OrdinalIgnoreCase))
            return true;
        var parts = span.Split('.');
        if (parts.Length != 4) return false;
        foreach (var p in parts)
        {
            if (p.Length is 0 or > 3 || !p.All(char.IsDigit)) return false;
            if (!int.TryParse(p, out int val) || val < 0 || val > 255) return false;
        }
        return true;
    }

    private async Task ListenLoopAsync(CancellationToken ct)
    {
        while (!ct.IsCancellationRequested && _listener != null)
        {
            try
            {
                var client = await _listener.AcceptTcpClientAsync(ct);
                client.NoDelay = true;
                _ = Task.Run(() => HandleTcpClientAsync(client, ct), ct);
            }
            catch (OperationCanceledException) { break; }
            catch (SocketException) { if (ct.IsCancellationRequested) break; }
            catch (ObjectDisposedException) { break; }
            catch (Exception ex) { AppLogger.Warn("Remote", ex.Message); }
        }
    }

    private async Task SseHeartbeatLoopAsync(CancellationToken ct)
    {
        while (!ct.IsCancellationRequested)
        {
            try { await Task.Delay(1000, ct); }
            catch { break; }
            if (_sseClients.IsEmpty) continue;

            _store.SaveIfDirty(DateTimeOffset.UtcNow.ToUnixTimeSeconds(), 300);

            long nowMs = Environment.TickCount64;
            bool playing = _player.Status == PlaybackStatus.Playing;
            if (playing)
            {
                var posJson = JsonSerializer.Serialize(new
                {
                    p = Math.Max(0, _player.PositionMs),
                    playing = true,
                    line = _bridge.GetCurrentLyricLine?.Invoke() ?? ""
                });
                await BroadcastEventAsync("pos", posJson);
            }
            else
            {
                foreach (var kv in _sseClients)
                {
                    if (nowMs - kv.Value.LastSentMs >= 15_000)
                        _ = SendSseRawAsync(kv.Value, ": ping\n\n");
                }
            }
        }
    }

    private async Task HandleTcpClientAsync(TcpClient tcp, CancellationToken ct)
    {
        bool keepSseOpen = false;
        NetworkStream? stream = null;
        try
        {
            stream = tcp.GetStream();
            string peerIp = (tcp.Client.RemoteEndPoint as IPEndPoint)?.Address.ToString() ?? "unknown";
            var req = await ReadHttpRequestAsync(stream, peerIp, ct);
            if (req == null) return;

            var res = new HttpResp();
            res.Headers["Access-Control-Allow-Origin"] = "*";
            res.Headers["Access-Control-Allow-Headers"] = "Authorization, Content-Type";

            if (!IsAllowedHost(req.Header("host")))
            {
                res.Status = 403;
                await WriteHttpResponseAsync(stream, res, false, ct);
                return;
            }

            if (req.Method == "OPTIONS")
            {
                res.Status = 204;
                await WriteHttpResponseAsync(stream, res, false, ct);
                return;
            }

            // Static assets (unauthenticated)
            if (!req.Path.StartsWith("/api/", StringComparison.Ordinal))
            {
                if (req.Method is not ("GET" or "HEAD"))
                {
                    res.Status = 405;
                    res.Headers["Allow"] = "GET, HEAD";
                    await WriteHttpResponseAsync(stream, res, false, ct);
                    return;
                }
                await ServeStaticAsync(req.Path, req.Method == "HEAD", res, ct);
                await WriteHttpResponseAsync(stream, res, req.Method == "HEAD", ct);
                return;
            }

            if (req.Path == "/api/i18n")
            {
                if (req.Method is not ("GET" or "HEAD")) { res.Status = 405; await WriteHttpResponseAsync(stream, res, false, ct); return; }
                SetJson(res, 200, BuildI18nJson());
                await WriteHttpResponseAsync(stream, res, req.Method == "HEAD", ct);
                return;
            }

            long nowMs = Environment.TickCount64;
            if (TryGetBlockedRetrySec(req.PeerIp, nowMs, out int retrySec))
            {
                res.Status = 429;
                res.Headers["Retry-After"] = Math.Max(1, retrySec).ToString(CultureInfo.InvariantCulture);
                await WriteHttpResponseAsync(stream, res, false, ct);
                return;
            }

            long nowUnix = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
            if (req.Path == "/api/pair")
            {
                if (req.Method != "POST") { res.Status = 405; await WriteHttpResponseAsync(stream, res, false, ct); return; }
                string raw = Encoding.UTF8.GetString(req.Body);
                string secret = "";
                try
                {
                    using var doc = JsonDocument.Parse(raw);
                    if (doc.RootElement.TryGetProperty("secret", out var sProp) && sProp.ValueKind == JsonValueKind.String)
                        secret = sProp.GetString() ?? "";
                }
                catch { }

                var paired = _store.Pair(secret, RemoteDeviceStore.DeviceNameFromUserAgent(req.Header("user-agent")), nowUnix);
                if (paired == null)
                {
                    NoteAuthFailure(req.PeerIp, nowMs);
                    res.Status = 403;
                    await WriteHttpResponseAsync(stream, res, false, ct);
                    return;
                }

                ClearAuthFailure(req.PeerIp);
                OnClientsChanged?.Invoke();
                SetJson(res, 200, JsonSerializer.Serialize(new
                {
                    token = paired.Value.Token,
                    device = new { id = paired.Value.Device.Id, name = paired.Value.Device.Name }
                }));
                await WriteHttpResponseAsync(stream, res, false, ct);
                return;
            }

            // All remaining /api/* endpoints require valid bearer token
            var token = ExtractBearerToken(req.Header("authorization"));
            var device = _store.Authenticate(token, nowUnix);
            if (device == null)
            {
                NoteAuthFailure(req.PeerIp, nowMs);
                res.Status = 401;
                res.Headers["WWW-Authenticate"] = "Bearer";
                await WriteHttpResponseAsync(stream, res, false, ct);
                return;
            }
            ClearAuthFailure(req.PeerIp);

            if (req.Path == "/api/events")
            {
                if (req.Method != "GET") { res.Status = 405; await WriteHttpResponseAsync(stream, res, false, ct); return; }
                keepSseOpen = true;
                await AcceptSseStreamAsync(tcp, stream, device);
                return;
            }

            if (req.Path == "/api/unpair")
            {
                if (req.Method != "POST") { res.Status = 405; await WriteHttpResponseAsync(stream, res, false, ct); return; }
                RevokeDevice(device.Id);
                SetJson(res, 200, "{\"ok\":true}");
                await WriteHttpResponseAsync(stream, res, false, ct);
                return;
            }

            if (req.Path == "/api/state")
            {
                SetJson(res, 200, BuildStateJson());
                await WriteHttpResponseAsync(stream, res, req.Method == "HEAD", ct);
                return;
            }

            if (req.Path == "/api/cmd")
            {
                if (req.Method != "POST") { res.Status = 405; await WriteHttpResponseAsync(stream, res, false, ct); return; }
                await HandleCommandAsync(Encoding.UTF8.GetString(req.Body), res, ct);
                await WriteHttpResponseAsync(stream, res, false, ct);
                return;
            }

            if (req.Path == "/api/library")
            {
                await HandleLibraryAsync(res, ct);
                await WriteHttpResponseAsync(stream, res, req.Method == "HEAD", ct);
                return;
            }

            if (req.Path == "/api/search")
            {
                var q = req.Query("q");
                if (string.IsNullOrWhiteSpace(q) || q.Length > 300) { res.Status = 400; await WriteHttpResponseAsync(stream, res, false, ct); return; }
                await HandleSearchAsync(q, res, ct);
                await WriteHttpResponseAsync(stream, res, req.Method == "HEAD", ct);
                return;
            }

            if (req.Path == "/api/album")
            {
                var id = req.Query("id");
                if (string.IsNullOrWhiteSpace(id) || id.Length > 300) { res.Status = 400; await WriteHttpResponseAsync(stream, res, false, ct); return; }
                await HandleAlbumAsync(id, res, ct);
                await WriteHttpResponseAsync(stream, res, req.Method == "HEAD", ct);
                return;
            }

            if (req.Path == "/api/playlist")
            {
                var id = req.Query("id");
                if (string.IsNullOrWhiteSpace(id) || id.Length > 300) { res.Status = 400; await WriteHttpResponseAsync(stream, res, false, ct); return; }
                await HandlePlaylistAsync(id, res, ct);
                await WriteHttpResponseAsync(stream, res, req.Method == "HEAD", ct);
                return;
            }

            if (req.Path == "/api/artist")
            {
                var id = req.Query("id");
                if (string.IsNullOrWhiteSpace(id) || id.Length > 300) { res.Status = 400; await WriteHttpResponseAsync(stream, res, false, ct); return; }
                await HandleArtistAsync(id, res, ct);
                await WriteHttpResponseAsync(stream, res, req.Method == "HEAD", ct);
                return;
            }

            if (req.Path.StartsWith("/api/cover/", StringComparison.Ordinal))
            {
                string handle = req.Path["/api/cover/".Length..];
                await HandleCoverAsync(handle, res, ct);
                await WriteHttpResponseAsync(stream, res, req.Method == "HEAD", ct);
                return;
            }

            res.Status = 404;
            await WriteHttpResponseAsync(stream, res, false, ct);
        }
        catch (Exception ex)
        {
            if (!keepSseOpen) AppLogger.Warn("Remote", $"HTTP error: {ex.Message}");
        }
        finally
        {
            if (!keepSseOpen)
            {
                try { stream?.Dispose(); } catch { }
                try { tcp.Dispose(); } catch { }
            }
        }
    }

    private static async Task<HttpReq?> ReadHttpRequestAsync(NetworkStream stream, string peerIp, CancellationToken ct)
    {
        var raw = new MemoryStream();
        var buf = new byte[4096];
        int headerEnd = -1;
        while (raw.Length < 65536)
        {
            int n = await stream.ReadAsync(buf, ct);
            if (n <= 0) break;
            raw.Write(buf, 0, n);
            var arr = raw.GetBuffer();
            int len = (int)raw.Length;
            for (int i = 0; i <= len - 4; i++)
            {
                if (arr[i] == '\r' && arr[i + 1] == '\n' && arr[i + 2] == '\r' && arr[i + 3] == '\n')
                {
                    headerEnd = i;
                    break;
                }
            }
            if (headerEnd >= 0) break;
        }
        if (headerEnd < 0) return null;

        var rawArr = raw.GetBuffer();
        int bodyStart = headerEnd + 4;
        var headText = Encoding.ASCII.GetString(rawArr, 0, headerEnd);
        var lines = headText.Split("\r\n");
        if (lines.Length == 0) return null;
        var reqParts = lines[0].Split(' ');
        if (reqParts.Length < 2) return null;

        string method = reqParts[0].ToUpperInvariant();
        string target = reqParts[1];
        int qIdx = target.IndexOf('?');
        string path = qIdx >= 0 ? target[..qIdx] : target;
        string rawQuery = qIdx >= 0 ? target[(qIdx + 1)..] : "";

        var headers = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        for (int i = 1; i < lines.Length; i++)
        {
            int colon = lines[i].IndexOf(':');
            if (colon > 0)
                headers[lines[i][..colon].Trim().ToLowerInvariant()] = lines[i][(colon + 1)..].Trim();
        }

        int contentLen = 0;
        if (headers.TryGetValue("content-length", out var clStr))
            int.TryParse(clStr, out contentLen);
        contentLen = Math.Clamp(contentLen, 0, 2 * 1024 * 1024);

        var bodyBytes = new byte[contentLen];
        int already = (int)raw.Length - bodyStart;
        int copied = Math.Min(contentLen, Math.Max(0, already));
        if (copied > 0) Array.Copy(rawArr, bodyStart, bodyBytes, 0, copied);
        while (copied < contentLen)
        {
            int n = await stream.ReadAsync(bodyBytes.AsMemory(copied, contentLen - copied), ct);
            if (n <= 0) break;
            copied += n;
        }

        return new HttpReq
        {
            Method = method,
            Path = path,
            RawQuery = rawQuery,
            Headers = headers,
            PeerIp = peerIp,
            Body = copied < contentLen ? bodyBytes[..copied] : bodyBytes
        };
    }

    private static string ReasonPhrase(int code) => code switch
    {
        200 => "OK",
        204 => "No Content",
        304 => "Not Modified",
        400 => "Bad Request",
        401 => "Unauthorized",
        403 => "Forbidden",
        404 => "Not Found",
        405 => "Method Not Allowed",
        409 => "Conflict",
        429 => "Too Many Requests",
        503 => "Service Unavailable",
        _ => "Internal Server Error"
    };

    private static async Task WriteHttpResponseAsync(Stream stream, HttpResp res, bool headOnly, CancellationToken ct)
    {
        var sb = new StringBuilder();
        sb.Append($"HTTP/1.1 {res.Status} {ReasonPhrase(res.Status)}\r\n");
        if (!string.IsNullOrEmpty(res.ContentType))
            sb.Append($"Content-Type: {res.ContentType}\r\n");
        sb.Append($"Content-Length: {res.Body.Length}\r\n");
        sb.Append("Connection: close\r\n");
        foreach (var (k, v) in res.Headers)
            sb.Append($"{k}: {v}\r\n");
        sb.Append("\r\n");

        var headBytes = Encoding.ASCII.GetBytes(sb.ToString());
        await stream.WriteAsync(headBytes, ct);
        if (!headOnly && res.Body.Length > 0)
            await stream.WriteAsync(res.Body, ct);
        await stream.FlushAsync(ct);
    }

    private async Task AcceptSseStreamAsync(TcpClient tcp, Stream stream, RemoteDevice device)
    {
        var hdr = "HTTP/1.1 200 OK\r\n" +
                  "Content-Type: text/event-stream; charset=utf-8\r\n" +
                  "Cache-Control: no-cache\r\n" +
                  "Connection: close\r\n" +
                  "X-Accel-Buffering: no\r\n" +
                  "Access-Control-Allow-Origin: *\r\n\r\n";
        var hdrBytes = Encoding.ASCII.GetBytes(hdr);
        await stream.WriteAsync(hdrBytes);
        await stream.FlushAsync();

        var client = new SseClient
        {
            ClientId = Guid.NewGuid().ToString("N")[..12],
            DeviceId = device.Id,
            DeviceName = device.Name,
            Tcp = tcp,
            Output = stream,
            LastSentMs = Environment.TickCount64
        };
        _sseClients[client.ClientId] = client;
        OnClientsChanged?.Invoke();

        bool ok = await SendSseRawAsync(client,
            $"event: state\ndata: {BuildStateJson()}\n\nevent: queue\ndata: {BuildQueueJson()}\n\n");
        if (!ok)
            await CloseSseClientAsync(client, sendRevokedEvent: false);
    }

    private async Task BroadcastEventAsync(string eventName, string jsonData)
    {
        string payload = $"event: {eventName}\ndata: {jsonData}\n\n";
        foreach (var kv in _sseClients)
        {
            if (!kv.Value.Closed)
                await SendSseRawAsync(kv.Value, payload);
        }
    }

    private async Task<bool> SendSseRawAsync(SseClient client, string text)
    {
        if (client.Closed) return false;
        byte[] bytes = Encoding.UTF8.GetBytes(text);
        await client.WriteGate.WaitAsync();
        try
        {
            if (client.Closed) return false;
            await client.Output.WriteAsync(bytes);
            await client.Output.FlushAsync();
            client.LastSentMs = Environment.TickCount64;
            return true;
        }
        catch
        {
            _ = CloseSseClientAsync(client, sendRevokedEvent: false);
            return false;
        }
        finally
        {
            client.WriteGate.Release();
        }
    }

    private async Task CloseSseClientAsync(SseClient client, bool sendRevokedEvent)
    {
        if (client.Closed) return;
        if (sendRevokedEvent)
        {
            try
            {
                await client.WriteGate.WaitAsync();
                try
                {
                    var msg = "event: revoked\ndata: {}\n\n"u8.ToArray();
                    await client.Output.WriteAsync(msg);
                    await client.Output.FlushAsync();
                }
                finally { client.WriteGate.Release(); }
            }
            catch { }
        }
        client.Closed = true;
        _sseClients.TryRemove(client.ClientId, out _);
        try { client.Output.Dispose(); } catch { }
        try { client.Tcp.Dispose(); } catch { }
        OnClientsChanged?.Invoke();
    }

    private async Task ServeStaticAsync(string path, bool headOnly, HttpResp res, CancellationToken ct)
    {
        if (path is "/" or "/index.html")
        {
            var fp = Path.Combine(_assetsRemoteDir, "index.html");
            if (!File.Exists(fp)) { res.Status = 404; return; }
            var html = await File.ReadAllTextAsync(fp, ct);
            html = html.Replace("<title>ShadeTube</title>", "<title>OmniTune</title>", StringComparison.Ordinal);
            res.Headers["Content-Security-Policy"] = CspHeader;
            res.Headers["Cache-Control"] = "no-cache";
            res.Status = 200;
            res.ContentType = "text/html; charset=utf-8";
            res.Body = Encoding.UTF8.GetBytes(html);
            return;
        }
        if (path == "/app.js")
        {
            await ServeFileAsync(Path.Combine(_assetsRemoteDir, "app.js"), "text/javascript; charset=utf-8", false, res, ct);
            return;
        }
        if (path == "/app.css")
        {
            await ServeFileAsync(Path.Combine(_assetsRemoteDir, "app.css"), "text/css; charset=utf-8", false, res, ct);
            return;
        }
        if (path == "/theme.css")
        {
            var css = GetOrBuildThemeCss();
            res.Headers["Cache-Control"] = "no-cache";
            res.Status = 200;
            res.ContentType = "text/css; charset=utf-8";
            res.Body = Encoding.UTF8.GetBytes(css);
            return;
        }
        if (path is "/fonts/BricolageGrotesque.ttf" or "/fonts/JetBrainsMono.ttf")
        {
            var fp = Path.Combine(AppPaths.AssetsDir, "fonts", Path.GetFileName(path));
            await ServeFileAsync(fp, "font/ttf", true, res, ct);
            return;
        }
        if (path == "/logo.svg")
        {
            var svgPath = Path.Combine(AppPaths.AssetsDir, "logo", "logo-mark.svg");
            if (File.Exists(svgPath))
            {
                await ServeFileAsync(svgPath, "image/svg+xml", true, res, ct);
            }
            else
            {
                const string fallbackSvg = "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 24 24\" fill=\"none\"><rect x=\"2\" y=\"2\" width=\"20\" height=\"20\" rx=\"6\" fill=\"#C47F45\"/><path d=\"M9 16.5V8.8l8-1.8v7.7\" stroke=\"#0F0D0B\" stroke-width=\"1.9\" stroke-linecap=\"round\" stroke-linejoin=\"round\"/><circle cx=\"7.5\" cy=\"16.5\" r=\"2\" fill=\"#0F0D0B\"/><circle cx=\"15.5\" cy=\"14.7\" r=\"2\" fill=\"#0F0D0B\"/></svg>";
                res.Headers["Cache-Control"] = "public, max-age=86400";
                res.Status = 200;
                res.ContentType = "image/svg+xml";
                res.Body = Encoding.UTF8.GetBytes(fallbackSvg);
            }
            return;
        }
        if (path.StartsWith("/icons/", StringComparison.Ordinal) && path.EndsWith(".svg", StringComparison.Ordinal))
        {
            var iconName = Path.GetFileNameWithoutExtension(path);
            if (Regex.IsMatch(iconName, "^[a-z0-9-]{1,40}$"))
            {
                var fp = Path.Combine(AppPaths.AssetsDir, "icons", "24", iconName + ".svg");
                await ServeFileAsync(fp, "image/svg+xml", true, res, ct);
                return;
            }
        }
        res.Status = 404;
    }

    private static async Task ServeFileAsync(string filePath, string contentType, bool longCache, HttpResp res, CancellationToken ct)
    {
        if (!File.Exists(filePath)) { res.Status = 404; return; }
        res.Headers["Cache-Control"] = longCache ? "public, max-age=86400" : "no-cache";
        res.Status = 200;
        res.ContentType = contentType;
        res.Body = await File.ReadAllBytesAsync(filePath, ct);
    }

    private string GetOrBuildThemeCss()
    {
        if (!string.IsNullOrEmpty(_cachedThemeCss)) return _cachedThemeCss;
        string BuildVars(string fileName)
        {
            var fp = Path.Combine(AppPaths.AssetsDir, "tokens", fileName);
            if (!File.Exists(fp)) return "";
            try
            {
                using var doc = JsonDocument.Parse(File.ReadAllText(fp));
                var sb = new StringBuilder();
                static string Kebab(string s)
                {
                    var res = new StringBuilder(s.Length + 4);
                    foreach (char c in s)
                    {
                        if (char.IsUpper(c)) { res.Append('-'); res.Append(char.ToLowerInvariant(c)); }
                        else res.Append(c);
                    }
                    return res.ToString();
                }
                static bool SafeCssVal(string v) => v.All(c => char.IsLetterOrDigit(c) || c is '#' or '(' or ')' or ',' or '.' or ' ' or '%' or '-');

                if (doc.RootElement.TryGetProperty("color", out var colObj) && colObj.ValueKind == JsonValueKind.Object)
                {
                    foreach (var grp in colObj.EnumerateObject())
                    {
                        if (grp.Value.ValueKind != JsonValueKind.Object) continue;
                        foreach (var item in grp.Value.EnumerateObject())
                        {
                            if (item.Value.ValueKind != JsonValueKind.String) continue;
                            var val = item.Value.GetString() ?? "";
                            if ((val.StartsWith('#') || val.StartsWith("rgba(", StringComparison.Ordinal)) && SafeCssVal(val))
                                sb.Append($"--{Kebab(grp.Name)}-{Kebab(item.Name)}:{val};");
                        }
                    }
                }
                if (doc.RootElement.TryGetProperty("radius", out var radObj) && radObj.ValueKind == JsonValueKind.Object)
                {
                    foreach (var item in radObj.EnumerateObject())
                        if (item.Value.ValueKind == JsonValueKind.Number)
                            sb.Append($"--radius-{Kebab(item.Name)}:{item.Value.GetInt32()}px;");
                }
                return sb.ToString();
            }
            catch { return ""; }
        }

        var dark = BuildVars("tokens.dark.json");
        var light = BuildVars("tokens.light.json");
        var css = $":root{{color-scheme:dark;{dark}}}\n";
        if (!string.IsNullOrEmpty(light))
            css += $"@media (prefers-color-scheme: light){{:root{{color-scheme:light;{light}}}}}\n";
        _cachedThemeCss = css;
        return css;
    }

    private async Task HandleCommandAsync(string body, HttpResp res, CancellationToken ct)
    {
        JsonDocument doc;
        try { doc = JsonDocument.Parse(body); }
        catch { res.Status = 400; return; }

        using (doc)
        {
            var root = doc.RootElement;
            if (!root.TryGetProperty("cmd", out var cmdEl) || cmdEl.ValueKind != JsonValueKind.String)
            {
                res.Status = 400;
                return;
            }
            string cmd = cmdEl.GetString() ?? "";

            string? toast = null;
            int errorCode = 0;

            await DispatchUiAsync(async () =>
            {
                switch (cmd)
                {
                    case "toggle": _player.TogglePause(); break;
                    case "play": _player.Play(); break;
                    case "pause": _player.Pause(); break;
                    case "next": _player.Next(); break;
                    case "prev": _player.Previous(); break;
                    case "shuffle":
                        if (_bridge.ToggleSmartShuffle != null) _bridge.ToggleSmartShuffle();
                        else _player.ToggleShuffle();
                        break;
                    case "repeat": _player.CycleRepeat(); break;
                    case "like":
                        if (_player.CurrentTrack != null) _bridge.ToggleLike?.Invoke(_player.CurrentTrack);
                        break;
                    case "seek":
                    {
                        long ms = root.TryGetProperty("ms", out var mEl) && mEl.ValueKind == JsonValueKind.Number ? mEl.GetInt64() : -1;
                        if (ms < 0 || _player.CurrentTrack == null || _player.CurrentTrack.IsRadio) { errorCode = 400; return; }
                        _player.Seek(ms);
                        break;
                    }
                    case "volume":
                    {
                        double v = root.TryGetProperty("value", out var vEl) && vEl.ValueKind == JsonValueKind.Number ? vEl.GetDouble() : -1;
                        if (v < 0 || v > 1) { errorCode = 400; return; }
                        _player.Volume = (float)v;
                        break;
                    }
                    case "jump":
                    case "remove":
                    case "playAt":
                    case "removeQueue":
                    {
                        int idx = root.TryGetProperty("index", out var iEl) && iEl.ValueKind == JsonValueKind.Number ? iEl.GetInt32() : -1;
                        string? expectedId = root.TryGetProperty("id", out var idEl) && idEl.ValueKind == JsonValueKind.String ? idEl.GetString() : null;
                        var q = _player.ActiveQueue;
                        if (idx < 0 || idx >= q.Order.Count || (expectedId != null && q.Items[q.Order[idx]].Id != expectedId))
                        {
                            errorCode = 409;
                            toast = Tr("Sıra bu arada değişti");
                            return;
                        }
                        if (cmd is "jump" or "playAt") _player.JumpTo(idx);
                        else _player.RemoveAt(idx);
                        break;
                    }
                    case "playList":
                    case "playNext":
                    case "enqueue":
                    {
                        uint listHandle = root.TryGetProperty("list", out var lEl) && lEl.ValueKind == JsonValueKind.Number ? lEl.GetUInt32() : 0;
                        int idx = root.TryGetProperty("index", out var iEl) && iEl.ValueKind == JsonValueKind.Number ? iEl.GetInt32() : -1;
                        var list = FindList(listHandle);
                        if (list == null || list.Tracks.Count == 0)
                        {
                            errorCode = 409;
                            toast = Tr("Bir şeyler ters gitti");
                            return;
                        }
                        if (idx >= list.Tracks.Count) { errorCode = 400; return; }
                        if (cmd == "playList")
                        {
                            if (root.TryGetProperty("shuffle", out var shEl) && shEl.ValueKind == JsonValueKind.True && !_player.Shuffle)
                                _player.ToggleShuffle();
                            _player.PlayContext(list.Tracks, idx, list.Context);
                        }
                        else
                        {
                            var picked = idx < 0 ? list.Tracks : [list.Tracks[idx]];
                            if (cmd == "playNext")
                            {
                                for (int i = picked.Count - 1; i >= 0; i--) _player.PlayNext(picked[i]);
                                toast = Tr("Sıradaki olarak eklendi");
                            }
                            else
                            {
                                _player.Enqueue(picked);
                                toast = Tr("Sıraya eklendi");
                            }
                        }
                        break;
                    }
                    default:
                        errorCode = 400;
                        return;
                }
                await Task.CompletedTask;
            });

            if (errorCode != 0)
            {
                SetJson(res, errorCode, JsonSerializer.Serialize(new { error = errorCode.ToString(), toast = toast ?? "" }));
                return;
            }
            BroadcastStateChanged(force: cmd is "seek" or "volume");
            SetJson(res, 200, toast != null ? JsonSerializer.Serialize(new { ok = true, toast }) : "{\"ok\":true}");
        }
    }

    private Task HandleLibraryAsync(HttpResp res, CancellationToken ct)
    {
        var lib = _bridge.GetLibrary?.Invoke() ?? new RemoteLibrarySnapshot();
        var json = JsonSerializer.Serialize(new
        {
            playlists = lib.Playlists.Select(p => MapPlaylist(p)),
            albums = lib.Albums.Select(a => MapAlbum(a)),
            artists = lib.Artists.Select(a => MapArtist(a))
        });
        SetJson(res, 200, json);
        return Task.CompletedTask;
    }

    private async Task HandleSearchAsync(string query, HttpResp res, CancellationToken ct)
    {
        if (_bridge.SearchAsync == null)
        {
            SetJson(res, 503, JsonSerializer.Serialize(new { error = "unavailable" }));
            return;
        }
        var lib = _bridge.GetLibrary?.Invoke() ?? new RemoteLibrarySnapshot();
        var matchingPlaylists = lib.Playlists
            .Where(p => p.Name.Contains(query, StringComparison.OrdinalIgnoreCase))
            .Take(20)
            .Select(p => MapPlaylist(p))
            .ToList();

        var (tracks, albums, artists) = await _bridge.SearchAsync(query, ct);
        uint handle = AddCachedList(new PlayContext { Kind = "search", Name = Tr("Arama sonuçları") }, tracks);
        var json = JsonSerializer.Serialize(new
        {
            tracks = tracks.Select(t => MapTrack(t)),
            albums = albums.Select(a => MapAlbum(a)),
            artists = artists.Select(a => MapArtist(a)),
            playlists = matchingPlaylists,
            list = handle
        });
        SetJson(res, 200, json);
    }

    private async Task HandleAlbumAsync(string id, HttpResp res, CancellationToken ct)
    {
        if (_bridge.GetAlbumAsync == null) { res.Status = 503; return; }
        var album = await _bridge.GetAlbumAsync(id, ct);
        if (album == null) { res.Status = 404; return; }
        uint handle = AddCachedList(new PlayContext { Kind = "album", Id = id, Name = album.Name }, album.Tracks);
        var json = JsonSerializer.Serialize(new
        {
            album = MapAlbum(album, 500),
            count = $"{album.Tracks.Count} songs",
            tracks = album.Tracks.Select(t => MapTrack(t)),
            list = handle
        });
        SetJson(res, 200, json);
    }

    private async Task HandlePlaylistAsync(string id, HttpResp res, CancellationToken ct)
    {
        if (_bridge.GetPlaylistAsync == null) { res.Status = 503; return; }
        var (meta, tracks, total) = await _bridge.GetPlaylistAsync(id, ct);
        if (meta == null && tracks.Count == 0) { res.Status = 404; return; }
        meta ??= new Playlist { Id = id, Name = id == "liked" ? Tr("Beğenilen Şarkılar") : "Playlist" };
        uint handle = AddCachedList(new PlayContext { Kind = id == "liked" ? "liked" : "playlist", Id = id, Name = meta.Name }, tracks);
        var json = JsonSerializer.Serialize(new
        {
            playlist = MapPlaylist(meta, 500),
            tracks = tracks.Select(t => MapTrack(t)),
            list = handle
        });
        SetJson(res, 200, json);
    }

    private async Task HandleArtistAsync(string id, HttpResp res, CancellationToken ct)
    {
        if (_bridge.GetArtistAsync == null) { res.Status = 503; return; }
        var page = await _bridge.GetArtistAsync(id, ct);
        if (page == null) { res.Status = 404; return; }
        var top = page.TopTracks.Take(10).ToList();
        var albums = page.Albums.Concat(page.Singles).Take(40).ToList();
        uint handle = AddCachedList(new PlayContext { Kind = "artist", Id = id, Name = page.Artist.Name }, top);
        var json = JsonSerializer.Serialize(new
        {
            artist = MapArtist(page.Artist, 500),
            tracks = top.Select(t => MapTrack(t)),
            albums = albums.Select(a => MapAlbum(a)),
            list = handle
        });
        SetJson(res, 200, json);
    }

    private async Task HandleCoverAsync(string handle, HttpResp res, CancellationToken ct)
    {
        if (handle.Length != 16 || !Regex.IsMatch(handle, "^[a-f0-9]{16}$") ||
            !_covers.TryGetValue(handle, out var localPath) || !File.Exists(localPath))
        {
            res.Status = 404;
            return;
        }
        var fi = new FileInfo(localPath);
        if (fi.Length == 0 || fi.Length > 8 * 1024 * 1024) { res.Status = 404; return; }
        string ext = Path.GetExtension(localPath).ToLowerInvariant();
        string mime = ext switch { ".png" => "image/png", ".webp" => "image/webp", ".gif" => "image/gif", ".bmp" => "image/bmp", _ => "image/jpeg" };
        res.Headers["Cache-Control"] = "private, max-age=3600";
        res.Status = 200;
        res.ContentType = mime;
        res.Body = await File.ReadAllBytesAsync(localPath, ct);
    }

    private string MapCoverUrl(List<MediaImage>? images, int width = 300)
    {
        var pick = MediaImage.Pick(images, width);
        if (pick == null || string.IsNullOrWhiteSpace(pick.Url)) return "";
        if (pick.Url.StartsWith("https://", StringComparison.OrdinalIgnoreCase) || pick.Url.StartsWith("http://", StringComparison.OrdinalIgnoreCase))
            return pick.Url;
        string path = pick.Url;
        if (path.StartsWith("file:///", StringComparison.OrdinalIgnoreCase))
            path = Uri.UnescapeDataString(path["file:///".Length..]).Replace('/', '\\');
        if (!File.Exists(path)) return "";
        string h = RemoteDeviceStore.Sha256Hex(path)[..16];
        if (_covers.Count > 4096) _covers.Clear();
        _covers[h] = path;
        return $"/api/cover/{h}";
    }

    private object MapTrack(Track t, int coverPx = 160)
    {
        return new
        {
            id = t.Id,
            title = t.Name,
            artists = t.Artists.Select(a => new { id = a.Id, name = a.Name }),
            artist = t.ArtistLine,
            album = new { id = t.Album.Id, name = t.Album.Name },
            cover = MapCoverUrl(t.Album.Images, coverPx),
            thumb = MapCoverUrl(t.Album.Images, 96),
            durationMs = t.DurationMs,
            playable = t.Playable,
            @explicit = t.ExplicitContent,
            rec = t.Recommended
        };
    }

    private object MapAlbum(Album a) => MapAlbum(a, 240);
    private object MapAlbum(Album a, int px) => new
    {
        id = a.Id,
        title = a.Name,
        artist = a.ArtistLine,
        artists = a.Artists.Select(x => new { id = x.Id, name = x.Name }),
        year = a.Year,
        type = a.PrimaryType,
        cover = MapCoverUrl(a.Images, px)
    };

    private object MapArtist(Artist a) => MapArtist(a, 240);
    private object MapArtist(Artist a, int px) => new
    {
        id = a.Id,
        name = a.Name,
        cover = MapCoverUrl(a.Images, px)
    };

    private object MapPlaylist(Playlist p) => MapPlaylist(p, 240);
    private object MapPlaylist(Playlist p, int px) => new
    {
        id = p.Id,
        title = p.Name,
        owner = p.OwnerName,
        count = p.TotalTracks > 0 ? $"{p.TotalTracks} songs" : "",
        cover = MapCoverUrl(p.Images, px)
    };

    private string BuildStateJson(bool zeroPos = false)
    {
        var cur = _player.CurrentTrack;
        var q = _player.ActiveQueue;
        var acc = _bridge.GetAccentHex?.Invoke() ?? ("#C47F45", "#0F0D0B", "#B0682A", "#FFFFFF");
        string shuffleMode = _bridge.GetShuffleMode?.Invoke() ?? (_player.IsSmartShuffle ? "smart" : _player.Shuffle ? "on" : "off");
        long dur = _player.DurationMs > 0 ? _player.DurationMs : (cur?.DurationMs ?? 0);

        return JsonSerializer.Serialize(new
        {
            v = 1,
            status = _player.Status.ToString().ToLowerInvariant(),
            playing = _player.Status is PlaybackStatus.Playing or PlaybackStatus.Resolving,
            positionMs = zeroPos ? 0 : Math.Max(0, _player.PositionMs),
            durationMs = Math.Max(0, dur),
            speed = Math.Round(_player.Speed, 2),
            shuffle = shuffleMode,
            repeat = _player.Repeat.ToString().ToLowerInvariant(),
            volume = Math.Round(Math.Clamp(_player.Volume, 0f, 1f), 3),
            hasNext = q.Order.Count > 1,
            context = _bridge.GetContextName?.Invoke() ?? q.Context.Name,
            device = _bridge.GetCastDeviceName?.Invoke(),
            accent = new
            {
                dark = new { @base = acc.DarkBase, on = acc.DarkOn },
                light = new { @base = acc.LightBase, on = acc.LightOn }
            },
            track = cur == null ? null : MapTrack(cur, 420),
            liked = cur != null && (_bridge.IsLiked?.Invoke(cur) ?? false),
            canLike = cur != null && (_bridge.CanLike?.Invoke(cur) ?? true),
            live = cur?.IsRadio ?? false,
            podcast = cur?.IsPodcast ?? false,
            canSeek = cur != null && !cur.IsRadio && dur > 0,
            liveTitle = cur?.IsRadio == true ? _player.LiveRadioTitle : null
        });
    }

    private string BuildQueueJson()
    {
        var q = _player.ActiveQueue;
        int curIdx = q.CurrentOrderIndex;
        int first = Math.Max(0, curIdx);
        int end = Math.Min(q.Order.Count, first + 101);
        var items = new List<object>();
        for (int i = first; i < end; i++)
        {
            int ti = q.Order[i];
            if (ti < 0 || ti >= q.Items.Count) continue;
            var t = q.Items[ti];
            items.Add(new
            {
                i,
                id = t.Id,
                title = t.Name,
                artists = t.Artists.Select(a => new { id = a.Id, name = a.Name }),
                artist = t.ArtistLine,
                album = new { id = t.Album.Id, name = t.Album.Name },
                cover = MapCoverUrl(t.Album.Images, 96),
                thumb = MapCoverUrl(t.Album.Images, 96),
                durationMs = t.DurationMs,
                playable = t.Playable,
                @explicit = t.ExplicitContent,
                rec = t.Recommended
            });
        }
        int more = Math.Max(0, q.Order.Count - end);
        return JsonSerializer.Serialize(new
        {
            current = curIdx,
            items,
            more,
            moreText = more > 0 ? $"+{more} more" : ""
        });
    }

    private string BuildI18nJson()
    {
        var keys = new (string JsKey, string TrKey)[]
        {
            ("title", "Telefondan kumanda"),
            ("pairHint", "Bilgisayarındaki ShadeTube'da Ayarlar › Telefondan kumanda bölümünü aç ve QR kodu bu telefonun kamerasıyla tara."),
            ("codeLabel", "Bağlantı kodu"),
            ("codeHint", "QR kodu tarayamıyorsan bilgisayarda görünen bağlantı kodunu buraya yaz."),
            ("connect", "Bağlan"),
            ("pairing", "Eşleştiriliyor…"),
            ("pairFailed", "Bağlantı kodu geçersiz ya da yenilenmiş. QR kodu yeniden tara."),
            ("revoked", "Bu telefonun bağlantısı kesildi. Yeniden bağlanmak için QR kodu tara."),
            ("throttled", "Çok fazla hatalı deneme. Biraz bekleyip yeniden dene."),
            ("offline", "ShadeTube'a ulaşılamıyor. Yeniden bağlanılıyor…"),
            ("disconnectPhone", "Bu telefonun bağlantısını kes"),
            ("tabNow", "Şimdi çalıyor"),
            ("tabQueue", "Sıradaki"),
            ("tabSearch", "Ara"),
            ("tabLibrary", "Kitaplık"),
            ("nowLabel", "ŞİMDİ ÇALIYOR"),
            ("nothing", "Şu an bir şey çalmıyor"),
            ("nothingHint", "Ara sekmesinden bir şarkı bul ya da kitaplığından bir liste aç."),
            ("play", "Oynat"),
            ("pause", "Duraklat"),
            ("next", "Sonraki"),
            ("prev", "Önceki"),
            ("shuffle", "Karıştır"),
            ("smartShuffle", "Akıllı karıştırma"),
            ("repeat", "Tekrarla"),
            ("like", "Beğen"),
            ("volume", "Ses düzeyi"),
            ("live", "Canlı"),
            ("queueNow", "ŞİMDİ"),
            ("queueNext", "SONRAKİ"),
            ("queueEmpty", "Sıra boş. Bir şarkı çal, burada görünsün."),
            ("playNow", "Şimdi çal"),
            ("remove", "Sıradan kaldır"),
            ("searchPlaceholder", "Ne dinlemek istersin?  Sanatçı, albüm, şarkı"),
            ("songs", "Şarkılar"),
            ("albums", "Albümler"),
            ("playlists", "Çalma listeleri"),
            ("artists", "Sanatçılar"),
            ("noResults", "Sonuç bulunamadı"),
            ("searchFailed", "Arama yapılamadı. Bağlantını kontrol et."),
            ("error", "Bir şeyler ters gitti"),
            ("retry", "Tekrar dene"),
            ("loading", "Yükleniyor…"),
            ("playSong", "Çal"),
            ("playNext", "Sonra çal"),
            ("addToQueue", "Sıraya ekle"),
            ("goAlbum", "Albüme git"),
            ("goArtist", "Sanatçıya git"),
            ("cancel", "Vazgeç"),
            ("back", "Geri"),
            ("album", "Albüm"),
            ("single", "Tekli"),
            ("playlist", "Çalma listesi"),
            ("artist", "Sanatçı"),
            ("popular", "Popüler"),
            ("likedSongs", "Beğenilen Şarkılar"),
            ("libraryEmpty", "Kitaplığında henüz bir şey yok")
        };

        var dict = new Dictionary<string, string>(StringComparer.Ordinal);
        foreach (var (jsKey, trKey) in keys)
            dict[jsKey] = Tr(trKey).Replace("ShadeTube", "OmniTune", StringComparison.Ordinal);

        return JsonSerializer.Serialize(new
        {
            lang = string.IsNullOrEmpty(AppSettings.Current.Language)
                ? CultureInfo.CurrentUICulture.TwoLetterISOLanguageName
                : AppSettings.Current.Language,
            s = dict
        });
    }

    private string Tr(string key) => _bridge.Translate?.Invoke(key) ?? I18n.Tr(key);

    private uint AddCachedList(PlayContext ctx, List<Track> tracks)
    {
        lock (_listLock)
        {
            uint h = _nextListHandle++;
            _lists.AddLast(new CachedList { Handle = h, Context = ctx, Tracks = tracks });
            while (_lists.Count > 16) _lists.RemoveFirst();
            return h;
        }
    }

    private CachedList? FindList(uint handle)
    {
        lock (_listLock)
            return _lists.FirstOrDefault(l => l.Handle == handle);
    }

    private async Task DispatchUiAsync(Func<Task> action)
    {
        if (_bridge.DispatchUiAsync != null)
            await _bridge.DispatchUiAsync(action);
        else
            await action();
    }

    private bool TryGetBlockedRetrySec(string peer, long nowMs, out int retryAfterSec)
    {
        retryAfterSec = 0;
        if (!_throttle.TryGetValue(peer, out var st)) return false;
        lock (st)
        {
            if (st.BlockedUntilMs <= nowMs) return false;
            retryAfterSec = (int)((st.BlockedUntilMs - nowMs + 999) / 1000);
            return true;
        }
    }

    private void NoteAuthFailure(string peer, long nowMs)
    {
        var st = _throttle.GetOrAdd(peer, _ => new AuthFailureState());
        lock (st)
        {
            st.Count++;
            if (st.Count >= 5)
            {
                int shift = Math.Min(4, st.Count - 5);
                st.BlockedUntilMs = nowMs + (10_000L << shift);
            }
        }
    }

    private void ClearAuthFailure(string peer) => _throttle.TryRemove(peer, out _);

    private static string? ExtractBearerToken(string? authHeader)
    {
        if (string.IsNullOrWhiteSpace(authHeader)) return null;
        if (!authHeader.StartsWith("Bearer ", StringComparison.OrdinalIgnoreCase)) return null;
        return authHeader["Bearer ".Length..].Trim();
    }

    private static void SetJson(HttpResp res, int status, string json)
    {
        res.Status = status;
        res.ContentType = "application/json; charset=utf-8";
        res.Body = Encoding.UTF8.GetBytes(json);
    }

    public void Dispose() => Stop();
}
