using System;
using System.Collections.Generic;
using System.Linq;
using System.Threading;

namespace OmniTune.Audio.Video;

public readonly record struct TimeSegment(double AudioStart, double AudioEnd, double VideoStart, double Slope, double Score)
{
    public double VideoAt(double audioSec) => VideoStart + Slope * (audioSec - AudioStart);
    public double OffsetAt(double audioSec) => VideoAt(audioSec) - audioSec;
}

/// <summary>
/// Maps song playback seconds to official music video playback seconds,
/// holding on the next segment's first frame across jumps (&gt;= 0.25 s) with a 1.2 s post-jump seek cushion.
/// </summary>
public sealed class TimeMap
{
    public const double DefaultHoldSec = 1.2;
    public const double DefaultSmallJumpSec = 0.25;

    private readonly List<TimeSegment> _segments = new();

    public bool IsIdentity => _segments.Count == 0;
    public IReadOnlyList<TimeSegment> Segments => _segments;

    public TimeMap() { }

    public TimeMap(IEnumerable<TimeSegment> segments, double holdSec = DefaultHoldSec, double smallJumpSec = DefaultSmallJumpSec)
    {
        var sorted = segments.OrderBy(a => a.AudioStart).ToList();
        foreach (var seg in sorted)
        {
            var s = seg;
            if (_segments.Count > 0)
            {
                var p = _segments[^1];
                double gap = s.AudioStart - p.AudioEnd;
                if (gap <= 0.05 && Math.Abs(s.VideoAt(s.AudioStart) - p.VideoAt(p.AudioEnd)) < smallJumpSec)
                {
                    s = s with { VideoStart = s.VideoAt(p.AudioEnd), AudioStart = p.AudioEnd };
                    _segments.Add(s);
                    continue;
                }
                if (gap < holdSec)
                {
                    double cut = p.AudioEnd + holdSec;
                    if (cut >= s.AudioEnd - 1.0) continue;
                    s = s with { VideoStart = s.VideoAt(cut), AudioStart = cut };
                }
            }
            if (s.AudioEnd > s.AudioStart)
                _segments.Add(s);
        }
    }

    public (bool Shown, double VideoSec, double Rate) Evaluate(double audioSec, double durationSec = 0)
    {
        double t = Math.Max(0.0, audioSec);
        if (_segments.Count == 0)
            return (true, t, 1.0);

        foreach (var s in _segments)
        {
            if (t < s.AudioStart) return (false, Math.Max(0.0, s.VideoStart), 0.0);
            if (t < s.AudioEnd) return (true, Math.Max(0.0, s.VideoAt(t)), s.Slope);
        }

        var last = _segments[^1];
        return (false, Math.Max(0.0, last.VideoAt(last.AudioEnd)), 0.0);
    }
}

public sealed class AudioFeatures
{
    public const int Bands = 5;
    public const int Fps = 100;

    public int Frames { get; init; }
    public float[][] Flux { get; init; } = Array.Empty<float[]>();
    public float[] LevelDb { get; init; } = Array.Empty<float>();
    public double Seconds => (double)Frames / Fps;
}

public sealed class AlignResult
{
    public bool Accepted;
    public double Score;
    public double Coverage;
    public double Margin;
    public int Jumps;
    public string Verdict = "";
    public List<TimeSegment> Segments = new();
    public TimeMap Map = new();
}

/// <summary>
/// Port of ShadeTube's AudioAlign: 5-band log-onset STFT features, coarse FFT cross-correlation,
/// 10 ms Pearson + parabolic refinement, neighbor lag propagation, DP lag tracking,
/// linear regression split/merge, local-correlation boundary widening, and quiet intro/outro extension.
/// </summary>
public static class AudioAlign
{
    private const int B = AudioFeatures.Bands;
    private const int CoarseFactor = 4;
    private const double QuietDb = -30.0;

    private const double WindowSec = 8.0;
    private const double HopSec = 2.0;
    private const double MatchR = 0.45;
    private const double ChangePenalty = 1.5;
    private const double MaxSlopeDev = 0.006;
    private const double MaxResidualSec = 0.025;
    private const double MinSegmentScore = 0.5;
    private const double MinMargin = 0.05;
    private const double MinCoverage = 0.65;
    private const double SmallJumpSec = 0.25;
    private const int MaxJumps = 3;
    private const int MinRunWindows = 3;

    public static AudioFeatures AnalyzeAudio(float[] mono12k) =>
        AnalyzeAudio(mono12k, SoundtrackDecoder.SoundtrackRate);

    public static AudioFeatures AnalyzeAudio(float[] mono, int sampleRate)
    {
        if (mono == null || mono.Length == 0 || sampleRate < 1000)
        {
            return new AudioFeatures
            {
                Frames = 0,
                Flux = Enumerable.Range(0, B).Select(_ => Array.Empty<float>()).ToArray(),
                LevelDb = Array.Empty<float>()
            };
        }

        int hop = sampleRate / AudioFeatures.Fps;
        int n = Pow2((int)(sampleRate * 0.04)); // 512 at 12 kHz
        int frames = mono.Length / hop;

        double[] edges = { 0, 150, 400, 1000, 2500, 6000 };
        int[] binLo = new int[B];
        int[] binHi = new int[B];
        for (int b = 0; b < B; b++)
        {
            binLo[b] = Math.Max(1, (int)Math.Ceiling(edges[b] * n / (double)sampleRate));
            binHi[b] = Math.Min(n / 2, (int)Math.Ceiling(edges[b + 1] * n / (double)sampleRate));
        }

        int h = n / 2;
        var fft = new Radix2Fft(h);
        var window = new double[n];
        for (int i = 0; i < n; i++)
            window[i] = 0.5 - 0.5 * Math.Cos(2.0 * Math.PI * i / n);

        var zRe = new double[h];
        var zIm = new double[h];
        var twr = new double[h];
        var twi = new double[h];
        for (int k = 0; k < h; k++)
        {
            double ang = -2.0 * Math.PI * k / n;
            twr[k] = Math.Cos(ang);
            twi[k] = Math.Sin(ang);
        }

        var energy = new double[frames * B];
        var total = new double[frames];

        for (int t = 0; t < frames; t++)
        {
            int s0 = t * hop;
            for (int k = 0; k < h; k++)
            {
                int i0 = s0 + 2 * k;
                int i1 = i0 + 1;
                zRe[k] = i0 < mono.Length ? mono[i0] * window[2 * k] : 0.0;
                zIm[k] = i1 < mono.Length ? mono[i1] * window[2 * k + 1] : 0.0;
            }
            fft.Run(zRe, zIm, inverse: false);

            for (int b = 0; b < B; b++)
            {
                double e = 0;
                int lo = binLo[b];
                int hi = binHi[b];
                for (int k = lo; k < hi; k++)
                {
                    int kc = (h - k) % h;
                    double ar = zRe[k], ai = zIm[k], br = zRe[kc], bi = -zIm[kc];
                    double er = 0.5 * (ar + br), ei = 0.5 * (ai + bi);
                    double dr = ar - br, di = ai - bi;
                    double wr = twr[k], wi = twi[k];
                    double pr = wr * dr - wi * di, pi = wr * di + wi * dr;
                    double xr = er + 0.5 * pi, xi = ei - 0.5 * pr;
                    e += xr * xr + xi * xi;
                }
                energy[t * B + b] = e;
                total[t] += e;
            }
        }

        var sounding = new List<double>(frames);
        for (int t = 0; t < frames; t++)
        {
            if (total[t] > 1e-12) sounding.Add(total[t]);
        }
        double med = Math.Max(1e-12, MedianOf(sounding));

        var flux = new float[B][];
        for (int b = 0; b < B; b++) flux[b] = new float[frames];
        var levelDb = new float[frames];
        var prev = new double[B];

        for (int t = 0; t < frames; t++)
        {
            for (int b = 0; b < B; b++)
            {
                double x = 1000.0 * energy[t * B + b] / med;
                double l = x < 1e-8 ? x - 0.5 * x * x : Math.Log(1.0 + x);
                if (t > 0) flux[b][t] = (float)Math.Max(0.0, l - prev[b]);
                prev[b] = l;
            }
            levelDb[t] = (float)(10.0 * Math.Log10((total[t] + 1e-20) / med));
        }

        for (int b = 0; b < B; b++)
        {
            var band = flux[b];
            double m = 0, s = 0;
            for (int i = 0; i < band.Length; i++) m += band[i];
            m /= Math.Max(1, band.Length);
            for (int i = 0; i < band.Length; i++)
            {
                double d = band[i] - m;
                s += d * d;
            }
            s = Math.Sqrt(s / Math.Max(1, band.Length));
            if (s > 1e-9)
            {
                for (int i = 0; i < band.Length; i++)
                    band[i] = (float)(band[i] / s);
            }
        }

        return new AudioFeatures
        {
            Frames = frames,
            Flux = flux,
            LevelDb = levelDb
        };
    }

    public static AlignResult AlignAudio(float[] song12k, float[] video12k, int maxLagSec = 300, CancellationToken ct = default)
    {
        ct.ThrowIfCancellationRequested();
        var song = AnalyzeAudio(song12k, SoundtrackDecoder.SoundtrackRate);
        ct.ThrowIfCancellationRequested();
        var video = AnalyzeAudio(video12k, SoundtrackDecoder.SoundtrackRate);
        return AlignAudio(song, video, maxLagSec, ct);
    }

    public static AlignResult AlignAudio(AudioFeatures song, AudioFeatures video, int maxLagSec = 300, CancellationToken ct = default)
    {
        var res = new AlignResult();
        int fps = AudioFeatures.Fps;
        int W = (int)(WindowSec * fps); // 800
        int H = (int)(HopSec * fps);    // 200
        if (song.Frames < W + 2 * H || video.Frames < W)
        {
            res.Verdict = "too short";
            return res;
        }

        int WC = W / CoarseFactor; // 200
        int HC = H / CoarseFactor; // 50

        float[][] Coarse(AudioFeatures f)
        {
            int n = f.Frames / CoarseFactor;
            var c = new float[B][];
            for (int b = 0; b < B; b++)
            {
                var src = f.Flux[b];
                var dst = new float[n];
                for (int i = 0; i < n; i++)
                {
                    float s = 0;
                    int baseIdx = i * CoarseFactor;
                    for (int k = 0; k < CoarseFactor; k++)
                        s += src[baseIdx + k];
                    dst[i] = s / CoarseFactor;
                }
                c[b] = dst;
            }
            return c;
        }

        var sc = Coarse(song);
        var vc = Coarse(video);
        int nsc = sc[0].Length;
        int nvc = vc[0].Length;

        var vcPre = new PrefixSum[B];
        var vfPre = new PrefixSum[B];
        for (int b = 0; b < B; b++)
        {
            vcPre[b] = new PrefixSum(vc[b]);
            vfPre[b] = new PrefixSum(video.Flux[b]);
        }
        var vcVar = BuildVarianceTrack(vcPre, nvc, WC);
        var vfVar = BuildVarianceTrack(vfPre, video.Frames, W);

        var fft = new Radix2Fft(Pow2(nvc + WC));
        int M = fft.Size;
        var vRe = new double[B][];
        var vIm = new double[B][];
        for (int b = 0; b < B; b++)
        {
            vRe[b] = new double[M];
            vIm[b] = new double[M];
        }

        var zRe = new double[M];
        var zIm = new double[M];
        for (int b = 0; b < B; b += 2)
        {
            Array.Clear(zRe);
            Array.Clear(zIm);
            for (int i = 0; i < nvc; i++)
            {
                zRe[i] = vc[b][i];
                if (b + 1 < B) zIm[i] = vc[b + 1][i];
            }
            fft.Run(zRe, zIm, inverse: false);
            for (int k = 0; k < M; k++)
            {
                int kc = (M - k) % M;
                double ar = zRe[k], ai = zIm[k], br = zRe[kc], bi = -zIm[kc];
                vRe[b][k] = 0.5 * (ar + br);
                vIm[b][k] = 0.5 * (ai + bi);
                if (b + 1 < B)
                {
                    vRe[b + 1][k] = 0.5 * (ai - bi);
                    vIm[b + 1][k] = -0.5 * (ar - br);
                }
            }
        }

        int maxLagC = maxLagSec * fps / CoarseFactor;
        var windows = new List<WindowData>();
        var accRe = new double[M];
        var accIm = new double[M];

        // 1. Coarse pass
        for (int t0 = 0; t0 + WC <= nsc; t0 += HC)
        {
            ct.ThrowIfCancellationRequested();
            var w = new WindowData
            {
                Start = (double)(t0 * CoarseFactor) / fps,
                End = (double)(t0 * CoarseFactor) / fps + WindowSec,
                T0 = t0 * CoarseFactor
            };
            w.Center = w.Start + WindowSec * 0.5;

            double na2 = 0;
            Array.Clear(accRe);
            Array.Clear(accIm);

            for (int b = 0; b < B; b += 2)
            {
                Array.Clear(zRe);
                Array.Clear(zIm);
                for (int j = 0; j < 2 && b + j < B; j++)
                {
                    var s = sc[b + j];
                    double m = 0;
                    for (int i = 0; i < WC; i++) m += s[t0 + i];
                    m /= WC;
                    double[] dst = j == 0 ? zRe : zIm;
                    for (int i = 0; i < WC; i++)
                    {
                        double d = s[t0 + i] - m;
                        dst[i] = d;
                        na2 += d * d;
                    }
                }
                fft.Run(zRe, zIm, inverse: false);
                var v0Re = vRe[b];
                var v0Im = vIm[b];
                var v1Re = b + 1 < B ? vRe[b + 1] : null;
                var v1Im = b + 1 < B ? vIm[b + 1] : null;

                for (int k = 0; k < M; k++)
                {
                    int kc = (M - k) % M;
                    double ar = zRe[k], ai = zIm[k], br = zRe[kc], bi = -zIm[kc];
                    double a0r = 0.5 * (ar + br), a0i = 0.5 * (ai + bi);
                    accRe[k] += v0Re[k] * a0r + v0Im[k] * a0i;
                    accIm[k] += v0Im[k] * a0r - v0Re[k] * a0i;
                    if (v1Re != null)
                    {
                        double a1r = 0.5 * (ai - bi), a1i = -0.5 * (ar - br);
                        accRe[k] += v1Re[k] * a1r + v1Im![k] * a1i;
                        accIm[k] += v1Im[k] * a1r - v1Re[k] * a1i;
                    }
                }
            }

            if (na2 < 1e-6)
            {
                w.Silent = true;
                windows.Add(w);
                continue;
            }

            fft.Run(accRe, accIm, inverse: true);
            double floor = Math.Max(0.1 * vcVar.Median, 0.1 * na2);
            int pLo = Math.Max(0, t0 - maxLagC);
            int pHi = Math.Min(nvc - WC, t0 + maxLagC);
            int rLen = Math.Max(0, pHi - pLo + 1);
            var rArr = new double[rLen];
            for (int p = pLo; p <= pHi; p++)
                rArr[p - pLo] = accRe[p] / M / Math.Sqrt(na2 * Math.Max(vcVar.Var[p], floor));

            var peaks = new List<(double R, int Pos)>();
            for (int i = 0; i < rLen; i++)
            {
                double v = rArr[i];
                if (v < 0.15) continue;
                if (i > 0 && rArr[i - 1] > v) continue;
                if (i + 1 < rLen && rArr[i + 1] >= v) continue;
                peaks.Add((v, pLo + i));
            }
            peaks.Sort((x, y) => y.R.CompareTo(x.R));

            var kept = new List<int>(5);
            foreach (var (_, p) in peaks)
            {
                if (kept.Count >= 5) break;
                bool tooClose = false;
                for (int k = 0; k < kept.Count; k++)
                {
                    if (Math.Abs(kept[k] - p) <= 12)
                    {
                        tooClose = true;
                        break;
                    }
                }
                if (!tooClose) kept.Add(p);
            }

            foreach (int p in kept)
                w.CoarseLags.Add((p - t0) * CoarseFactor);
            windows.Add(w);
        }

        int nw = windows.Count;
        var fwin = new float[B][];
        for (int b = 0; b < B; b++) fwin[b] = new float[W];
        var rs = new double[17];

        void Refine(int wi, List<int> lags)
        {
            if (lags.Count == 0) return;
            var w = windows[wi];
            double fa2 = 0;
            for (int b = 0; b < B; b++)
            {
                var band = song.Flux[b];
                double m = 0;
                for (int i = 0; i < W; i++) m += band[w.T0 + i];
                m /= W;
                for (int i = 0; i < W; i++)
                {
                    float d = (float)(band[w.T0 + i] - m);
                    fwin[b][i] = d;
                    fa2 += (double)d * d;
                }
            }
            double ffloor = Math.Max(0.1 * vfVar.Median, 0.1 * fa2);

            double FineR(int q)
            {
                if (q < 0 || q + W > video.Frames || fa2 <= 0) return -1.0;
                double num = 0;
                for (int b = 0; b < B; b++)
                {
                    var v = video.Flux[b];
                    var s = fwin[b];
                    double acc1 = 0;
                    for (int i = 0; i < W; i++)
                        acc1 += (double)s[i] * v[q + i];
                    num += acc1;
                }
                return num / Math.Sqrt(fa2 * Math.Max(vfVar.Var[q], ffloor));
            }

            foreach (int lagFrames in lags)
            {
                int center = w.T0 + lagFrames;
                int best = center;
                double bestR = -2;
                for (int d = -8; d <= 8; d++)
                {
                    double val = FineR(center + d);
                    rs[d + 8] = val;
                    if (val > bestR)
                    {
                        bestR = val;
                        best = center + d;
                    }
                }
                if (bestR < 0.15) continue;

                double frac = 0;
                int bi = best - center + 8;
                if (bi > 0 && bi < 16)
                {
                    double y0 = rs[bi - 1], y1 = rs[bi], y2 = rs[bi + 1];
                    double den = y0 - 2.0 * y1 + y2;
                    if (den < 0) frac = Math.Clamp(0.5 * (y0 - y2) / den, -0.5, 0.5);
                }
                double lag = (best + frac - w.T0) / fps;
                bool dup = false;
                for (int i = 0; i < w.Cands.Count; i++)
                {
                    if (Math.Abs(w.Cands[i].Lag - lag) < 0.03)
                    {
                        dup = true;
                        break;
                    }
                }
                if (!dup) w.Cands.Add(new Candidate(lag, bestR));
            }
        }

        for (int wi = 0; wi < nw; wi++)
        {
            ct.ThrowIfCancellationRequested();
            if (!windows[wi].Silent)
                Refine(wi, windows[wi].CoarseLags);
        }

        void Propagate(int from, int to)
        {
            if (windows[to].Silent || windows[from].Silent) return;
            var lags = new List<int>();
            foreach (var c in windows[from].Cands)
            {
                if (c.R < 0.3) continue;
                bool dup = false;
                foreach (var d in windows[to].Cands)
                {
                    if (Math.Abs(d.Lag - c.Lag) < 0.03)
                    {
                        dup = true;
                        break;
                    }
                }
                if (!dup) lags.Add((int)Math.Round(c.Lag * fps));
            }
            Refine(to, lags);
            var cs = windows[to].Cands;
            cs.Sort((x, y) => y.R.CompareTo(x.R));
            if (cs.Count > 12) cs.RemoveRange(12, cs.Count - 12);
        }

        for (int wi = 1; wi < nw; wi++) Propagate(wi - 1, wi);
        for (int wi = nw - 1; wi-- > 0;) Propagate(wi + 1, wi);

        // 2. DP solver
        const double Tol = 0.06;
        var score = new double[nw][];
        var back = new int[nw][];
        for (int w = 0; w < nw; w++)
        {
            var cw = windows[w].Cands;
            int ns = cw.Count + 1;
            score[w] = new double[ns];
            back[w] = new int[ns];
            Array.Fill(score[w], -1e18);
            Array.Fill(back[w], -1);

            for (int s = 0; s < ns; s++)
            {
                bool none = s == cw.Count;
                if (windows[w].Silent && !none) continue;
                double emit = none ? MatchR : cw[s].R;
                if (w == 0)
                {
                    score[w][s] = emit;
                    continue;
                }
                var cp = windows[w - 1].Cands;
                for (int q = 0; q < score[w - 1].Length; q++)
                {
                    if (score[w - 1][q] <= -1e17) continue;
                    bool pnone = q == cp.Count;
                    double tr = 0;
                    if (none != pnone) tr = -ChangePenalty * 0.5;
                    else if (!none && Math.Abs(cw[s].Lag - cp[q].Lag) > Tol) tr = -ChangePenalty;
                    double v = score[w - 1][q] + tr + emit;
                    if (v > score[w][s])
                    {
                        score[w][s] = v;
                        back[w][s] = q;
                    }
                }
            }
        }

        var path = new int[nw];
        {
            int bestState = 0;
            double bestScore = score[nw - 1][0];
            for (int s = 1; s < score[nw - 1].Length; s++)
            {
                if (score[nw - 1][s] > bestScore)
                {
                    bestScore = score[nw - 1][s];
                    bestState = s;
                }
            }
            int sCur = bestState;
            for (int w = nw; w-- > 0;)
            {
                path[w] = sCur;
                sCur = back[w][sCur];
            }
        }

        // 3. Runs of windows on one lag, fitted to lines
        var runs = new List<RunData>();
        bool drift = false;
        {
            var pts = new List<LagPoint>();
            void Flush()
            {
                var parts = new List<(int From, int To)>();
                if (pts.Count >= MinRunWindows && !FitRuns(pts, 0, pts.Count, 3, parts))
                    drift = true;
                foreach (var (from, to) in parts)
                {
                    var r = new RunData
                    {
                        Pts = pts.GetRange(from, to - from),
                        Line = FitLine(pts, from, to)
                    };
                    double sumR = 0;
                    for (int i = 0; i < r.Pts.Count; i++) sumR += r.Pts[i].R;
                    r.Score = sumR / r.Pts.Count;
                    runs.Add(r);
                }
                pts.Clear();
            }

            for (int w = 0; w < nw; w++)
            {
                var cw = windows[w].Cands;
                int s = path[w];
                if (s < 0 || s >= cw.Count)
                {
                    Flush();
                    continue;
                }
                var c = cw[s];
                if (pts.Count > 0 && Math.Abs(c.Lag - pts[^1].Lag) > Tol) Flush();
                double alt = 0;
                foreach (var other in cw)
                {
                    if (Math.Abs(other.Lag - c.Lag) > 0.25)
                        alt = Math.Max(alt, other.R);
                }
                pts.Add(new LagPoint(windows[w].Center, c.Lag, Math.Max(0.01, c.R), alt));
            }
            Flush();
        }

        for (int i = 1; i < runs.Count;)
        {
            var A = runs[i - 1];
            var BRun = runs[i];
            double t = BRun.Pts[0].T;
            if (Math.Abs(A.Line.LagAt(t) - BRun.Line.LagAt(t)) <= 0.04 && Math.Abs(A.Line.B - BRun.Line.B) <= 0.002)
            {
                var all = new List<LagPoint>(A.Pts.Count + BRun.Pts.Count);
                all.AddRange(A.Pts);
                all.AddRange(BRun.Pts);
                var L = FitLine(all, 0, all.Count);
                if (MaxResidual(all, 0, all.Count, L) <= MaxResidualSec)
                {
                    A.Pts = all;
                    A.Line = L;
                    double sumR = 0;
                    for (int k = 0; k < A.Pts.Count; k++) sumR += A.Pts[k].R;
                    A.Score = sumR / A.Pts.Count;
                    runs.RemoveAt(i);
                    continue;
                }
            }
            i++;
        }

        runs.RemoveAll(r => r.Score < MinSegmentScore || (r.Pts[^1].T - r.Pts[0].T < 30.0 && r.Margin() < 0.08));
        if (runs.Count == 0)
        {
            res.Verdict = drift ? "drift" : "no match";
            return res;
        }

        {
            double m = 0, cnt = 0;
            foreach (var r in runs)
            {
                m += r.Margin() * r.Pts.Count;
                cnt += r.Pts.Count;
            }
            res.Margin = cnt > 0 ? m / cnt : 0;
        }

        // 4. Segments with frame-accurate edges
        var segs = new List<TimeSegment>(runs.Count);
        foreach (var r in runs)
        {
            double audioStart = r.Pts[0].T;
            double audioEnd = r.Pts[^1].T;
            double videoStart = audioStart + r.Line.LagAt(audioStart);
            segs.Add(new TimeSegment(audioStart, audioEnd, videoStart, 1.0 + r.Line.B, r.Score));
        }

        var zs = NormalizeBands(song);
        var zv = NormalizeBands(video);
        const int Half = 75; // 1.5 s
        const double LocalMin = 0.3;

        int ToFrame(double sec) => Math.Clamp((int)Math.Round(sec * fps), 0, song.Frames);

        int Reach(TimeSegment s, bool forward, int limit)
        {
            int from = ToFrame(forward ? s.AudioEnd : s.AudioStart);
            int lo = forward ? from : limit;
            int hi = forward ? limit : from;
            var rLocal = LocalCorrelation(song, video, s, lo, hi, Half);
            int edge = from;
            if (forward)
            {
                for (int t = from; t < hi && rLocal[t - lo] >= LocalMin; t++) edge = t + 1;
            }
            else
            {
                for (int t = from - 1; t >= lo && rLocal[t - lo] >= LocalMin; t--) edge = t;
            }
            return edge;
        }

        var edges = new (int Left, int Right)[segs.Count];
        for (int i = 0; i < segs.Count; i++)
        {
            int prevCore = i > 0 ? ToFrame(segs[i - 1].AudioEnd) : 0;
            int nextCore = i + 1 < segs.Count ? ToFrame(segs[i + 1].AudioStart) : song.Frames;
            edges[i] = (Reach(segs[i], false, prevCore), Reach(segs[i], true, nextCore));
        }

        for (int i = 0; i < segs.Count; i++)
        {
            double aStart = (double)edges[i].Left / fps;
            double aEnd = (double)edges[i].Right / fps;
            double vStart = aStart + runs[i].Line.LagAt(aStart);
            segs[i] = segs[i] with { AudioStart = aStart, AudioEnd = aEnd, VideoStart = vStart };
        }

        for (int i = 1; i < segs.Count; i++)
        {
            var A = segs[i - 1];
            var BSeg = segs[i];
            if (A.AudioEnd <= BSeg.AudioStart) continue;
            int lo = ToFrame(BSeg.AudioStart);
            int hi = ToFrame(A.AudioEnd);
            double runSum = 0, best = 0;
            int at = lo;
            for (int t = lo; t < hi; t++)
            {
                runSum += FrameScore(zs, zv, video.Frames, A, t) - FrameScore(zs, zv, video.Frames, BSeg, t);
                if (runSum > best)
                {
                    best = runSum;
                    at = t + 1;
                }
            }
            double cut = (double)at / fps;
            segs[i - 1] = A with { AudioEnd = cut };
            segs[i] = BSeg with { AudioStart = cut, VideoStart = cut + runs[i].Line.LagAt(cut) };
        }

        for (int i = 1; i < segs.Count; i++)
        {
            var A = segs[i - 1];
            var BSeg = segs[i];
            double gap = BSeg.AudioStart - A.AudioEnd;
            if (gap <= 0 || gap > 4.0) continue;
            double mid = A.AudioEnd + gap * 0.5;
            if (Math.Abs(BSeg.OffsetAt(mid) - A.OffsetAt(mid)) >= SmallJumpSec) continue;
            segs[i - 1] = A with { AudioEnd = mid };
            segs[i] = BSeg with { VideoStart = BSeg.VideoAt(mid), AudioStart = mid };
        }

        if (segs.Count > 0)
        {
            var F = segs[0];
            int t = ToFrame(F.AudioStart);
            while (t > 0 && song.LevelDb[t - 1] < QuietDb && F.VideoAt((double)(t - 1) / fps) >= 0) t--;
            double ns = (double)t / fps;
            segs[0] = F with { VideoStart = F.VideoAt(ns), AudioStart = ns };

            var Lst = segs[^1];
            t = ToFrame(Lst.AudioEnd);
            while (t < song.Frames && song.LevelDb[t] < QuietDb && Lst.VideoAt((double)(t + 1) / fps) < video.Seconds) t++;
            segs[^1] = Lst with { AudioEnd = (double)t / fps };
        }

        segs.RemoveAll(s => s.AudioEnd - s.AudioStart < 4.0);
        if (segs.Count == 0)
        {
            res.Verdict = "no match";
            return res;
        }

        // 5. Verdict
        int first = 0, last = song.Frames;
        while (first < song.Frames && song.LevelDb[first] < QuietDb) first++;
        while (last > first && song.LevelDb[last - 1] < QuietDb) last--;

        double soundA = (double)first / fps;
        double soundB = (double)last / fps;
        double covered = 0, scoreSum = 0, lenSum = 0;
        foreach (var s in segs)
        {
            covered += Math.Max(0.0, Math.Min(s.AudioEnd, soundB) - Math.Max(s.AudioStart, soundA));
            scoreSum += s.Score * (s.AudioEnd - s.AudioStart);
            lenSum += s.AudioEnd - s.AudioStart;
        }
        res.Coverage = soundB > soundA ? covered / (soundB - soundA) : 0;
        res.Score = lenSum > 0 ? scoreSum / lenSum : 0;
        res.Segments = segs;

        bool ordered = true;
        int jumps = 0;
        for (int i = 1; i < segs.Count; i++)
        {
            double prevEnd = segs[i - 1].VideoAt(segs[i - 1].AudioEnd);
            double next = segs[i].VideoAt(segs[i].AudioStart);
            if (next < prevEnd - 0.5) ordered = false;
            if (segs[i].AudioStart - segs[i - 1].AudioEnd > 0.05 || Math.Abs(next - prevEnd) >= SmallJumpSec) jumps++;
        }
        res.Jumps = jumps;

        if (!ordered) res.Verdict = "reordered";
        else if (res.Margin < MinMargin) res.Verdict = "ambiguous";
        else if (jumps > MaxJumps) res.Verdict = "too many parts";
        else if (res.Coverage < MinCoverage) res.Verdict = drift ? "drift" : "too little";
        else
        {
            res.Accepted = true;
            res.Verdict = segs.Count == 1 ? "same edit" : "edited";
            res.Map = new TimeMap(res.Segments);
        }

        return res;
    }

    // ---- Internal helpers ----

    private sealed class Radix2Fft
    {
        private readonly int _n;
        private readonly double[] _wr;
        private readonly double[] _wi;
        private readonly int[] _rev;

        public int Size => _n;

        public Radix2Fft(int n)
        {
            _n = n;
            _wr = new double[n / 2];
            _wi = new double[n / 2];
            _rev = new int[n];

            for (int i = 0; i < n / 2; i++)
            {
                double a = -2.0 * Math.PI * i / n;
                _wr[i] = Math.Cos(a);
                _wi[i] = Math.Sin(a);
            }
            int bits = 0;
            while ((1 << bits) < n) bits++;
            for (int i = 0; i < n; i++)
            {
                int r = 0;
                for (int b = 0; b < bits; b++)
                    if ((i & (1 << b)) != 0) r |= 1 << (bits - 1 - b);
                _rev[i] = r;
            }
        }

        public void Run(double[] re, double[] im, bool inverse)
        {
            for (int i = 0; i < _n; i++)
            {
                int j = _rev[i];
                if (i < j)
                {
                    (re[i], re[j]) = (re[j], re[i]);
                    (im[i], im[j]) = (im[j], im[i]);
                }
            }

            double sign = inverse ? -1.0 : 1.0;
            for (int len = 2; len <= _n; len <<= 1)
            {
                int step = _n / len;
                int half = len >> 1;
                for (int i = 0; i < _n; i += len)
                {
                    for (int j = 0, k = 0; j < half; j++, k += step)
                    {
                        double c = _wr[k];
                        double s = sign * _wi[k];
                        int idxA = i + j;
                        int idxB = idxA + half;
                        double xr = re[idxB], xi = im[idxB];
                        double vr = xr * c - xi * s;
                        double vi = xr * s + xi * c;
                        re[idxB] = re[idxA] - vr;
                        im[idxB] = im[idxA] - vi;
                        re[idxA] += vr;
                        im[idxA] += vi;
                    }
                }
            }
        }
    }

    private sealed class PrefixSum
    {
        private readonly double[] _s1;
        private readonly double[] _s2;

        public PrefixSum(float[] x)
        {
            _s1 = new double[x.Length + 1];
            _s2 = new double[x.Length + 1];
            for (int i = 0; i < x.Length; i++)
            {
                double v = x[i];
                _s1[i + 1] = _s1[i] + v;
                _s2[i + 1] = _s2[i] + v * v;
            }
        }

        public double Var(int p, int n)
        {
            double a = _s1[p + n] - _s1[p];
            double b = _s2[p + n] - _s2[p];
            return Math.Max(0.0, b - a * a / n);
        }
    }

    private static (double[] Var, double Median) BuildVarianceTrack(PrefixSum[] pre, int frames, int n)
    {
        if (frames < n) return (Array.Empty<double>(), 0);
        int len = frames - n + 1;
        var v = new double[len];
        for (int p = 0; p < len; p++)
        {
            double sum = 0;
            for (int b = 0; b < B; b++) sum += pre[b].Var(p, n);
            v[p] = sum;
        }
        var copy = (double[])v.Clone();
        Array.Sort(copy);
        double med = copy[copy.Length / 2];
        return (v, med);
    }

    private readonly record struct Candidate(double Lag, double R);
    private readonly record struct LagPoint(double T, double Lag, double R, double Alt);

    private sealed class WindowData
    {
        public double Start, Center, End;
        public int T0;
        public bool Silent;
        public readonly List<int> CoarseLags = new();
        public readonly List<Candidate> Cands = new();
    }

    private readonly record struct LineFit(double A, double B, double T0)
    {
        public double LagAt(double t) => A + B * (t - T0);
    }

    private sealed class RunData
    {
        public List<LagPoint> Pts = new();
        public LineFit Line;
        public double Score;

        public double Margin()
        {
            if (Pts.Count == 0) return 0;
            double m = 0;
            for (int i = 0; i < Pts.Count; i++) m += Pts[i].R - Pts[i].Alt;
            return m / Pts.Count;
        }
    }

    private static LineFit FitLine(List<LagPoint> pts, int from, int to)
    {
        double sw = 0, st = 0, sl = 0;
        for (int i = from; i < to; i++)
        {
            sw += pts[i].R;
            st += pts[i].R * pts[i].T;
            sl += pts[i].R * pts[i].Lag;
        }
        if (sw <= 0) return default;
        double t0 = st / sw;
        double lm = sl / sw;
        double num = 0, den = 0;
        for (int i = from; i < to; i++)
        {
            double dt = pts[i].T - t0;
            num += pts[i].R * dt * (pts[i].Lag - lm);
            den += pts[i].R * dt * dt;
        }
        double span = pts[to - 1].T - pts[from].T;
        double b = den > 1e-9 && span >= 30.0 ? num / den : 0.0;
        if (Math.Abs(b) * span < 0.025) b = 0.0;
        return new LineFit(lm, b, t0);
    }

    private static double MaxResidual(List<LagPoint> pts, int from, int to, LineFit line)
    {
        double m = 0;
        for (int i = from; i < to; i++)
            m = Math.Max(m, Math.Abs(pts[i].Lag - line.LagAt(pts[i].T)));
        return m;
    }

    private static bool FitRuns(List<LagPoint> pts, int from, int to, int budget, List<(int From, int To)> output)
    {
        if (to - from < MinRunWindows) return false;
        var L = FitLine(pts, from, to);
        if (MaxResidual(pts, from, to, L) <= MaxResidualSec && Math.Abs(L.B) <= MaxSlopeDev)
        {
            output.Add((from, to));
            return true;
        }
        if (budget <= 0) return false;

        int bestAt = 0;
        double bestCost = 1e18;
        for (int k = from + MinRunWindows; k + MinRunWindows <= to; k++)
        {
            double c = MaxResidual(pts, from, k, FitLine(pts, from, k)) + MaxResidual(pts, k, to, FitLine(pts, k, to));
            if (c < bestCost)
            {
                bestCost = c;
                bestAt = k;
            }
        }
        if (bestAt == 0) return false;

        var left = new List<(int, int)>();
        var right = new List<(int, int)>();
        bool okL = FitRuns(pts, from, bestAt, budget - 1, left);
        bool okR = FitRuns(pts, bestAt, to, budget - 1, right);
        if (!okL && !okR) return false;
        output.AddRange(left);
        output.AddRange(right);
        return true;
    }

    private static float[][] NormalizeBands(AudioFeatures f)
    {
        var z = new float[B][];
        for (int b = 0; b < B; b++)
        {
            var x = f.Flux[b];
            double m = 0, s = 0;
            for (int i = 0; i < x.Length; i++) m += x[i];
            m /= Math.Max(1, x.Length);
            for (int i = 0; i < x.Length; i++)
            {
                double d = x[i] - m;
                s += d * d;
            }
            s = Math.Sqrt(s / Math.Max(1, x.Length));
            var arr = new float[x.Length];
            if (s > 1e-9)
            {
                for (int i = 0; i < x.Length; i++)
                    arr[i] = (float)((x[i] - m) / s);
            }
            z[b] = arr;
        }
        return z;
    }

    private static double[] LocalCorrelation(AudioFeatures song, AudioFeatures video, TimeSegment seg, int lo, int hi, int half)
    {
        int n = hi - lo;
        if (n <= 0) return Array.Empty<double>();
        var output = new double[n];
        Array.Fill(output, -1.0);

        int from = Math.Max(0, lo - half);
        int to = Math.Min(song.Frames, hi + half);
        int len = to - from;
        if (len <= 0) return output;

        var valid = new int[len + 1];
        for (int t = 0; t < len; t++)
        {
            double vs = seg.VideoAt((double)(from + t) / AudioFeatures.Fps) * AudioFeatures.Fps;
            long m = (long)Math.Round(vs, MidpointRounding.AwayFromZero);
            valid[t + 1] = valid[t] + (m >= 0 && m < video.Frames ? 1 : 0);
        }

        var sums = new double[B][][];
        for (int b = 0; b < B; b++)
        {
            sums[b] = new double[5][];
            for (int k = 0; k < 5; k++) sums[b][k] = new double[len + 1];

            var sf = song.Flux[b];
            var vf = video.Flux[b];
            for (int t = 0; t < len; t++)
            {
                double vs = seg.VideoAt((double)(from + t) / AudioFeatures.Fps) * AudioFeatures.Fps;
                long m = (long)Math.Round(vs, MidpointRounding.AwayFromZero);
                double a = sf[from + t];
                double v = m >= 0 && m < video.Frames ? vf[m] : 0.0;
                sums[b][0][t + 1] = sums[b][0][t] + a;
                sums[b][1][t + 1] = sums[b][1][t] + a * a;
                sums[b][2][t + 1] = sums[b][2][t] + v;
                sums[b][3][t + 1] = sums[b][3][t] + v * v;
                sums[b][4][t + 1] = sums[b][4][t] + a * v;
            }
        }

        for (int t = lo; t < hi; t++)
        {
            int s = Math.Max(from, t - half) - from;
            int e = Math.Min(to, t + half) - from;
            double cnt = e - s;
            if (cnt < half || valid[e] - valid[s] < e - s) continue;

            double num = 0, va = 0, vv = 0;
            for (int b = 0; b < B; b++)
            {
                double d0 = sums[b][0][e] - sums[b][0][s];
                double d1 = sums[b][1][e] - sums[b][1][s];
                double d2 = sums[b][2][e] - sums[b][2][s];
                double d3 = sums[b][3][e] - sums[b][3][s];
                double d4 = sums[b][4][e] - sums[b][4][s];
                num += d4 - d0 * d2 / cnt;
                va += d1 - d0 * d0 / cnt;
                vv += d3 - d2 * d2 / cnt;
            }
            vv = Math.Max(vv, 0.1 * va);
            output[t - lo] = va > 1e-9 ? num / Math.Sqrt(va * vv) : 0.0;
        }
        return output;
    }

    private static double FrameScore(float[][] zs, float[][] zv, int videoFrames, TimeSegment seg, int t)
    {
        long m = (long)Math.Round(seg.VideoAt((double)t / AudioFeatures.Fps) * AudioFeatures.Fps, MidpointRounding.AwayFromZero);
        if (m < 0 || m >= videoFrames) return -1.0;
        double sum = 0;
        for (int b = 0; b < B; b++)
            sum += zs[b][t] * zv[b][m];
        return sum;
    }

    private static int Pow2(int n)
    {
        int p = 1;
        while (p < n) p <<= 1;
        return p;
    }

    private static double MedianOf(List<double> v)
    {
        if (v.Count == 0) return 0;
        v.Sort();
        return v[v.Count / 2];
    }
}
