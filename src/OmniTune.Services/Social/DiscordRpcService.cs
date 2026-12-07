using System;
using System.Collections.Generic;
using System.IO.Pipes;
using System.Text;
using System.Text.Json;
using System.Threading;
using System.Threading.Tasks;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Core.Storage;

namespace OmniTune.Services.Social;

public sealed class DiscordRpcService : IDisposable
{
    private NamedPipeClientStream? _pipe;
    private readonly SemaphoreSlim _gate = new(1, 1);
    private readonly Queue<long> _sendTimes = new();
    private string _lastSignature = "";
    private long _lastSentTick;
    private long _nextConnectTick;
    private int _backoffMs = 5000;

    public bool IsConnected => _pipe?.IsConnected == true;

    public void UpdatePresence(Track? track, bool isPlaying, long positionMs = 0)
    {
        if (!AppSettings.Current.DiscordEnabled || string.IsNullOrWhiteSpace(AppSettings.Current.DiscordAppId) || track == null)
        {
            ClearPresence();
            return;
        }

        long startUnix = isPlaying && positionMs >= 0
            ? DateTimeOffset.UtcNow.ToUnixTimeSeconds() - (positionMs / 1000)
            : 0;
        long endUnix = isPlaying && track.DurationMs > 0
            ? startUnix + (track.DurationMs / 1000)
            : 0;
        var sig = $"{track.Id}|{isPlaying}|{startUnix / 5}";
        long now = Environment.TickCount64;
        if (sig == _lastSignature && now - _lastSentTick < 2000) return;

        _ = Task.Run(async () =>
        {
            await _gate.WaitAsync();
            try
            {
                if (!EnsureConnected() || !CanSendRateLimit()) return;

                var imgUrl = MediaImage.Pick(track.Album.Images, 250)?.Url ?? "";
                object? timestamps = startUnix > 0
                    ? (endUnix > startUnix ? new { start = startUnix * 1000, end = endUnix * 1000 } : new { start = startUnix * 1000, end = (long?)null })
                    : null;
                object? assets = Uri.TryCreate(imgUrl, UriKind.Absolute, out var u) && u.Scheme.StartsWith("http", StringComparison.OrdinalIgnoreCase)
                    ? new { large_image = imgUrl, large_text = track.Album.Name }
                    : null;

                var payload = new
                {
                    cmd = "SET_ACTIVITY",
                    args = new
                    {
                        pid = Environment.ProcessId,
                        activity = new
                        {
                            details = track.Name.Length > 120 ? track.Name[..120] : track.Name,
                            state = isPlaying ? $"by {track.ArtistLine}" : $"Paused · {track.ArtistLine}",
                            type = 2,
                            timestamps,
                            assets
                        }
                    },
                    nonce = Guid.NewGuid().ToString("N")
                };
                SendFrame(1, JsonSerializer.Serialize(payload, SafeStorage.JsonOpts));
                _lastSignature = sig;
                _lastSentTick = Environment.TickCount64;
                _sendTimes.Enqueue(_lastSentTick);
            }
            catch { ClosePipe(); }
            finally { _gate.Release(); }
        });
    }

    public void ClearPresence()
    {
        if (_pipe == null || !_pipe.IsConnected) return;
        _ = Task.Run(async () =>
        {
            await _gate.WaitAsync();
            try
            {
                SendFrame(1, JsonSerializer.Serialize(new { cmd = "SET_ACTIVITY", args = new { pid = Environment.ProcessId, activity = (object?)null }, nonce = Guid.NewGuid().ToString("N") }));
                _lastSignature = "";
                if (!AppSettings.Current.DiscordEnabled) ClosePipe();
            }
            catch { ClosePipe(); }
            finally { _gate.Release(); }
        });
    }

    private bool EnsureConnected()
    {
        if (_pipe != null && _pipe.IsConnected) return true;
        long now = Environment.TickCount64;
        if (now < _nextConnectTick) return false;

        for (int i = 0; i <= 9; i++)
        {
            try
            {
                var p = new NamedPipeClientStream(".", $"discord-ipc-{i}", PipeDirection.InOut);
                p.Connect(150);
                _pipe = p;
                SendFrame(0, JsonSerializer.Serialize(new { v = 1, client_id = AppSettings.Current.DiscordAppId }));
                _backoffMs = 5000;
                return true;
            }
            catch { }
        }
        _nextConnectTick = now + _backoffMs;
        _backoffMs = Math.Min(_backoffMs * 2, 60_000);
        return false;
    }

    private bool CanSendRateLimit()
    {
        long cutoff = Environment.TickCount64 - 20_000;
        while (_sendTimes.Count > 0 && _sendTimes.Peek() < cutoff) _sendTimes.Dequeue();
        return _sendTimes.Count < 5;
    }

    private void ClosePipe()
    {
        try { _pipe?.Dispose(); } catch { }
        _pipe = null;
    }

    private void SendFrame(int opcode, string json)
    {
        if (_pipe == null || !_pipe.IsConnected) return;
        var body = Encoding.UTF8.GetBytes(json);
        var hdr = new byte[8];
        BitConverter.GetBytes(opcode).CopyTo(hdr, 0);
        BitConverter.GetBytes(body.Length).CopyTo(hdr, 4);
        _pipe.Write(hdr);
        _pipe.Write(body);
        _pipe.Flush();
    }

    public void Dispose() => ClosePipe();
}
