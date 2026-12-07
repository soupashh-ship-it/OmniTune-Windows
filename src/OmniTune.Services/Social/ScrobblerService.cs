using System;
using System.Collections.Generic;
using System.Linq;
using System.Net.Http;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Threading.Tasks;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Core.Storage;

namespace OmniTune.Services.Social;

/// <summary>
/// Tracks real listened playback time (excluding seeks and pauses) to trigger Scrobbling
/// when real listening crosses min(50% duration, 4 minutes) on tracks > 30s.
/// </summary>
public sealed class ScrobbleListenClock
{
    public const long MinTrackMs = 30_000;
    public const long MaxThresholdMs = 240_000;
    public const long SeekToleranceMs = 1_500;

    public long DurationMs { get; private set; }
    public long ListenedMs { get; private set; }
    public bool Fired { get; private set; }

    private long _lastPosMs;
    private long _lastWallMs;
    private bool _lastPlaying;

    public void Reset(long durationMs, long wallMs)
    {
        DurationMs = durationMs;
        ListenedMs = 0;
        _lastPosMs = 0;
        _lastWallMs = wallMs;
        _lastPlaying = false;
        Fired = false;
    }

    public void LearnDuration(long durationMs)
    {
        if (DurationMs <= 0 && durationMs > 0) DurationMs = durationMs;
    }

    public long ThresholdMs => DurationMs <= 0 ? MaxThresholdMs : (DurationMs <= MinTrackMs ? -1 : Math.Min(DurationMs / 2, MaxThresholdMs));

    public bool Update(long positionMs, bool playing, long wallMs)
    {
        if (_lastPlaying && playing)
        {
            long posDelta = positionMs - _lastPosMs;
            long wallDelta = Math.Max(0, wallMs - _lastWallMs);
            if (posDelta > 0 && posDelta <= wallDelta + SeekToleranceMs)
                ListenedMs += posDelta;
        }
        _lastPosMs = positionMs;
        _lastWallMs = wallMs;
        _lastPlaying = playing;

        long thr = ThresholdMs;
        if (!Fired && thr > 0 && ListenedMs >= thr)
        {
            Fired = true;
            return true;
        }
        return false;
    }
}

public sealed class ScrobblerSecrets
{
    public string ListenBrainzToken { get; set; } = "";
    public string ListenBrainzUser { get; set; } = "";
    public string LastfmApiKey { get; set; } = "";
    public string LastfmSecret { get; set; } = "";
    public string LastfmSessionKey { get; set; } = "";
    public string LastfmUser { get; set; } = "";
}

public sealed class ScrobblerService
{
    private const string LastfmApi = "https://ws.audioscrobbler.com/2.0/";
    private readonly ScrobbleListenClock _clock = new();
    private readonly Queue<(Track Track, long Unix)> _lfmRetry = new();
    private readonly Queue<(Track Track, long Unix)> _lbRetry = new();
    private Track? _activeTrack;
    private long _startedUnix;
    private bool _sentNowPlaying;
    private string _pendingLfmToken = "";

    public ScrobblerSecrets Secrets { get; private set; } = new();
    public bool LastfmConnected => !string.IsNullOrEmpty(Secrets.LastfmSessionKey);
    public bool ListenBrainzConnected => !string.IsNullOrEmpty(Secrets.ListenBrainzToken);
    public bool LastfmAuthPending => !string.IsNullOrEmpty(_pendingLfmToken);
    public event Action? OnChanged;

    public ScrobblerService() => Load();

    public void Load()
    {
        try
        {
            var raw = SafeStorage.ReadProtected(AppPaths.ScrobbleSecretsFile);
            if (!string.IsNullOrEmpty(raw))
                Secrets = JsonSerializer.Deserialize<ScrobblerSecrets>(raw, SafeStorage.JsonOpts) ?? new();
        }
        catch { }
    }

    public void Save()
    {
        try
        {
            SafeStorage.WriteProtected(AppPaths.ScrobbleSecretsFile, JsonSerializer.Serialize(Secrets, SafeStorage.JsonOpts));
        }
        catch { }
    }

    public void SetLastfmKeys(string apiKey, string secret)
    {
        var k = apiKey.Trim();
        var s = secret.Trim();
        if (k != Secrets.LastfmApiKey) { Secrets.LastfmSessionKey = ""; Secrets.LastfmUser = ""; }
        Secrets.LastfmApiKey = k;
        if (!string.IsNullOrEmpty(s)) Secrets.LastfmSecret = s;
        Save();
        OnChanged?.Invoke();
    }

    public async Task<(string Url, string Error)> LastfmBeginAuthAsync()
    {
        if (string.IsNullOrEmpty(Secrets.LastfmApiKey) || string.IsNullOrEmpty(Secrets.LastfmSecret))
            return ("", "Last.fm API key & secret required");
        var p = new SortedDictionary<string, string>(StringComparer.Ordinal)
        {
            ["api_key"] = Secrets.LastfmApiKey,
            ["method"] = "auth.getToken"
        };
        p["api_sig"] = SignLastfm(p, Secrets.LastfmSecret);
        var url = $"{LastfmApi}?method=auth.getToken&api_key={Uri.EscapeDataString(Secrets.LastfmApiKey)}&api_sig={p["api_sig"]}&format=json";
        var resp = await HttpHelper.Client.GetStringAsync(url);
        using var doc = JsonDocument.Parse(resp);
        if (doc.RootElement.TryGetProperty("token", out var tok))
        {
            _pendingLfmToken = tok.GetString() ?? "";
            OnChanged?.Invoke();
            return ($"https://www.last.fm/api/auth/?api_key={Uri.EscapeDataString(Secrets.LastfmApiKey)}&token={Uri.EscapeDataString(_pendingLfmToken)}", "");
        }
        return ("", "Failed to obtain Last.fm auth token");
    }

    public async Task<(bool Ok, string UserOrError)> LastfmFinishAuthAsync()
    {
        if (string.IsNullOrEmpty(_pendingLfmToken)) return (false, "No pending Last.fm auth");
        var p = new SortedDictionary<string, string>(StringComparer.Ordinal)
        {
            ["api_key"] = Secrets.LastfmApiKey,
            ["method"] = "auth.getSession",
            ["token"] = _pendingLfmToken
        };
        p["api_sig"] = SignLastfm(p, Secrets.LastfmSecret);
        var url = $"{LastfmApi}?method=auth.getSession&api_key={Uri.EscapeDataString(Secrets.LastfmApiKey)}&token={Uri.EscapeDataString(_pendingLfmToken)}&api_sig={p["api_sig"]}&format=json";
        var resp = await HttpHelper.Client.GetStringAsync(url);
        using var doc = JsonDocument.Parse(resp);
        if (doc.RootElement.TryGetProperty("session", out var sess))
        {
            Secrets.LastfmSessionKey = sess.GetProperty("key").GetString() ?? "";
            Secrets.LastfmUser = sess.GetProperty("name").GetString() ?? "";
            _pendingLfmToken = "";
            Save();
            OnChanged?.Invoke();
            return (true, Secrets.LastfmUser);
        }
        var err = doc.RootElement.TryGetProperty("message", out var msg) ? (msg.GetString() ?? "Auth failed") : "Auth not yet approved in browser";
        return (false, err);
    }

    public void LastfmDisconnect()
    {
        Secrets.LastfmSessionKey = "";
        Secrets.LastfmUser = "";
        _pendingLfmToken = "";
        Save();
        OnChanged?.Invoke();
    }

    public async Task<(bool Ok, string UserOrError)> ValidateAndSaveListenBrainzTokenAsync(string token)
    {
        var t = token.Trim();
        if (string.IsNullOrEmpty(t))
        {
            Secrets.ListenBrainzToken = "";
            Secrets.ListenBrainzUser = "";
            Save();
            OnChanged?.Invoke();
            return (true, "");
        }
        try
        {
            using var req = new HttpRequestMessage(HttpMethod.Get, "https://api.listenbrainz.org/1/validate-token");
            req.Headers.Add("Authorization", $"Token {t}");
            var resp = await HttpHelper.Client.SendAsync(req);
            var body = await resp.Content.ReadAsStringAsync();
            using var doc = JsonDocument.Parse(body);
            if (doc.RootElement.TryGetProperty("valid", out var v) && v.GetBoolean())
            {
                Secrets.ListenBrainzToken = t;
                Secrets.ListenBrainzUser = doc.RootElement.TryGetProperty("user_name", out var u) ? (u.GetString() ?? "") : "";
                Save();
                OnChanged?.Invoke();
                return (true, Secrets.ListenBrainzUser);
            }
            return (false, "Invalid ListenBrainz token");
        }
        catch (Exception ex) { return (false, ex.Message); }
    }

    public void OnTrackStarted(Track track)
    {
        if (track.IsRadio || track.IsPodcast) { _activeTrack = null; return; }
        _activeTrack = track;
        _startedUnix = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
        _sentNowPlaying = false;
        _clock.Reset(track.DurationMs, Environment.TickCount64);
    }

    public void OnProgress(long positionMs, bool playing, long durationMs)
    {
        if (!AppSettings.Current.ScrobbleEnabled || _activeTrack == null) return;
        _clock.LearnDuration(durationMs);
        if (playing && !_sentNowPlaying)
        {
            _sentNowPlaying = true;
            var tr = _activeTrack;
            _ = SendNowPlayingAsync(tr);
        }
        if (_clock.Update(positionMs, playing, Environment.TickCount64))
        {
            var tr = _activeTrack;
            var ts = _startedUnix;
            _ = ScrobbleAsync(tr, ts);
        }
    }

    public void OnStopped() => _activeTrack = null;

    private async Task SendNowPlayingAsync(Track track)
    {
        if (ListenBrainzConnected)
            _ = PostListenBrainzAsync("playing_now", track, 0);
        if (LastfmConnected)
            _ = PostLastfmAsync("track.updateNowPlaying", track, 0);
    }

    public async Task ScrobbleAsync(Track track, long startedAtUnix)
    {
        if (!AppSettings.Current.ScrobbleEnabled || track.IsRadio || track.IsPodcast) return;

        if (ListenBrainzConnected)
        {
            while (_lbRetry.Count > 0)
            {
                var q = _lbRetry.Peek();
                if (!await PostListenBrainzAsync("single", q.Track, q.Unix)) break;
                _lbRetry.Dequeue();
            }
            if (!await PostListenBrainzAsync("single", track, startedAtUnix) && _lbRetry.Count < 32)
                _lbRetry.Enqueue((track, startedAtUnix));
        }

        if (LastfmConnected)
        {
            while (_lfmRetry.Count > 0)
            {
                var q = _lfmRetry.Peek();
                if (!await PostLastfmAsync("track.scrobble", q.Track, q.Unix)) break;
                _lfmRetry.Dequeue();
            }
            if (!await PostLastfmAsync("track.scrobble", track, startedAtUnix) && _lfmRetry.Count < 32)
                _lfmRetry.Enqueue((track, startedAtUnix));
        }
    }

    private async Task<bool> PostListenBrainzAsync(string listenType, Track track, long ts)
    {
        try
        {
            object listenObj = ts > 0
                ? new { listened_at = ts, track_metadata = new { artist_name = track.ArtistLine, track_name = track.Name, release_name = track.Album.Name } }
                : new { track_metadata = new { artist_name = track.ArtistLine, track_name = track.Name, release_name = track.Album.Name } };
            var payload = new { listen_type = listenType, payload = new[] { listenObj } };
            using var req = new HttpRequestMessage(HttpMethod.Post, "https://api.listenbrainz.org/1/submit-listens")
            {
                Content = new StringContent(JsonSerializer.Serialize(payload), Encoding.UTF8, "application/json")
            };
            req.Headers.Add("Authorization", $"Token {Secrets.ListenBrainzToken}");
            var resp = await HttpHelper.Client.SendAsync(req);
            return resp.IsSuccessStatusCode;
        }
        catch { return false; }
    }

    private async Task<bool> PostLastfmAsync(string method, Track track, long ts)
    {
        try
        {
            var artist = track.Artists.FirstOrDefault()?.Name ?? track.ArtistLine;
            var p = new SortedDictionary<string, string>(StringComparer.Ordinal)
            {
                ["api_key"] = Secrets.LastfmApiKey,
                ["artist"] = artist,
                ["method"] = method,
                ["sk"] = Secrets.LastfmSessionKey,
                ["track"] = track.Name
            };
            if (!string.IsNullOrWhiteSpace(track.Album.Name)) p["album"] = track.Album.Name;
            if (ts > 0) p["timestamp"] = ts.ToString();
            p["api_sig"] = SignLastfm(p, Secrets.LastfmSecret);
            p["format"] = "json";

            using var content = new FormUrlEncodedContent(p);
            var resp = await HttpHelper.Client.PostAsync(LastfmApi, content);
            return resp.IsSuccessStatusCode;
        }
        catch { return false; }
    }

    public static string SignLastfm(SortedDictionary<string, string> p, string secret)
    {
        var sb = new StringBuilder();
        foreach (var kv in p)
        {
            if (kv.Key is "format" or "callback") continue;
            sb.Append(kv.Key).Append(kv.Value);
        }
        sb.Append(secret);
        return Convert.ToHexString(MD5.HashData(Encoding.UTF8.GetBytes(sb.ToString()))).ToLowerInvariant();
    }
}
