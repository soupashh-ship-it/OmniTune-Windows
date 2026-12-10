using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Threading;
using System.Threading.Tasks;
using System.Windows;
using OmniTune.Audio;
using OmniTune.Audio.Video;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Core.Storage;
using OmniTune.Services.YouTube;

namespace OmniTune.App.Services;

public enum VideoPhase
{
    Off,
    OffForSong,
    Offline,
    Loading,
    Aligning,
    Ready,
    NoMatch,
    Unavailable
}

public sealed class VideoModeController : IDisposable
{
    private readonly AppController _app;
    private readonly object _sync = new();
    private readonly Lazy<(bool HasVp9, bool HasAv1)> _optDecoders = new(VideoDecoder.DetectOptionalDecoders);

    private CancellationTokenSource? _resolveCts;
    private VideoPlayer? _player;
    private ProgressiveBuffer? _activeBuffer;
    private TimeMap? _activeTimeMap;
    private string _activeStreamUrl = "";
    private double _activeDurationSec;
    private string _activeTrackKey = "";
    private string _activeVideoId = "";
    private string _statusNote = "";
    private VideoPhase _phase = VideoPhase.Off;
    private List<OfficialVideoCandidate> _candidates = [];
    private readonly HashSet<object> _visibleViews = [];
    private long _lastClockTag;
    private bool _isOn;
    private int _renewAttempts;

    public bool IsOn => _isOn;
    public VideoPhase Phase => _phase;
    public string StatusNote => _statusNote;
    public string ActiveVideoId => _activeVideoId;
    public IReadOnlyList<OfficialVideoCandidate> LastCandidates => _candidates;
    public bool HasVisibleView => _visibleViews.Count > 0;
    public bool HasActivePicture => _player != null && _player.HasImage;

    public bool IsOffered
    {
        get
        {
            var cur = _app.Player.CurrentTrack;
            return cur != null && !cur.IsRadio && !cur.IsPodcast;
        }
    }

    public bool IsEnabled
    {
        get
        {
            var cur = _app.Player.CurrentTrack;
            if (cur == null || cur.IsRadio || cur.IsPodcast) return false;
            return !string.IsNullOrEmpty(cur.VideoId) || !string.IsNullOrEmpty(_app.Player.CurrentMatch?.VideoId)
                || !string.IsNullOrEmpty(cur.Name);
        }
    }

    public event Action? OnStateChanged;
    public event Action? OnOpenPopupRequested;
    public event Action? OnClosePopupRequested;
    public event Action? OnEnsureNowPlayingRequested;

    public VideoModeController(AppController app)
    {
        _app = app;
        var s = AppSettings.Current;
        _isOn = s.RememberVideoMode && s.VideoMode;
        _app.Player.OnTrackChanged += _ => OnTrackChanged();
        _app.Player.OnChanged += OnPlaybackChanged;
    }

    public void RegisterView(object view)
    {
        bool becameVisible = false;
        lock (_sync)
        {
            becameVisible = _visibleViews.Add(view) && _visibleViews.Count == 1;
        }
        if (becameVisible)
            Application.Current?.Dispatcher.BeginInvoke(() => EnsurePlayerCreatedIfReady());
    }

    public void UnregisterView(object view)
    {
        bool becameEmpty = false;
        lock (_sync)
        {
            _visibleViews.Remove(view);
            becameEmpty = _visibleViews.Count == 0;
        }
        if (becameEmpty)
        {
            DestroyPlayerOnly();
        }
    }

    public void SetOn(bool on, bool openUiIfNeeded = true)
    {
        if (_isOn == on)
        {
            if (on && openUiIfNeeded && !HasVisibleView)
                OnEnsureNowPlayingRequested?.Invoke();
            return;
        }
        _isOn = on;
        AppSettings.Current.VideoMode = on;
        AppSettings.Current.MarkDirty();

        if (on)
        {
            Sync();
            if (openUiIfNeeded && !HasVisibleView)
                OnEnsureNowPlayingRequested?.Invoke();
        }
        else
        {
            StopAll();
            OnClosePopupRequested?.Invoke();
        }
        OnStateChanged?.Invoke();
    }

    public void Toggle() => SetOn(!_isOn, openUiIfNeeded: true);

    public void OnSettingsChanged(bool syncNow = true)
    {
        if (syncNow && _isOn)
            Sync();
        OnStateChanged?.Invoke();
    }

    public void PersistExitState()
    {
        AppSettings.Current.VideoMode = _isOn;
        AppSettings.Current.MarkDirty();
    }

    private void OnTrackChanged()
    {
        _lastClockTag = 0;
        _renewAttempts = 0;
        if (_isOn) Sync();
        else OnStateChanged?.Invoke();
    }

    private void OnPlaybackChanged()
    {
        var clk = _app.Engine.GetClock();
        if (clk.Tag > 0 && _app.Player.Status == PlaybackStatus.Playing && clk.Tag != _lastClockTag)
        {
            _lastClockTag = clk.Tag;
            if (_isOn && _phase == VideoPhase.Ready && _player == null && HasVisibleView)
                Application.Current?.Dispatcher.BeginInvoke(() => EnsurePlayerCreatedIfReady());
        }
        OnStateChanged?.Invoke();
    }

    public void Sync()
    {
        if (!_isOn || !IsOffered)
        {
            StopAll();
            OnStateChanged?.Invoke();
            return;
        }

        _resolveCts?.Cancel();
        _resolveCts = new CancellationTokenSource();
        var ct = _resolveCts.Token;

        var track = _app.Player.CurrentTrack;
        if (track == null)
        {
            StopAll();
            return;
        }

        string trackKey = string.IsNullOrEmpty(track.Id) ? $"{track.ArtistLine}|{track.Name}" : track.Id;
        string audioVid = !string.IsNullOrEmpty(_app.Player.CurrentMatch?.VideoId)
            ? _app.Player.CurrentMatch!.VideoId
            : track.VideoId;

        DestroyPlayerOnly();
        _activeTrackKey = trackKey;
        _activeVideoId = audioVid;
        _activeTimeMap = null;
        _activeStreamUrl = "";
        _candidates = [];

        if (!string.IsNullOrEmpty(track.LocalPath) && File.Exists(track.LocalPath))
        {
            // Local file only: resolve video on YouTube if network available
        }

        var entry = OfficialVideoCache.Instance.Get(trackKey, audioVid);
        if (entry is { M: true, HasMatch: false })
        {
            SetPhase(VideoPhase.OffForSong, "VIDEO OFF FOR THIS SONG");
            return;
        }

        SetPhase(VideoPhase.Loading, "LOADING VIDEO...");
        _ = Task.Run(() => ResolveVideoPipelineAsync(track, trackKey, audioVid, ct), ct);
    }

    private async Task ResolveVideoPipelineAsync(Track track, string trackKey, string audioVid, CancellationToken ct)
    {
        try
        {
            if (string.IsNullOrEmpty(audioVid))
            {
                var matches = await _app.YouTube.SearchMatchesAsync(track, ct);
                if (ct.IsCancellationRequested) return;
                audioVid = matches.FirstOrDefault()?.VideoId ?? "";
            }
            if (string.IsNullOrEmpty(audioVid))
            {
                SetPhase(VideoPhase.Unavailable, "NO VIDEO AVAILABLE");
                return;
            }

            string targetVideoId = audioVid;
            TimeMap? timeMap = null;
            bool needOfficial = false;
            var cachedOv = OfficialVideoCache.Instance.Get(trackKey, audioVid);

            if (AppSettings.Current.VideoOfficial && cachedOv != null)
            {
                if (cachedOv.M && !cachedOv.HasMatch)
                {
                    SetPhase(VideoPhase.OffForSong, "VIDEO OFF FOR THIS SONG");
                    return;
                }
                if (cachedOv.HasMatch)
                {
                    targetVideoId = cachedOv.V;
                    timeMap = ToTimeMap(cachedOv.Seg);
                }
            }
            else if (AppSettings.Current.VideoOfficial)
            {
                // Probe direct upload first; switch to OfficialVideo if looksStatic
                var (vp9, av1) = _optDecoders.Value;
                var directStream = await _app.YouTube.GetVideoPictureStreamAsync(audioVid, AppSettings.Current.VideoQuality, vp9, av1, bypassCache: false, ct);
                if (ct.IsCancellationRequested) return;

                if (directStream == null || directStream.IsStatic)
                    needOfficial = true;
                else
                    await StartResolvedStreamAsync(track, trackKey, directStream, null, ct);

                if (!needOfficial && directStream != null) return;
            }

            if (AppSettings.Current.VideoOfficial && needOfficial)
            {
                var aligned = await TryResolveAndAlignOfficialAsync(track, trackKey, audioVid, ct);
                if (ct.IsCancellationRequested) return;
                if (aligned != null && aligned.HasMatch)
                {
                    targetVideoId = aligned.V;
                    timeMap = ToTimeMap(aligned.Seg);
                }
                else
                {
                    SetPhase(VideoPhase.NoMatch, "NO OFFICIAL VIDEO MATCH FOR THIS RECORDING");
                    return;
                }
            }

            var (hasVp9, hasAv1) = _optDecoders.Value;
            var picStream = await _app.YouTube.GetVideoPictureStreamAsync(targetVideoId, AppSettings.Current.VideoQuality, hasVp9, hasAv1, bypassCache: false, ct);
            if (ct.IsCancellationRequested) return;
            if (picStream == null)
            {
                if (targetVideoId == audioVid && AppSettings.Current.VideoOfficial)
                {
                    var aligned = await TryResolveAndAlignOfficialAsync(track, trackKey, audioVid, ct);
                    if (ct.IsCancellationRequested) return;
                    if (aligned is { HasMatch: true })
                    {
                        picStream = await _app.YouTube.GetVideoPictureStreamAsync(aligned.V, AppSettings.Current.VideoQuality, hasVp9, hasAv1, bypassCache: false, ct);
                        timeMap = ToTimeMap(aligned.Seg);
                    }
                }
                if (picStream == null)
                {
                    SetPhase(VideoPhase.Unavailable, "NO VIDEO AVAILABLE");
                    return;
                }
            }

            await StartResolvedStreamAsync(track, trackKey, picStream, timeMap, ct);
        }
        catch (OperationCanceledException) { }
        catch (Exception ex)
        {
            AppLogger.Warn("VideoMode", $"Resolve failed: {ex.Message}");
            SetPhase(VideoPhase.Unavailable, "NO VIDEO AVAILABLE");
        }
    }

    private async Task<OfficialVideoEntry?> TryResolveAndAlignOfficialAsync(Track track, string trackKey, string audioVid, CancellationToken ct)
    {
        SetPhase(VideoPhase.Aligning, "ALIGNING OFFICIAL VIDEO...");
        var existing = OfficialVideoCache.Instance.GetRaw(trackKey);
        var rejected = existing?.Rej ?? [];
        var cands = await _app.YtMusic.SearchOfficialVideosAsync(track, ct);
        if (ct.IsCancellationRequested) return null;

        _candidates = cands;
        var filtered = cands.Where(c => c.VideoId != audioVid && !rejected.Contains(c.VideoId)).Take(3).ToList();
        if (filtered.Count == 0)
        {
            OfficialVideoCache.Instance.Put(trackKey, new OfficialVideoEntry
            {
                A = audioVid,
                V = "",
                Why = "no candidates",
                Ver = OfficialVideoCache.CurrentVersion,
                At = DateTimeOffset.UtcNow.ToUnixTimeSeconds(),
                Rej = [.. rejected]
            });
            return null;
        }

        // Decode primary song soundtrack once to 12 kHz mono PCM
        var songStream = await _app.YouTube.GetSoundtrackStreamAsync(audioVid, ct);
        if (songStream == null || ct.IsCancellationRequested) return null;
        var songTmp = Path.Combine(Path.GetTempPath(), $"ot-st-song-{Guid.NewGuid():N}.tmp");
        float[]? songPcm = await SoundtrackDecoder.DecodeStreamAsync(
            songStream.Value.Url, songStream.Value.MimeType, songTmp,
            async (url, dst, ctok) =>
            {
                await AudioEngine.DownloadStreamAsync(url, dst, null, ctok);
                return File.Exists(dst);
            }, ct);
        if (songPcm == null || ct.IsCancellationRequested) return null;

        var tried = existing?.Tried != null ? new Dictionary<string, string>(existing.Tried, StringComparer.Ordinal) : new Dictionary<string, string>(StringComparer.Ordinal);
        foreach (var cand in filtered)
        {
            ct.ThrowIfCancellationRequested();
            var mvStream = await _app.YouTube.GetSoundtrackStreamAsync(cand.VideoId, ct);
            if (mvStream == null) continue;
            var mvTmp = Path.Combine(Path.GetTempPath(), $"ot-st-mv-{Guid.NewGuid():N}.tmp");
            var mvPcm = await SoundtrackDecoder.DecodeStreamAsync(
                mvStream.Value.Url, mvStream.Value.MimeType, mvTmp,
                async (url, dst, ctok) =>
                {
                    await AudioEngine.DownloadStreamAsync(url, dst, null, ctok);
                    return File.Exists(dst);
                }, ct);
            if (mvPcm == null || ct.IsCancellationRequested) continue;

            var aligned = AudioAlign.AlignAudio(songPcm, mvPcm, maxLagSec: 300, ct);
            tried[cand.VideoId] = aligned.Verdict;
            if (aligned.Accepted)
            {
                var entry = new OfficialVideoEntry
                {
                    A = audioVid,
                    V = cand.VideoId,
                    T = cand.Title,
                    C = cand.Channel,
                    Th = cand.ThumbnailUrl,
                    D = cand.DurationSec,
                    S = aligned.Score,
                    Cov = aligned.Coverage,
                    Why = aligned.Verdict,
                    M = false,
                    Ver = OfficialVideoCache.CurrentVersion,
                    At = DateTimeOffset.UtcNow.ToUnixTimeSeconds(),
                    Seg = aligned.Segments.Select(s => new OfficialVideoSegment(s.AudioStart, s.AudioEnd, s.VideoStart, s.Slope, s.Score)).ToList(),
                    Rej = [.. rejected],
                    Tried = tried
                };
                OfficialVideoCache.Instance.Put(trackKey, entry);
                return entry;
            }
        }

        OfficialVideoCache.Instance.Put(trackKey, new OfficialVideoEntry
        {
            A = audioVid,
            V = "",
            Why = "no alignment",
            Ver = OfficialVideoCache.CurrentVersion,
            At = DateTimeOffset.UtcNow.ToUnixTimeSeconds(),
            Rej = [.. rejected],
            Tried = tried
        });
        return null;
    }

    public async Task<bool> SelectManualCandidateAsync(OfficialVideoCandidate cand)
    {
        var track = _app.Player.CurrentTrack;
        if (track == null) return false;
        string trackKey = string.IsNullOrEmpty(track.Id) ? $"{track.ArtistLine}|{track.Name}" : track.Id;
        string audioVid = !string.IsNullOrEmpty(_app.Player.CurrentMatch?.VideoId) ? _app.Player.CurrentMatch!.VideoId : track.VideoId;

        SetPhase(VideoPhase.Aligning, "ALIGNING OFFICIAL VIDEO...");
        try
        {
            var songStream = !string.IsNullOrEmpty(audioVid) ? await _app.YouTube.GetSoundtrackStreamAsync(audioVid, default) : null;
            var mvStream = await _app.YouTube.GetSoundtrackStreamAsync(cand.VideoId, default);
            List<OfficialVideoSegment> segs = [];
            double score = 0, cov = 1;
            string why = "manual";

            if (songStream != null && mvStream != null)
            {
                var sTmp = Path.Combine(Path.GetTempPath(), $"ot-ms-{Guid.NewGuid():N}.tmp");
                var mTmp = Path.Combine(Path.GetTempPath(), $"ot-mm-{Guid.NewGuid():N}.tmp");
                var sp = await SoundtrackDecoder.DecodeStreamAsync(songStream.Value.Url, songStream.Value.MimeType, sTmp, async (u, d, c) => { await AudioEngine.DownloadStreamAsync(u, d, null, c); return File.Exists(d); });
                var mp = await SoundtrackDecoder.DecodeStreamAsync(mvStream.Value.Url, mvStream.Value.MimeType, mTmp, async (u, d, c) => { await AudioEngine.DownloadStreamAsync(u, d, null, c); return File.Exists(d); });
                if (sp != null && mp != null)
                {
                    var res = AudioAlign.AlignAudio(sp, mp, 300, default);
                    if (res.Accepted && res.Segments.Count > 0)
                    {
                        score = res.Score;
                        cov = res.Coverage;
                        why = res.Verdict;
                        segs = res.Segments.Select(s => new OfficialVideoSegment(s.AudioStart, s.AudioEnd, s.VideoStart, s.Slope, s.Score)).ToList();
                    }
                }
            }

            OfficialVideoCache.Instance.SetManual(trackKey, audioVid, cand, segs, score, cov);
            AppSettings.Current.VideoOfficial = true;
            AppSettings.Current.MarkDirty();
            Sync();
            return true;
        }
        catch { Sync(); return false; }
    }

    public async Task<List<OfficialVideoCandidate>> LoadCandidatesAsync(CancellationToken ct = default)
    {
        var track = _app.Player.CurrentTrack;
        if (track == null) return [];
        if (_candidates.Count > 0) return _candidates;
        _candidates = await _app.YtMusic.SearchOfficialVideosAsync(track, ct);
        return _candidates;
    }

    public void RejectCurrentVideo()
    {
        var track = _app.Player.CurrentTrack;
        if (track == null || string.IsNullOrEmpty(_activeVideoId)) return;
        string trackKey = string.IsNullOrEmpty(track.Id) ? $"{track.ArtistLine}|{track.Name}" : track.Id;
        OfficialVideoCache.Instance.Reject(trackKey, _activeVideoId);
        Sync();
    }

    public void TurnOffVideoForCurrentTrack()
    {
        var track = _app.Player.CurrentTrack;
        if (track == null) return;
        string trackKey = string.IsNullOrEmpty(track.Id) ? $"{track.ArtistLine}|{track.Name}" : track.Id;
        string audioVid = !string.IsNullOrEmpty(_app.Player.CurrentMatch?.VideoId) ? _app.Player.CurrentMatch!.VideoId : track.VideoId;
        OfficialVideoCache.Instance.SetManualNone(trackKey, audioVid);
        Sync();
    }

    private Task StartResolvedStreamAsync(Track track, string trackKey, VideoPictureStream stream, TimeMap? timeMap, CancellationToken ct)
    {
        if (ct.IsCancellationRequested || trackKey != _activeTrackKey) return Task.CompletedTask;
        _activeStreamUrl = stream.Url;
        _activeVideoId = stream.VideoId;
        _activeTimeMap = timeMap;
        _activeDurationSec = Math.Max(1.0, (track.DurationMs > 0 ? track.DurationMs : stream.DurationSec * 1000) / 1000.0);

        Application.Current?.Dispatcher.InvokeAsync(() =>
        {
            if (ct.IsCancellationRequested || !_isOn) return;
            _activeBuffer?.Dispose();
            _activeBuffer = new ProgressiveBuffer(stream.Url, stream.MimeType, stream.ContentLength);
            SetPhase(VideoPhase.Ready, "");
            EnsurePlayerCreatedIfReady();
        });
        return Task.CompletedTask;
    }

    private void EnsurePlayerCreatedIfReady()
    {
        if (!_isOn || !IsOffered || _phase != VideoPhase.Ready || !HasVisibleView) return;
        if (_player != null) return;
        if (_activeBuffer == null) return;

        var clk = _app.Engine.GetClock();
        long startUs = (long)Math.Max(0, clk.AtMsNow() * 1000.0);
        if (_activeTimeMap != null)
            startUs = (long)Math.Max(0, _activeTimeMap.Evaluate(startUs / 1_000_000.0, _activeDurationSec).VideoSec * 1_000_000.0);

        _player = new VideoPlayer();
        _player.Open(_activeBuffer, startUs, ownsBuffer: false);
    }

    public bool PollFrame(out VideoFrameData? frameToDraw, out double opacity)
    {
        frameToDraw = null;
        opacity = _phase == VideoPhase.Ready ? 1.0 : 0.0;

        if (!_isOn || !IsOffered || _phase != VideoPhase.Ready) return false;
        if (_player == null)
        {
            EnsurePlayerCreatedIfReady();
            return false;
        }

        if (_player.Expired && _renewAttempts < 2)
        {
            _renewAttempts++;
            _app.YouTube.RenewVideoSession();
            Sync();
            return false;
        }

        var clk = _app.Engine.GetClock();
        long qpcNow = VideoPlayer.NowQpcMs();
        double audioSec = Math.Max(0, clk.AtMs(qpcNow) / 1000.0);
        bool audible = _app.Player.Status == PlaybackStatus.Playing;
        double rate = audible ? clk.Rate : 0.0;

        _player.PollFrame(audioSec, rate, audible, qpcNow, _activeTimeMap, _activeDurationSec,
            out frameToDraw, out bool shown, out _);

        opacity = (_player.HasImage && shown) ? 1.0 : 0.0;
        return frameToDraw != null || !_player.HasImage;
    }

    private static TimeMap? ToTimeMap(IReadOnlyList<OfficialVideoSegment>? segs)
    {
        if (segs == null || segs.Count == 0) return null;
        return new TimeMap(segs.Select(s => new TimeSegment(s.AudioStart, s.AudioEnd, s.VideoStart, s.Slope, s.Score)).ToList());
    }

    private void DestroyPlayerOnly()
    {
        try { _player?.Dispose(); } catch { }
        _player = null;
    }

    private void StopAll()
    {
        _resolveCts?.Cancel();
        DestroyPlayerOnly();
        try { _activeBuffer?.Dispose(); } catch { }
        _activeBuffer = null;
        _activeTimeMap = null;
        _activeStreamUrl = "";
        _activeVideoId = "";
        _activeTrackKey = "";
        _phase = _isOn ? VideoPhase.OffForSong : VideoPhase.Off;
        _statusNote = "";
    }

    private void SetPhase(VideoPhase phase, string note)
    {
        _phase = phase;
        _statusNote = note;
        Application.Current?.Dispatcher.BeginInvoke(() => OnStateChanged?.Invoke());
    }

    public void OpenPopup() => OnOpenPopupRequested?.Invoke();

    public void Dispose()
    {
        StopAll();
        _resolveCts?.Dispose();
    }
}
