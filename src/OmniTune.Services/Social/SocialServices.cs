using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Threading;
using System.Threading.Tasks;
using MQTTnet;
using MQTTnet.Client;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Core.Storage;

namespace OmniTune.Services.Social;

public sealed class JamMember
{
    public string DeviceId { get; set; } = "";
    public string Name { get; set; } = "";
    public bool Online { get; set; } = true;
    public bool Host { get; set; }
    public long LastSeenMs { get; set; }
}

public sealed class ListenTogetherService : IDisposable
{
    private static readonly string[] BuiltInBrokers =
    [
        "broker.emqx.io",
        "broker.hivemq.com",
        "test.mosquitto.org"
    ];

    private const int ResumeWindowSec = 10 * 60;
    private const int MaxMembers = 10;

    private IMqttClient? _client;
    private byte[]? _roomKey;
    private byte[]? _roomIdBytes;
    private string _topicBase = "";
    private Timer? _heartbeatTimer;

    private readonly string _deviceId = LoadOrCreateDeviceId();
    private ulong _seqEpoch;
    private ulong _seqCounter;
    private readonly Dictionary<string, (ulong Top, ulong Bits, bool Any)> _replay = new(StringComparer.Ordinal);
    private readonly HashSet<string> _bans = new(StringComparer.Ordinal);
    private readonly object _syncLock = new();
    private readonly object _membersLock = new();
    private readonly List<JamMember> _members = [];

    private long _clockOffsetMs;
    private bool _hasClockOffset;

    public bool IsActive { get; private set; }
    public bool IsHost { get; private set; }
    public bool Connected { get; private set; }
    public string ActiveBroker { get; private set; } = "";
    public string RoomCode { get; private set; } = "";
    public string InviteLink { get; private set; } = "";
    public string HostName { get; private set; } = "";
    public bool GuestsCanControl { get; private set; } = true;
    public string SyncStatusText { get; private set; } = "";
    public bool IsSyncAligned { get; private set; } = true;

    public List<JamMember> GetMembersSnapshot()
    {
        lock (_membersLock) return _members.ToList();
    }

    public List<string> Peers
    {
        get { lock (_membersLock) return _members.Where(m => m.Online).Select(m => m.Name).ToList(); }
    }

    public event Action? OnChanged;
    public event Action<Track?, List<Track>, long, bool, bool>? OnRemoteState;
    public event Action<Track, string>? OnGuestAddRequest;
    public event Action<string, long>? OnGuestTransportRequest;
    public event Action<string>? OnToast;

    public string MyName => !string.IsNullOrWhiteSpace(AppSettings.Current.JamName)
        ? AppSettings.Current.JamName.Trim()
        : Environment.UserName;

    private static string LoadOrCreateDeviceId()
    {
        try
        {
            if (File.Exists(AppPaths.JamFile))
            {
                using var doc = JsonDocument.Parse(File.ReadAllText(AppPaths.JamFile));
                if (doc.RootElement.TryGetProperty("device", out var d) && !string.IsNullOrWhiteSpace(d.GetString()))
                    return d.GetString()!;
            }
        }
        catch { }

        var id = Convert.ToHexString(RandomNumberGenerator.GetBytes(8)).ToLowerInvariant();
        try { File.WriteAllText(AppPaths.JamFile, JsonSerializer.Serialize(new { device = id })); } catch { }
        return id;
    }

    public async Task<string> StartHostSessionAsync(string hostName, Track? current = null, IReadOnlyList<Track>? queue = null, long posMs = 0, bool playing = false)
    {
        ResetRoomState();
        _roomIdBytes = RandomNumberGenerator.GetBytes(12);
        _roomKey = RandomNumberGenerator.GetBytes(32);
        RoomCode = Convert.ToHexString(_roomIdBytes[..4]);
        HostName = string.IsNullOrWhiteSpace(hostName) ? MyName : hostName.Trim();
        IsHost = true;
        IsActive = true;
        GuestsCanControl = true;
        lock (_membersLock)
            _members.Add(new JamMember { DeviceId = _deviceId, Name = HostName, Host = true, Online = true, LastSeenMs = Environment.TickCount64 });

        await ConnectWithFailoverAsync(BrokerOrder(null));
        InviteLink = FormatInvite(_roomIdBytes, _roomKey, ActiveBroker);
        SaveResumeState();
        await BroadcastHostStateAsync(current, queue ?? [], posMs, playing, away: false);
        StartTimers();
        OnChanged?.Invoke();
        return InviteLink;
    }

    public async Task JoinSessionAsync(string inviteOrCode, string guestName)
    {
        var raw = (inviteOrCode ?? "").Trim();
        if (string.IsNullOrEmpty(raw)) return;

        ResetRoomState();
        string? preferredBroker = null;
        if (TryParseInvite(raw, out var rId, out var rKey, out var brk))
        {
            _roomIdBytes = rId;
            _roomKey = rKey;
            RoomCode = Convert.ToHexString(rId[..Math.Min(4, rId.Length)]);
            preferredBroker = brk;
            InviteLink = raw;
        }
        else
        {
            var code = raw.Replace("omnitune://jam/", "", StringComparison.OrdinalIgnoreCase)
                          .Replace("shadetube://jam/", "", StringComparison.OrdinalIgnoreCase)
                          .Trim().ToUpperInvariant();
            RoomCode = code;
            _roomIdBytes = SHA256.HashData(Encoding.UTF8.GetBytes($"omnitune-jam-id-{code}"))[..12];
            _roomKey = SHA256.HashData(Encoding.UTF8.GetBytes($"omnitune-jam-{code}"));
            InviteLink = $"omnitune://jam/{code}";
        }

        IsHost = false;
        IsActive = true;
        var name = string.IsNullOrWhiteSpace(guestName) ? MyName : guestName.Trim();
        lock (_membersLock)
            _members.Add(new JamMember { DeviceId = _deviceId, Name = name, Host = false, Online = true, LastSeenMs = Environment.TickCount64 });
        SyncStatusText = "Connecting…";
        IsSyncAligned = false;

        await ConnectWithFailoverAsync(BrokerOrder(preferredBroker));
        await PublishEnvelopeAsync($"{_topicBase}/g", "hello", new { name, pv = 2 });
        SaveResumeState();
        StartTimers();
        OnChanged?.Invoke();
    }

    public async Task TryResumeSessionAsync()
    {
        try
        {
            if (File.Exists(AppPaths.JamHostDatFile))
            {
                var raw = SafeStorage.ReadProtected(AppPaths.JamHostDatFile);
                if (!string.IsNullOrEmpty(raw))
                {
                    using var doc = JsonDocument.Parse(raw);
                    long savedAt = doc.RootElement.TryGetProperty("at", out var at) ? at.GetInt64() : 0;
                    if (DateTimeOffset.UtcNow.ToUnixTimeSeconds() - savedAt <= ResumeWindowSec)
                    {
                        var inv = doc.RootElement.GetProperty("invite").GetString() ?? "";
                        if (TryParseInvite(inv, out var id, out var key, out var brk))
                        {
                            ResetRoomState();
                            _roomIdBytes = id;
                            _roomKey = key;
                            RoomCode = Convert.ToHexString(id[..4]);
                            HostName = MyName;
                            IsHost = true;
                            IsActive = true;
                            InviteLink = inv;
                            lock (_membersLock)
                                _members.Add(new JamMember { DeviceId = _deviceId, Name = HostName, Host = true, Online = true, LastSeenMs = Environment.TickCount64 });
                            await ConnectWithFailoverAsync(BrokerOrder(brk));
                            StartTimers();
                            OnChanged?.Invoke();
                            return;
                        }
                    }
                }
                TryDeleteFile(AppPaths.JamHostDatFile);
            }
            if (File.Exists(AppPaths.JamGuestDatFile))
            {
                var raw = SafeStorage.ReadProtected(AppPaths.JamGuestDatFile);
                if (!string.IsNullOrEmpty(raw))
                {
                    using var doc = JsonDocument.Parse(raw);
                    long savedAt = doc.RootElement.TryGetProperty("at", out var at) ? at.GetInt64() : 0;
                    var inv = doc.RootElement.GetProperty("invite").GetString() ?? "";
                    if (DateTimeOffset.UtcNow.ToUnixTimeSeconds() - savedAt <= ResumeWindowSec && !string.IsNullOrEmpty(inv))
                    {
                        await JoinSessionAsync(inv, MyName);
                        return;
                    }
                }
                TryDeleteFile(AppPaths.JamGuestDatFile);
            }
        }
        catch { }
    }

    private void SaveResumeState()
    {
        try
        {
            if (!IsActive || string.IsNullOrEmpty(InviteLink)) return;
            var json = JsonSerializer.Serialize(new { invite = InviteLink, at = DateTimeOffset.UtcNow.ToUnixTimeSeconds() });
            SafeStorage.WriteProtected(IsHost ? AppPaths.JamHostDatFile : AppPaths.JamGuestDatFile, json);
        }
        catch { }
    }

    private static List<string> BrokerOrder(string? preferred)
    {
        var list = new List<string>();
        void Add(string? b)
        {
            var s = b?.Trim() ?? "";
            if (!string.IsNullOrEmpty(s) && !list.Contains(s, StringComparer.OrdinalIgnoreCase)) list.Add(s);
        }
        Add(preferred);
        Add(AppSettings.Current.JamBroker);
        foreach (var b in BuiltInBrokers) Add(b);
        return list;
    }

    private void UpdateTopics()
    {
        var hash = Convert.ToHexString(SHA256.HashData(_roomIdBytes ?? [])).ToLowerInvariant()[..24];
        _topicBase = $"omnitune/jam/v1/{hash}";
    }

    private async Task ConnectWithFailoverAsync(List<string> brokers)
    {
        UpdateTopics();
        var topicAll = $"{_topicBase}/#";

        foreach (var broker in brokers)
        {
            try
            {
                try { if (_client != null) await _client.DisconnectAsync(); } catch { }
                var factory = new MqttFactory();
                _client = factory.CreateMqttClient();
                _seqEpoch = (ulong)DateTimeOffset.UtcNow.ToUnixTimeSeconds();
                _seqCounter = 0;

                var willTopic = IsHost ? $"{_topicBase}/h" : $"{_topicBase}/g";
                var willPayload = SealEnvelope(willTopic, "bye", new { reason = IsHost ? "away" : "lost" }, will: true);

                var opts = new MqttClientOptionsBuilder()
                    .WithTcpServer(broker, 1883)
                    .WithClientId($"ot_{_deviceId[..10]}_{RandomNumberGenerator.GetInt32(1000, 9999)}")
                    .WithWillTopic(willTopic)
                    .WithWillPayload(willPayload)
                    .WithTimeout(TimeSpan.FromSeconds(5))
                    .Build();

                _client.ApplicationMessageReceivedAsync += HandleMqttMessageAsync;
                using var cts = new CancellationTokenSource(TimeSpan.FromSeconds(6));
                await _client.ConnectAsync(opts, cts.Token);
                await _client.SubscribeAsync(topicAll);
                ActiveBroker = broker;
                Connected = true;
                return;
            }
            catch (Exception ex)
            {
                AppLogger.Warn("ListenTogether", $"Broker {broker} failed: {ex.Message}");
            }
        }
        Connected = false;
    }

    private Task HandleMqttMessageAsync(MqttApplicationMessageReceivedEventArgs e)
    {
        try
        {
            var topic = e.ApplicationMessage.Topic;
            var wire = e.ApplicationMessage.PayloadSegment.ToArray();
            if (wire.Length == 0) return Task.CompletedTask;

            if (!OpenEnvelope(topic, wire, out var type, out var sender, out var seq, out var body))
                return Task.CompletedTask;

            if (sender == _deviceId || _bans.Contains(sender) || !AcceptReplay(sender, seq))
                return Task.CompletedTask;

            long nowMs = Environment.TickCount64;
            JamMember? existing;
            lock (_membersLock) existing = _members.FirstOrDefault(m => m.DeviceId == sender);

            if (topic.EndsWith("/state", StringComparison.Ordinal) && !IsHost)
            {
                HandleGuestStateMessage(body, nowMs);
            }
            else if (topic.EndsWith("/h", StringComparison.Ordinal) && !IsHost)
            {
                HandleGuestHostEvent(type, body, existing, nowMs);
            }
            else if (topic.EndsWith("/g", StringComparison.Ordinal) && IsHost)
            {
                HandleHostGuestMessage(type, sender, body, existing, nowMs);
            }
        }
        catch { }
        return Task.CompletedTask;
    }

    private void HandleGuestStateMessage(JsonElement body, long nowMs)
    {
        HostName = body.TryGetProperty("hostName", out var hn) ? (hn.GetString() ?? "Host") : "Host";
        GuestsCanControl = !body.TryGetProperty("gc", out var gc) || gc.GetBoolean();
        long posMs = body.TryGetProperty("posMs", out var p) ? p.GetInt64() : 0;
        bool playing = body.TryGetProperty("playing", out var pl) && pl.GetBoolean();
        bool away = body.TryGetProperty("away", out var aw) && aw.GetBoolean();

        if (body.TryGetProperty("bans", out var bansEl) && bansEl.ValueKind == JsonValueKind.Array)
        {
            foreach (var b in bansEl.EnumerateArray())
            {
                if ((b.GetString() ?? "") == _deviceId)
                {
                    LeaveSession(notifyEnd: false);
                    OnToast?.Invoke("You were removed from the Listen Together session");
                    return;
                }
            }
        }

        if (body.TryGetProperty("members", out var mEl) && mEl.ValueKind == JsonValueKind.Array)
        {
            lock (_membersLock)
            {
                _members.Clear();
                foreach (var m in mEl.EnumerateArray())
                {
                    _members.Add(new JamMember
                    {
                        DeviceId = m.TryGetProperty("d", out var md) ? (md.GetString() ?? "") : "",
                        Name = m.TryGetProperty("n", out var mn) ? (mn.GetString() ?? "Listener") : "Listener",
                        Host = m.TryGetProperty("h", out var mh) && mh.GetBoolean(),
                        Online = !m.TryGetProperty("o", out var mo) || mo.GetBoolean(),
                        LastSeenMs = nowMs
                    });
                }
            }
        }

        Track? curTrack = null;
        if (body.TryGetProperty("cur", out var curEl) && curEl.ValueKind == JsonValueKind.String)
            curTrack = JsonSerializer.Deserialize<Track>(curEl.GetString()!, SafeStorage.JsonOpts);

        var qList = new List<Track>();
        if (body.TryGetProperty("q", out var qEl) && qEl.ValueKind == JsonValueKind.Array)
        {
            foreach (var item in qEl.EnumerateArray())
            {
                if (item.ValueKind == JsonValueKind.String)
                {
                    var tr = JsonSerializer.Deserialize<Track>(item.GetString()!, SafeStorage.JsonOpts);
                    if (tr != null) qList.Add(tr);
                }
            }
        }

        long driftMs = _hasClockOffset ? Math.Clamp(_clockOffsetMs, -2000, 2000) : 0;
        long targetPos = Math.Max(0, posMs + (playing ? driftMs : 0));
        SyncStatusText = away ? "Host paused / away" : $"Synced · ±{Math.Abs(driftMs)} ms";
        IsSyncAligned = !away;

        _ = PublishEnvelopeAsync($"{_topicBase}/g", "ping", new { t = nowMs });
        OnRemoteState?.Invoke(curTrack, qList, targetPos, playing && !away, GuestsCanControl);
        OnChanged?.Invoke();
    }

    private void HandleGuestHostEvent(string type, JsonElement body, JamMember? existing, long nowMs)
    {
        if (type == "pong" && body.TryGetProperty("t", out var tEl))
        {
            long rtt = nowMs - tEl.GetInt64();
            if (rtt is >= 0 and < 3000)
            {
                _clockOffsetMs = rtt / 2;
                _hasClockOffset = true;
                SyncStatusText = $"Synced · RTT {rtt} ms";
                IsSyncAligned = true;
                OnChanged?.Invoke();
            }
        }
        else if (type == "kick" && body.TryGetProperty("d", out var kd) && kd.GetString() == _deviceId)
        {
            LeaveSession(notifyEnd: false);
            OnToast?.Invoke("Removed from session");
        }
        else if (type == "end")
        {
            LeaveSession(notifyEnd: false);
            OnToast?.Invoke("Host ended the Listen Together session");
        }
        else if (type == "move" && body.TryGetProperty("invite", out var invEl))
        {
            var nextInv = invEl.GetString() ?? "";
            if (!string.IsNullOrEmpty(nextInv)) _ = JoinSessionAsync(nextInv, MyName);
        }
        else if (type == "hb" && existing != null)
        {
            lock (_membersLock) { existing.LastSeenMs = nowMs; existing.Online = true; }
        }
    }

    private void HandleHostGuestMessage(string type, string sender, JsonElement body, JamMember? existing, long nowMs)
    {
        if (type == "hello")
        {
            var name = body.TryGetProperty("name", out var nEl) ? (nEl.GetString() ?? "Guest") : "Guest";
            lock (_membersLock)
            {
                if (existing == null && _members.Count < MaxMembers)
                    _members.Add(new JamMember { DeviceId = sender, Name = name, Online = true, LastSeenMs = nowMs });
                else if (existing != null)
                {
                    existing.Name = name;
                    existing.Online = true;
                    existing.LastSeenMs = nowMs;
                }
            }
            OnChanged?.Invoke();
        }
        else if (type == "hb" && existing != null)
        {
            lock (_membersLock) { existing.Online = true; existing.LastSeenMs = nowMs; }
        }
        else if (type == "bye" && existing != null)
        {
            lock (_membersLock) { existing.Online = false; }
            OnChanged?.Invoke();
        }
        else if (type == "ping" && body.TryGetProperty("t", out var pingT))
        {
            _ = PublishEnvelopeAsync($"{_topicBase}/h", "pong", new { t = pingT.GetInt64(), to = sender });
        }
        else if (type == "req")
        {
            var action = body.TryGetProperty("a", out var aEl) ? (aEl.GetString() ?? "") : "";
            var guestName = existing?.Name ?? "Guest";
            if (action == "add" && body.TryGetProperty("tr", out var trEl) && trEl.ValueKind == JsonValueKind.String)
            {
                var tr = JsonSerializer.Deserialize<Track>(trEl.GetString()!, SafeStorage.JsonOpts);
                if (tr != null)
                {
                    tr.AddedBy = guestName;
                    OnGuestAddRequest?.Invoke(tr, guestName);
                }
            }
            else if (GuestsCanControl && action is "toggle" or "next" or "prev" or "seek")
            {
                long seekMs = body.TryGetProperty("posMs", out var pm) ? pm.GetInt64() : 0;
                OnGuestTransportRequest?.Invoke(action, seekMs);
            }
        }
    }

    public Task BroadcastStateAsync(Track? track, long posMs, bool playing) =>
        BroadcastHostStateAsync(track, [], posMs, playing, away: false);

    public async Task BroadcastHostStateAsync(Track? current, IReadOnlyList<Track> upcoming, long posMs, bool playing, bool away = false)
    {
        if (!IsActive || !IsHost || _client == null || !_client.IsConnected) return;
        var payload = new
        {
            hostName = HostName,
            gc = GuestsCanControl,
            posMs,
            playing,
            away,
            cur = current == null ? null : JsonSerializer.Serialize(current, SafeStorage.JsonOpts),
            q = upcoming.Take(50).Select(t => JsonSerializer.Serialize(t, SafeStorage.JsonOpts)).ToArray(),
            bans = _bans.ToArray(),
            members = GetMembersSnapshot().Select(m => new { d = m.DeviceId, n = m.Name, h = m.Host, o = m.Online }).ToArray()
        };
        await PublishEnvelopeAsync($"{_topicBase}/state", "state", payload, retain: true);
    }

    public Task RequestGuestAddAsync(Track track) =>
        !IsActive || IsHost ? Task.CompletedTask
            : PublishEnvelopeAsync($"{_topicBase}/g", "req", new { a = "add", tr = JsonSerializer.Serialize(track, SafeStorage.JsonOpts) });

    public Task RequestGuestTransportAsync(string action, long posMs = 0) =>
        !IsActive || IsHost || !GuestsCanControl ? Task.CompletedTask
            : PublishEnvelopeAsync($"{_topicBase}/g", "req", new { a = action, posMs });

    public void SetGuestsControl(bool allow)
    {
        if (!IsHost) return;
        GuestsCanControl = allow;
        OnChanged?.Invoke();
    }

    public async Task RemoveMemberAsync(string deviceId)
    {
        if (!IsHost || string.IsNullOrEmpty(deviceId) || deviceId == _deviceId) return;
        _bans.Add(deviceId);
        lock (_membersLock) _members.RemoveAll(m => m.DeviceId == deviceId);
        await PublishEnvelopeAsync($"{_topicBase}/h", "kick", new { d = deviceId });
        OnChanged?.Invoke();
    }

    public async Task<string> RotateInviteAsync(Track? current, IReadOnlyList<Track> queue, long posMs, bool playing)
    {
        if (!IsHost) return InviteLink;
        var nextRoomId = RandomNumberGenerator.GetBytes(12);
        var nextKey = RandomNumberGenerator.GetBytes(32);
        var newInvite = FormatInvite(nextRoomId, nextKey, ActiveBroker);
        await PublishEnvelopeAsync($"{_topicBase}/h", "move", new { invite = newInvite });

        _roomIdBytes = nextRoomId;
        _roomKey = nextKey;
        RoomCode = Convert.ToHexString(nextRoomId[..4]);
        InviteLink = newInvite;
        _bans.Clear();
        lock (_syncLock) _replay.Clear();
        UpdateTopics();
        if (_client != null && _client.IsConnected)
            await _client.SubscribeAsync($"{_topicBase}/#");
        SaveResumeState();
        await BroadcastHostStateAsync(current, queue, posMs, playing, away: false);
        OnChanged?.Invoke();
        return newInvite;
    }

    private void StartTimers()
    {
        _heartbeatTimer?.Dispose();
        _heartbeatTimer = new Timer(async _ =>
        {
            if (!IsActive || _client == null || !_client.IsConnected) return;
            try
            {
                await PublishEnvelopeAsync(IsHost ? $"{_topicBase}/h" : $"{_topicBase}/g", "hb", new { });
                long now = Environment.TickCount64;
                bool pruned = false;
                lock (_membersLock)
                {
                    foreach (var m in _members)
                    {
                        if (m.DeviceId == _deviceId) continue;
                        bool on = now - m.LastSeenMs < 35_000;
                        if (m.Online != on) { m.Online = on; pruned = true; }
                    }
                }
                if (pruned) OnChanged?.Invoke();
            }
            catch { }
        }, null, 10_000, 10_000);
    }

    private bool AcceptReplay(string device, ulong seq)
    {
        lock (_syncLock)
        {
            if (!_replay.TryGetValue(device, out var w) || !w.Any)
            {
                _replay[device] = (seq, 1UL, true);
                return true;
            }
            if (seq > w.Top)
            {
                ulong shift = seq - w.Top;
                ulong newBits = shift >= 64 ? 1UL : ((w.Bits << (int)shift) | 1UL);
                _replay[device] = (seq, newBits, true);
                return true;
            }
            ulong diff = w.Top - seq;
            if (diff >= 64) return false;
            ulong mask = 1UL << (int)diff;
            if ((w.Bits & mask) != 0) return false;
            _replay[device] = (w.Top, w.Bits | mask, true);
            return true;
        }
    }

    private async Task PublishEnvelopeAsync(string topic, string type, object body, bool retain = false)
    {
        if (_client == null || !_client.IsConnected) return;
        var sealedBytes = SealEnvelope(topic, type, body, will: false);
        var msg = new MqttApplicationMessageBuilder()
            .WithTopic(topic)
            .WithPayload(sealedBytes)
            .WithRetainFlag(retain)
            .Build();
        await _client.PublishAsync(msg);
    }

    private byte[] SealEnvelope(string topic, string type, object body, bool will)
    {
        ulong seq;
        lock (_syncLock)
        {
            seq = will ? ((_seqEpoch << 24) | 0x800000UL) : ((_seqEpoch << 24) | (++_seqCounter & 0x7FFFFFUL));
        }
        var env = JsonSerializer.Serialize(new { v = 1, t = type, d = _deviceId, s = seq, b = body });
        var key = _roomKey ?? SHA256.HashData(Encoding.UTF8.GetBytes("omnitune-default"));
        var nonce = RandomNumberGenerator.GetBytes(12);
        var pt = Encoding.UTF8.GetBytes(env);
        var ct = new byte[pt.Length];
        var tag = new byte[16];
        var aad = Encoding.UTF8.GetBytes(topic);
        using var aes = new AesGcm(key, 16);
        aes.Encrypt(nonce, pt, ct, tag, aad);
        var wire = new byte[2 + 12 + ct.Length + 16];
        wire[0] = (byte)'J';
        wire[1] = 1;
        Buffer.BlockCopy(nonce, 0, wire, 2, 12);
        Buffer.BlockCopy(ct, 0, wire, 14, ct.Length);
        Buffer.BlockCopy(tag, 0, wire, 14 + ct.Length, 16);
        return wire;
    }

    private bool OpenEnvelope(string topic, byte[] wire, out string type, out string sender, out ulong seq, out JsonElement body)
    {
        type = ""; sender = ""; seq = 0; body = default;
        if (wire.Length < 30 || wire[0] != (byte)'J' || wire[1] != 1) return false;
        var key = _roomKey;
        if (key == null) return false;
        var nonce = wire.AsSpan(2, 12);
        int ctLen = wire.Length - 30;
        var ct = wire.AsSpan(14, ctLen);
        var tag = wire.AsSpan(14 + ctLen, 16);
        var pt = new byte[ctLen];
        var aad = Encoding.UTF8.GetBytes(topic);
        using var aes = new AesGcm(key, 16);
        aes.Decrypt(nonce, ct, tag, pt, aad);
        using var doc = JsonDocument.Parse(pt);
        var root = doc.RootElement;
        if (root.TryGetProperty("v", out var vEl) && vEl.GetInt32() != 1) return false;
        type = root.GetProperty("t").GetString() ?? "";
        sender = root.GetProperty("d").GetString() ?? "";
        seq = root.GetProperty("s").GetUInt64();
        body = root.GetProperty("b").Clone();
        return !string.IsNullOrEmpty(type) && !string.IsNullOrEmpty(sender);
    }

    public static string FormatInvite(byte[] roomId, byte[] key, string broker)
    {
        var idB64 = Convert.ToBase64String(roomId).TrimEnd('=').Replace('+', '-').Replace('/', '_');
        var kB64 = Convert.ToBase64String(key).TrimEnd('=').Replace('+', '-').Replace('/', '_');
        return $"omnitune://jam/{idB64}|{kB64}|{broker}";
    }

    public static bool TryParseInvite(string input, out byte[] roomId, out byte[] key, out string broker)
    {
        roomId = []; key = []; broker = "";
        var s = input.Trim();
        if (s.StartsWith("omnitune://jam/", StringComparison.OrdinalIgnoreCase)) s = s["omnitune://jam/".Length..];
        else if (s.StartsWith("shadetube://jam/", StringComparison.OrdinalIgnoreCase)) s = s["shadetube://jam/".Length..];
        var parts = s.Split('|');
        if (parts.Length < 2) return false;
        try
        {
            static byte[] Dec(string u)
            {
                u = u.Replace('-', '+').Replace('_', '/');
                while (u.Length % 4 != 0) u += '=';
                return Convert.FromBase64String(u);
            }
            roomId = Dec(parts[0]);
            key = Dec(parts[1]);
            broker = parts.Length >= 3 ? parts[2] : "";
            return roomId.Length >= 8 && key.Length == 32;
        }
        catch { return false; }
    }

    private void ResetRoomState()
    {
        _heartbeatTimer?.Dispose();
        _heartbeatTimer = null;
        lock (_membersLock) _members.Clear();
        _bans.Clear();
        lock (_syncLock) _replay.Clear();
        _hasClockOffset = false;
        _clockOffsetMs = 0;
        SyncStatusText = "";
        IsSyncAligned = true;
    }

    public void LeaveSession(bool notifyEnd = true)
    {
        if (IsActive && _client != null && _client.IsConnected)
        {
            try
            {
                if (IsHost && notifyEnd)
                {
                    _ = PublishEnvelopeAsync($"{_topicBase}/h", "end", new { });
                    _ = PublishEnvelopeAsync($"{_topicBase}/state", "state", new { ended = true }, retain: true);
                }
                else
                {
                    _ = PublishEnvelopeAsync($"{_topicBase}/g", "bye", new { });
                }
            }
            catch { }
        }
        IsActive = false;
        IsHost = false;
        Connected = false;
        ResetRoomState();
        TryDeleteFile(AppPaths.JamHostDatFile);
        TryDeleteFile(AppPaths.JamGuestDatFile);
        try { _client?.DisconnectAsync(); } catch { }
        OnChanged?.Invoke();
    }

    private static void TryDeleteFile(string path) { try { if (File.Exists(path)) File.Delete(path); } catch { } }

    public void Dispose()
    {
        _heartbeatTimer?.Dispose();
        try { _client?.DisconnectAsync(); } catch { }
    }
}
