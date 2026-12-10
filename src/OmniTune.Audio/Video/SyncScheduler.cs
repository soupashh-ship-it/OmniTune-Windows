using System;
using System.Collections.Generic;

namespace OmniTune.Audio.Video;

public readonly record struct FrameTime(double VideoSec, double Rate, bool Audible);
public readonly record struct SchedulerStats(long Dropped, long Resyncs, long CatchUps);
public readonly record struct SyncPick(int ShowIndex, int ConsumeCount, long CatchUpUs, bool NeedResync, long ResyncTargetUs);

/// <summary>
/// Video mode's A/V scheduler: decides which decoded frame is displayed for the current audio clock,
/// which stale frames are dropped, when the decoder should skip ahead, and when a seek resync is required.
/// </summary>
public sealed class SyncScheduler
{
    public const long ToleranceUs = 8_000;
    public const long JumpUs = 400_000;
    public const long CatchUpUs = 250_000;
    public const long CatchUpLeadUs = 100_000;
    public const long FarBehindUs = 5_000_000;
    public const long AheadUs = 3_000_000;
    public const double ResyncCooldownMs = 2000;
    public const long SeekLeadUs = 150_000;

    private const long NonePts = long.MinValue;

    private long _shownPtsUs = NonePts;
    private long _shownDurUs;
    private bool _awaitFirst = true;
    private long _targetUs;
    private bool _haveClock;
    private long _lastClockUs;
    private double _lastRate;
    private double _lastNowMs;
    private double _lastResyncMs = -1e18;
    private double _seekLatencyMs;

    private long _shown;
    private long _dropped;
    private long _resyncs;
    private long _catchUps;
    private long _lastErrorUs;

    public SchedulerStats Stats => new(_dropped, _resyncs, _catchUps);
    public long ShownCount => _shown;
    public long LastErrorUs => _lastErrorUs;
    public long ShownPtsUs => _shownPtsUs;
    public bool HasShown => _shownPtsUs != NonePts;
    public bool WaitingForFirst => _awaitFirst;

    public void Reset()
    {
        _shownPtsUs = NonePts;
        _shownDurUs = 0;
        _awaitFirst = true;
        _targetUs = 0;
        _haveClock = false;
        _lastClockUs = 0;
        _lastRate = 0;
        _lastNowMs = 0;
        _lastResyncMs = -1e18;
        _seekLatencyMs = 0;
        _shown = 0;
        _dropped = 0;
        _resyncs = 0;
        _catchUps = 0;
        _lastErrorUs = 0;
    }

    public void Restart(long targetUs, long qpcNowMs = 0)
    {
        _awaitFirst = true;
        _targetUs = Math.Max(0L, targetUs);
        _haveClock = false;
        _lastNowMs = qpcNowMs;
    }

    public SyncPick Pick(IReadOnlyList<(long PtsUs, long DurUs)> queued, FrameTime ft, long qpcNowMs, double avgSeekLatencyMs) =>
        Pick(queued, ft, qpcNowMs, avgSeekLatencyMs, decoderEnded: false);

    public SyncPick Pick(
        IReadOnlyList<(long PtsUs, long DurUs)> queued,
        FrameTime ft,
        long qpcNowMs,
        double avgSeekLatencyMs,
        bool decoderEnded)
    {
        int n = queued.Count;
        long clockUs = (long)Math.Max(0.0, ft.VideoSec * 1_000_000.0);
        double rate = ft.Audible ? ft.Rate : 0.0;
        _seekLatencyMs = avgSeekLatencyMs;

        if (_haveClock)
        {
            double elapsedUs = Math.Max(0.0, qpcNowMs - _lastNowMs) * 1000.0;
            double lo = _lastClockUs + elapsedUs * Math.Min(rate, _lastRate);
            double hi = _lastClockUs + elapsedUs * Math.Max(rate, _lastRate);
            double c = clockUs;
            _lastClockUs = clockUs;
            _lastRate = rate;
            _lastNowMs = qpcNowMs;
            if (c < lo - JumpUs || c > hi + JumpUs)
                return ResyncTo(clockUs, rate, qpcNowMs, n);
        }
        else
        {
            _haveClock = true;
            _lastClockUs = clockUs;
            _lastRate = rate;
            _lastNowMs = qpcNowMs;
        }

        bool cooled = (qpcNowMs - _lastResyncMs) >= ResyncCooldownMs;
        double scale = Math.Max(1.0, rate);
        long newest = n > 0
            ? queued[n - 1].PtsUs
            : (_shownPtsUs != NonePts && !_awaitFirst ? _shownPtsUs : _targetUs);
        long behind = decoderEnded ? 0L : clockUs - newest;
        bool farBehind = cooled && (n > 0 || (!_awaitFirst && _shownPtsUs != NonePts)) &&
                         behind > (long)(FarBehindUs * scale);
        long catchUp = behind > (long)(CatchUpUs * scale)
            ? clockUs + (long)(CatchUpLeadUs * scale)
            : -1L;

        if (_awaitFirst)
        {
            int first = 0;
            while (first < n && queued[first].PtsUs + Math.Max(queued[first].DurUs, 1L) <= _targetUs)
                first++;

            if (first < n)
            {
                int i = first;
                while (i + 1 < n && queued[i + 1].PtsUs <= clockUs + ToleranceUs)
                    i++;

                _dropped += i - first;
                _awaitFirst = false;
                if (catchUp >= 0) _catchUps++;
                return ShowFrame(queued, i, clockUs, catchUp);
            }

            if (catchUp >= 0) _catchUps++;
            return new SyncPick(-1, first, catchUp, false, 0);
        }

        if (farBehind)
            return ResyncTo(clockUs, rate, qpcNowMs, n);

        int due = -1;
        for (int i = 0; i < n && queued[i].PtsUs <= clockUs + ToleranceUs; i++)
            due = i;

        if (due >= 0)
        {
            _dropped += due;
            if (catchUp >= 0) _catchUps++;
            return ShowFrame(queued, due, clockUs, catchUp);
        }

        if (n > 0 && cooled && queued[0].PtsUs - clockUs > AheadUs)
            return ResyncTo(clockUs, rate, qpcNowMs, n);

        if (catchUp >= 0) _catchUps++;
        return new SyncPick(-1, 0, catchUp, false, 0);
    }

    private SyncPick ShowFrame(IReadOnlyList<(long PtsUs, long DurUs)> queued, int index, long clockUs, long catchUpUs)
    {
        var frame = queued[index];
        _shownPtsUs = frame.PtsUs;
        _shownDurUs = frame.DurUs;
        _shown++;
        _lastErrorUs = frame.PtsUs - clockUs;
        return new SyncPick(index, index + 1, catchUpUs, false, 0);
    }

    private SyncPick ResyncTo(long clockUs, double rate, long qpcNowMs, int queuedCount)
    {
        _lastResyncMs = qpcNowMs;
        _resyncs++;
        double leadUs = Math.Clamp(_seekLatencyMs * 1000.0 * 1.2, SeekLeadUs, 3_000_000.0);
        long resyncUs = Math.Max(0L, clockUs + (long)(leadUs * Math.Clamp(rate, 0.0, 3.0)));
        _awaitFirst = true;
        _targetUs = resyncUs;
        return new SyncPick(-1, queuedCount, -1, true, resyncUs);
    }
}
