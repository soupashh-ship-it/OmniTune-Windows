using System;
using System.Collections.Generic;
using System.Linq;

namespace OmniTune.Audio.Dsp;

/// <summary>
/// 4th-order Linkwitz-Riley (24 dB/oct, cascaded 2nd-order Butterworth) crossover at 160 Hz.
/// Low-pass and high-pass sums flat to 0 dB across the crossover frequency.
/// </summary>
public sealed class LinkwitzRileyCrossover
{
    private readonly BiquadFilter _lp1 = new();
    private readonly BiquadFilter _lp2 = new();
    private readonly BiquadFilter _hp1 = new();
    private readonly BiquadFilter _hp2 = new();

    public void Configure(int sampleRate, double freqHz = 160.0)
    {
        const double q = 0.7071067811865475;
        double sr = Math.Max(8000, sampleRate);
        _lp1.SetLowPass(sr, freqHz, q);
        _lp2.SetLowPass(sr, freqHz, q);
        _hp1.SetHighPass(sr, freqHz, q);
        _hp2.SetHighPass(sr, freqHz, q);
    }

    public void Reset()
    {
        _lp1.Reset();
        _lp2.Reset();
        _hp1.Reset();
        _hp2.Reset();
    }

    public void SplitStereo(float inL, float inR, out float loL, out float loR, out float hiL, out float hiR)
    {
        Span<float> lo = [inL, inR];
        _lp1.ProcessStereo(lo);
        _lp2.ProcessStereo(lo);
        loL = lo[0];
        loR = lo[1];

        Span<float> hi = [inL, inR];
        _hp1.ProcessStereo(hi);
        _hp2.ProcessStereo(hi);
        hiL = hi[0];
        hiR = hi[1];
    }
}

public sealed class TrackMixGrid
{
    public double Bpm { get; set; }
    public double BeatPeriodSec { get; set; }
    public double FirstBeatSec { get; set; }
    public double FirstDownbeatSec { get; set; }
    public List<double> BeatTimesSec { get; set; } = [];
    public List<double> PhraseTimesSec { get; set; } = [];
    public double FadeOutStartSec { get; set; } = -1;
    public double FadeOutDurationSec { get; set; }
    public bool IsValid => Bpm > 0 && BeatTimesSec.Count >= 4;
}

public sealed record AutoMixPlan(
    double TriggerAtSec,
    double OverlapSec,
    double InEntrySec,
    double OutEndSec,
    double InitialTempoRatio,
    int OverlapBars,
    double RecoveryRatePerSec = 0.005);

/// <summary>
/// 40s tail / 50s head onset beat-grid analyzer, least-squares fitLine grid builder,
/// 8-bar phrase detector, fade-out detector, and beat-locked phrase overlap planner
/// (1:1 ShadeTube AutoMix analysis &amp; planning).
/// </summary>
public static class AutoMixAnalyzer
{
    public const int TargetRate = 11025;
    private const int Hop = 110; // ~100 Hz onset frame rate

    public static TrackMixGrid AnalyzeMono(ReadOnlySpan<float> samples, int sampleRate, double segmentOffsetSec = 0)
    {
        var grid = new TrackMixGrid();
        if (samples.Length < sampleRate * 4) return grid;

        // Resample by integer decimation into ~11025 Hz mono for fast onset analysis
        int step = Math.Max(1, (int)Math.Round((double)sampleRate / TargetRate));
        double effRate = (double)sampleRate / step;
        int monoLen = samples.Length / step;
        var mono = new float[monoLen];
        for (int i = 0; i < monoLen; i++)
            mono[i] = samples[i * step];

        int envLen = monoLen / Hop;
        if (envLen < 32) return grid;

        var rms = new double[envLen];
        var onset = new double[envLen];
        double prevLow = 0, prevMid = 0, prevHi = 0;

        // 3-band simple exponential-smoothed energy flux envelope
        double lp = 0, bp = 0;
        for (int e = 0; e < envLen; e++)
        {
            double sq = 0, eLo = 0, eMid = 0, eHi = 0;
            int off = e * Hop;
            for (int j = 0; j < Hop; j++)
            {
                double x = mono[off + j];
                sq += x * x;
                lp = lp * 0.85 + x * 0.15;
                bp = bp * 0.65 + (x - lp) * 0.35;
                double hp = x - lp - bp;
                eLo += lp * lp;
                eMid += bp * bp;
                eHi += hp * hp;
            }
            rms[e] = Math.Sqrt(sq / Hop);
            double flux = Math.Max(0, Math.Sqrt(eLo / Hop) - prevLow) * 1.3
                        + Math.Max(0, Math.Sqrt(eMid / Hop) - prevMid)
                        + Math.Max(0, Math.Sqrt(eHi / Hop) - prevHi) * 0.8;
            onset[e] = flux;
            prevLow = Math.Sqrt(eLo / Hop);
            prevMid = Math.Sqrt(eMid / Hop);
            prevHi = Math.Sqrt(eHi / Hop);
        }

        // Autocorrelation across 60..190 BPM with log-normal 120 BPM prior
        double framesPerSec = effRate / Hop;
        int minLag = Math.Max(10, (int)Math.Floor(60.0 / 190.0 * framesPerSec));
        int maxLag = Math.Min(envLen / 3, (int)Math.Ceiling(60.0 / 60.0 * framesPerSec));
        int bestLag = (int)Math.Round(0.5 * framesPerSec);
        double bestScore = -1;

        for (int lag = minLag; lag <= maxLag; lag++)
        {
            double ac = 0;
            for (int i = 0; i < envLen - lag; i++)
                ac += onset[i] * onset[i + lag];
            double candBpm = 60.0 * framesPerSec / lag;
            double z = Math.Log(candBpm / 120.0) / 0.45;
            double prior = Math.Exp(-0.5 * z * z);
            double score = ac * prior;
            if (score > bestScore) { bestScore = score; bestLag = lag; }
        }

        double rawBpm = 60.0 * framesPerSec / bestLag;
        while (rawBpm < 75.0) rawBpm *= 2.0;
        while (rawBpm > 175.0) rawBpm /= 2.0;
        double periodSec = 60.0 / rawBpm;

        // Phase search within [0, bestLag) + dynamic peak snapping -> linear regression FitLine
        int bestPhase = 0;
        double bestPhaseScore = -1;
        for (int ph = 0; ph < bestLag; ph++)
        {
            double s = 0;
            for (int t = ph; t < envLen; t += bestLag) s += onset[t];
            if (s > bestPhaseScore) { bestPhaseScore = s; bestPhase = ph; }
        }

        var idxList = new List<double>();
        var tList = new List<double>();
        int searchRad = Math.Max(1, bestLag / 6);
        int beatIdx = 0;
        for (int center = bestPhase; center < envLen; center += bestLag)
        {
            int lo = Math.Max(0, center - searchRad);
            int hi = Math.Min(envLen - 1, center + searchRad);
            int pk = center;
            double pv = onset[center];
            for (int k = lo; k <= hi; k++)
            {
                if (onset[k] > pv) { pv = onset[k]; pk = k; }
            }
            idxList.Add(beatIdx++);
            tList.Add(segmentOffsetSec + pk / framesPerSec);
        }

        var (intercept, slope) = FitLine(idxList, tList);
        if (slope > 0.25 && slope < 1.5)
        {
            periodSec = slope;
            grid.BeatPeriodSec = periodSec;
            grid.Bpm = Math.Round(60.0 / periodSec, 2);
            grid.FirstBeatSec = intercept;
        }
        else
        {
            grid.BeatPeriodSec = periodSec;
            grid.Bpm = Math.Round(rawBpm, 2);
            grid.FirstBeatSec = segmentOffsetSec + bestPhase / framesPerSec;
        }

        // Rebuild uniform beat timestamps & pick strongest downbeat phase mod 4
        double segEnd = segmentOffsetSec + envLen / framesPerSec;
        double[] phaseEnergy = new double[4];
        int kBeat = 0;
        for (double bt = grid.FirstBeatSec; bt < segEnd; bt += grid.BeatPeriodSec, kBeat++)
        {
            if (bt < segmentOffsetSec) continue;
            grid.BeatTimesSec.Add(bt);
            int f = Math.Clamp((int)Math.Round((bt - segmentOffsetSec) * framesPerSec), 0, envLen - 1);
            phaseEnergy[kBeat & 3] += onset[f] + rms[f] * 0.2;
        }

        int downMod = 0;
        for (int p = 1; p < 4; p++)
            if (phaseEnergy[p] > phaseEnergy[downMod]) downMod = p;

        grid.FirstDownbeatSec = grid.BeatTimesSec.Count > downMod ? grid.BeatTimesSec[downMod] : grid.FirstBeatSec;

        // 8-bar phrase boundaries (32 beats apart)
        for (int i = downMod; i < grid.BeatTimesSec.Count; i += 32)
            grid.PhraseTimesSec.Add(grid.BeatTimesSec[i]);

        // Fade-out detection across last 15s (sustained RMS drop below 25% of track median body RMS)
        double[] sortedRms = rms.OrderBy(v => v).ToArray();
        double bodyRms = sortedRms.Length > 0 ? sortedRms[sortedRms.Length * 3 / 5] : 0.1;
        if (bodyRms > 1e-4)
        {
            int tailCheck = Math.Max(0, envLen - (int)Math.Round(15.0 * framesPerSec));
            double thresh = bodyRms * 0.28;
            int quietRun = 0;
            for (int f = envLen - 1; f >= tailCheck; f--)
            {
                if (rms[f] < thresh) quietRun++;
                else break;
            }
            if (quietRun > (int)Math.Round(1.5 * framesPerSec))
            {
                grid.FadeOutStartSec = segmentOffsetSec + (envLen - quietRun) / framesPerSec;
                grid.FadeOutDurationSec = quietRun / framesPerSec;
            }
        }

        return grid;
    }

    private static (double Intercept, double Slope) FitLine(List<double> xs, List<double> ys)
    {
        if (xs.Count < 2) return (ys.Count > 0 ? ys[0] : 0, 0);
        double mx = 0, my = 0;
        for (int i = 0; i < xs.Count; i++) { mx += xs[i]; my += ys[i]; }
        mx /= xs.Count; my /= xs.Count;
        double num = 0, den = 0;
        for (int i = 0; i < xs.Count; i++)
        {
            double dx = xs[i] - mx;
            num += dx * (ys[i] - my);
            den += dx * dx;
        }
        double slope = den > 1e-9 ? num / den : 0;
        return (my - slope * mx, slope);
    }
}

public static class AutoMixPlanner
{
    private static readonly int[] CandidateBars = [8, 16, 4];

    public static AutoMixPlan Plan(
        TrackMixGrid? outGrid,
        double outDurationSec,
        TrackMixGrid? inGrid,
        double inDurationSec,
        int fallbackCrossfadeSec = 8)
    {
        double fbOverlap = Math.Clamp(fallbackCrossfadeSec > 0 ? fallbackCrossfadeSec : 8.0, 2.0, 24.5);
        if (outGrid is not { IsValid: true } || inGrid is not { IsValid: true } || outDurationSec < 12.0)
        {
            double fbTrigger = Math.Max(0, outDurationSec - fbOverlap);
            return new AutoMixPlan(fbTrigger, Math.Min(fbOverlap, outDurationSec * 0.45), 0, outDurationSec, 1.0, 0);
        }

        // Check +/- 8% tempo fold across {0.5x, 1x, 2x}
        double bestRatio = 1.0;
        double bestDist = double.MaxValue;
        foreach (double mult in new[] { 0.5, 1.0, 2.0 })
        {
            double ratio = (outGrid.Bpm / (inGrid.Bpm * mult));
            double d = Math.Abs(ratio - 1.0);
            if (d <= 0.08 && d < bestDist)
            {
                bestDist = d;
                bestRatio = ratio;
            }
        }

        double scaledInBeatSec = outGrid.BeatPeriodSec; // Incoming stretched/matched to outgoing beat period
        int chosenBars = 4;
        double overlapSec = fbOverlap;

        foreach (int bars in CandidateBars)
        {
            double dur = bars * 4.0 * scaledInBeatSec;
            if (dur >= 7.0 && dur <= 24.5)
            {
                chosenBars = bars;
                overlapSec = dur;
                break;
            }
        }

        // End of outgoing track aligned before sustained tail fade-out if present
        double usableOutEnd = outGrid.FadeOutStartSec > 0 && outGrid.FadeOutStartSec > outDurationSec - 22.0
            ? Math.Max(outDurationSec - 18.0, outGrid.FadeOutStartSec + 1.5)
            : outDurationSec;

        double targetStart = Math.Max(0, usableOutEnd - overlapSec);

        // Snap outgoing trigger to nearest outgoing 8-bar phrase or beat in tail window
        double snappedTrigger = targetStart;
        if (outGrid.PhraseTimesSec.Count > 0)
        {
            double bestPhrase = targetStart;
            double bestErr = 6.0;
            foreach (double pt in outGrid.PhraseTimesSec)
            {
                double rem = usableOutEnd - pt;
                if (rem >= 7.0 && rem <= 25.0 && Math.Abs(pt - targetStart) < bestErr)
                {
                    bestErr = Math.Abs(pt - targetStart);
                    bestPhrase = pt;
                }
            }
            snappedTrigger = bestPhrase;
            overlapSec = Math.Clamp(usableOutEnd - snappedTrigger, 4.0, 24.5);
        }

        // Pick incoming phrase/downbeat entry point (prefer start / early downbeat / 1st phrase within first 20s)
        double inEntry = 0;
        if (inGrid.FirstDownbeatSec > 0.1 && inGrid.FirstDownbeatSec < 8.0)
            inEntry = inGrid.FirstDownbeatSec;
        if (inDurationSec > 45.0 && inGrid.PhraseTimesSec.Count > 1 && inGrid.PhraseTimesSec[0] < 16.0)
            inEntry = inGrid.PhraseTimesSec[0];

        return new AutoMixPlan(
            TriggerAtSec: Math.Max(0, snappedTrigger),
            OverlapSec: overlapSec,
            InEntrySec: Math.Max(0, inEntry),
            OutEndSec: usableOutEnd,
            InitialTempoRatio: bestRatio,
            OverlapBars: chosenBars,
            RecoveryRatePerSec: 0.005);
    }

    public static double ComputeRecoveryTempo(double initialRatio, double elapsedAfterOverlapSec, double recoveryRatePerSec = 0.005)
    {
        if (Math.Abs(initialRatio - 1.0) < 0.001 || elapsedAfterOverlapSec <= 0) return initialRatio;
        double step = recoveryRatePerSec * elapsedAfterOverlapSec;
        return initialRatio > 1.0
            ? Math.Max(1.0, initialRatio - step)
            : Math.Min(1.0, initialRatio + step);
    }
}

public sealed class AutoMixBassSwapMixer
{
    private readonly LinkwitzRileyCrossover _outX = new();
    private readonly LinkwitzRileyCrossover _inX = new();
    private int _sampleRate = 48000;

    public AutoMixBassSwapMixer() => Reset(48000);

    public void Reset(int sampleRate = 48000)
    {
        _sampleRate = Math.Max(8000, sampleRate);
        _outX.Configure(_sampleRate, 160.0);
        _inX.Configure(_sampleRate, 160.0);
    }

    /// <summary>
    /// Mixes stereo incoming and outgoing buffers over [progressSamples .. totalSamples) using
    /// Linkwitz-Riley 160 Hz bass swap at the midpoint window (42% -> 58%) while smoothly ramping highs.
    /// </summary>
    public void MixStereo(
        Span<float> dst,
        ReadOnlySpan<float> inBuf,
        int inLen,
        ReadOnlySpan<float> outBuf,
        int outLen,
        ref float progressSamples,
        float totalSamples,
        float mainDuck,
        bool bassSwapEnabled)
    {
        if (!bassSwapEnabled)
        {
            for (int i = 0; i < dst.Length; i++)
            {
                float t = Math.Clamp(progressSamples / Math.Max(1f, totalSamples), 0f, 1f);
                float gOut = MathF.Cos(t * MathF.PI * 0.5f);
                float gIn = MathF.Sin(t * MathF.PI * 0.5f);
                float sIn = i < inLen ? inBuf[i] : 0f;
                float sOut = i < outLen ? outBuf[i] : 0f;
                dst[i] += (sIn * gIn + sOut * gOut) * mainDuck;
                progressSamples += 1f;
            }
            return;
        }

        float swap0 = totalSamples * 0.42f;
        float swap1 = totalSamples * 0.58f;
        float entryLen = Math.Max(1f, totalSamples * 0.12f);

        for (int i = 0; i + 1 < dst.Length; i += 2)
        {
            float tNorm = Math.Clamp(progressSamples / Math.Max(1f, totalSamples), 0f, 1f);
            float outHiGain = MathF.Cos(tNorm * MathF.PI * 0.5f);
            float inHiGain = MathF.Sin(tNorm * MathF.PI * 0.5f);

            float q = Math.Clamp((progressSamples - swap0) / Math.Max(1f, swap1 - swap0), 0f, 1f);
            float outLoGain = MathF.Cos(q * MathF.PI * 0.5f);
            float inLoGain = MathF.Sin(q * MathF.PI * 0.5f);
            float entry = Math.Clamp(progressSamples / entryLen, 0f, 1f);

            float inL = i < inLen ? inBuf[i] : 0f;
            float inR = i + 1 < inLen ? inBuf[i + 1] : 0f;
            _inX.SplitStereo(inL, inR, out float inLoL, out float inLoR, out float inHiL, out float inHiR);

            float outL = i < outLen ? outBuf[i] : 0f;
            float outR = i + 1 < outLen ? outBuf[i + 1] : 0f;
            _outX.SplitStereo(outL, outR, out float outLoL, out float outLoR, out float outHiL, out float outHiR);

            float mixOutL = (1f - entry) * outHiGain * outL + entry * (outLoGain * outLoL + outHiGain * outHiL);
            float mixOutR = (1f - entry) * outHiGain * outR + entry * (outLoGain * outLoR + outHiGain * outHiR);

            dst[i] += ((inLoGain * inLoL + inHiGain * inHiL) + mixOutL) * mainDuck;
            dst[i + 1] += ((inLoGain * inLoR + inHiGain * inHiR) + mixOutR) * mainDuck;
            progressSamples += 2f;
        }
    }
}
