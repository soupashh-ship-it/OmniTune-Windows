using System;
using System.Collections.Generic;
using System.Runtime.Versioning;
using OmniTune.Core;

namespace OmniTune.Audio.Video;

/// <summary>
/// UI-thread coordinator owning <see cref="VideoDecoder"/> and <see cref="SyncScheduler"/>.
/// Polls frames cleanly aligned to the audio clock (or <see cref="TimeMap"/> for Official Videos),
/// performs catch-up frame drops and cooldown-gated resyncs, and exposes frame bitmaps only on new frames.
/// </summary>
[SupportedOSPlatform("windows")]
public sealed class VideoPlayer : IDisposable
{
    private readonly VideoDecoder _decoder = new();
    private readonly SyncScheduler _scheduler = new();
    private readonly List<(long PtsUs, long DurUs)> _queuePeek = new(VideoDecoder.SlotCount);

    private double _avgSeekLatencyMs = 180.0;
    private long _activeSeekSerial;
    private long _seekIssuedMs;

    public VideoDecoderState State => _decoder.State;
    public int Width => _decoder.Width;
    public int Height => _decoder.Height;
    public bool Expired => _decoder.Expired;
    public bool HasImage => _scheduler.HasShown;
    public SchedulerStats Stats => _scheduler.Stats;
    public string ErrorMessage => _decoder.ErrorMessage;

    public void Open(ProgressiveBuffer buffer, long startUs = 0, bool ownsBuffer = true)
    {
        _scheduler.Reset();
        if (startUs > 0) _scheduler.Restart(startUs, NowQpcMs());
        _activeSeekSerial = 0;
        _decoder.Open(buffer, startUs, ownsBuffer);
    }

    public void OpenLocalFile(string path, long startUs = 0)
    {
        var pb = ProgressiveBuffer.FromLocalFile(path);
        Open(pb, startUs, ownsBuffer: true);
    }

    public void Seek(long targetUs, long qpcNowMs = 0)
    {
        if (qpcNowMs <= 0) qpcNowMs = NowQpcMs();
        _scheduler.Restart(targetUs, qpcNowMs);
        _seekIssuedMs = qpcNowMs;
        _activeSeekSerial = _decoder.Seek(targetUs);
    }

    public void PollFrame(
        double audioSec,
        double audioRate,
        bool audible,
        long qpcNowMs,
        TimeMap? officialMap,
        double durationSec,
        out VideoFrameData? frameToDraw,
        out bool shownByTimeMap,
        out double videoTargetSec)
    {
        frameToDraw = null;
        shownByTimeMap = true;
        videoTargetSec = audioSec;

        if (qpcNowMs <= 0) qpcNowMs = NowQpcMs();

        if (officialMap != null)
        {
            var mapped = officialMap.Evaluate(audioSec, durationSec);
            shownByTimeMap = mapped.Shown;
            videoTargetSec = mapped.VideoSec;
            audioRate *= mapped.Rate;
        }

        if (_activeSeekSerial > 0 && _decoder.CompletedSeekSerial >= _activeSeekSerial)
        {
            double elapsed = Math.Clamp(qpcNowMs - _seekIssuedMs, 20.0, 2000.0);
            _avgSeekLatencyMs = _avgSeekLatencyMs * 0.65 + elapsed * 0.35;
            _activeSeekSerial = 0;
        }

        _decoder.PeekQueue(_queuePeek);
        bool ended = _decoder.State == VideoDecoderState.EndOfStream;
        var ft = new FrameTime(videoTargetSec, audioRate, audible);
        var pick = _scheduler.Pick(_queuePeek, ft, qpcNowMs, _avgSeekLatencyMs, ended);

        if (pick.NeedResync)
        {
            Seek(pick.ResyncTargetUs, qpcNowMs);
            return;
        }

        if (pick.CatchUpUs > 0)
            _decoder.SkipUntil(pick.CatchUpUs);

        if (pick.ShowIndex >= 0 || pick.ConsumeCount > 0)
            frameToDraw = _decoder.TakeFrame(pick.ShowIndex, pick.ConsumeCount);
    }

    public static long NowQpcMs() =>
        System.Diagnostics.Stopwatch.GetTimestamp() * 1000L / Math.Max(1L, System.Diagnostics.Stopwatch.Frequency);

    public void Dispose() => _decoder.Dispose();
}
