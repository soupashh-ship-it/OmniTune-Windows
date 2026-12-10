using System;
using System.Collections.Generic;
using System.Linq;
using OmniTune.Core.Models;

namespace OmniTune.Services.Analytics;

public sealed record SmartOrderResult(
    List<Track> Ordered,
    List<int> NewToOriginalIndices,
    double BeforeCost,
    double AfterCost,
    int MovedCount);

/// <summary>
/// Harmonic + Octave-folded BPM + 0.15->1.00->0.50 energy-arc playlist ordering optimizer
/// with greedy initialization, 2-opt subsegment reversals &amp; constrained pairwise swaps (kMaxPasses = 8, kSwapWindow = 12),
/// and longest-increasing-subsequence MovesFor() summary (1:1 ShadeTube SmartOrder.cpp parity).
/// </summary>
public static class SmartOrderService
{
    public const int MaxPasses = 8;
    public const int SwapWindow = 12;

    public static bool TryParseCamelot(string? raw, out int number, out char letter)
    {
        number = 0;
        letter = '\0';
        if (string.IsNullOrWhiteSpace(raw)) return false;
        raw = raw.Trim().ToUpperInvariant();
        if (raw.Length is >= 2 and <= 3 && (raw[^1] == 'A' || raw[^1] == 'B') &&
            int.TryParse(raw[..^1], out int n) && n is >= 1 and <= 12)
        {
            number = n;
            letter = raw[^1];
            return true;
        }
        return false;
    }

    public static int CamelotDistance(Track a, Track b)
    {
        bool okA = TryParseCamelot(!string.IsNullOrWhiteSpace(a.CamelotKey) ? a.CamelotKey : a.MusicalKey, out int na, out char la);
        bool okB = TryParseCamelot(!string.IsNullOrWhiteSpace(b.CamelotKey) ? b.CamelotKey : b.MusicalKey, out int nb, out char lb);
        if (!okA || !okB) return 4;

        int ring = Math.Min((na - nb + 12) % 12, (nb - na + 12) % 12);
        return ring + (la != lb ? 1 : 0);
    }

    public static double OctaveFoldedBpmCost(double? bpmA, double? bpmB)
    {
        if (bpmA is null or <= 0 || bpmB is null or <= 0) return 0.35;
        double a = bpmA.Value;
        double b = bpmB.Value;
        double d1 = Math.Abs(Math.Log2(b / a));
        double d2 = Math.Abs(Math.Log2((b * 2.0) / a));
        double d3 = Math.Abs(Math.Log2(b / (a * 2.0)));
        return Math.Min(d1, Math.Min(d2, d3));
    }

    public static double EnergyArcTarget(double position01)
    {
        double t = Math.Clamp(position01, 0.0, 1.0);
        // ShadeTube bell arc: rise smoothly 0.15 -> 1.00 at peak (~0.62), settle to 0.50 cooldown
        return t <= 0.62
            ? 0.15 + (0.85 * Math.Sin((t / 0.62) * (Math.PI * 0.5)))
            : 1.00 - (0.50 * Math.Sin(((t - 0.62) / 0.38) * (Math.PI * 0.5)));
    }

    public static double TransitionCost(Track a, Track b)
    {
        double key = CamelotDistance(a, b) * 3.0;
        double bpm = OctaveFoldedBpmCost(a.Bpm, b.Bpm) * 35.0;
        return key + bpm;
    }

    public static double EvaluateTotalCost(IReadOnlyList<Track> list)
    {
        int n = list.Count;
        if (n <= 1) return 0;
        double total = 0;
        for (int i = 0; i < n; i++)
        {
            if (i + 1 < n)
                total += TransitionCost(list[i], list[i + 1]);
            double e = list[i].Energy is > 0 ? list[i].Energy!.Value : 0.55;
            double target = EnergyArcTarget((double)i / Math.Max(1, n - 1));
            total += Math.Abs(e - target) * 10.0;
        }
        return total;
    }

    public static SmartOrderResult Optimize(IReadOnlyList<Track> tracks)
    {
        int n = tracks.Count;
        if (n <= 2)
        {
            return new SmartOrderResult([.. tracks], Enumerable.Range(0, n).ToList(), 0, 0, 0);
        }

        double beforeCost = EvaluateTotalCost(tracks);

        // 1. Greedy construction minimizing transition + local energy arc fit
        var used = new bool[n];
        var perm = new int[n];

        // Start with lowest-energy/BPM candidate matching arc(0) ~ 0.15
        int first = 0;
        double bestFirst = double.MaxValue;
        for (int i = 0; i < n; i++)
        {
            double e = tracks[i].Energy is > 0 ? tracks[i].Energy!.Value : 0.55;
            double s = Math.Abs(e - 0.15) * 10.0 + (tracks[i].Bpm is > 0 ? 0 : 2.0);
            if (s < bestFirst) { bestFirst = s; first = i; }
        }
        perm[0] = first;
        used[first] = true;

        for (int step = 1; step < n; step++)
        {
            var prev = tracks[perm[step - 1]];
            double targetE = EnergyArcTarget((double)step / (n - 1));
            int best = -1;
            double bestCost = double.MaxValue;
            for (int c = 0; c < n; c++)
            {
                if (used[c]) continue;
                double e = tracks[c].Energy is > 0 ? tracks[c].Energy!.Value : 0.55;
                double cost = TransitionCost(prev, tracks[c]) + Math.Abs(e - targetE) * 10.0;
                if (cost < bestCost) { bestCost = cost; best = c; }
            }
            perm[step] = best;
            used[best] = true;
        }

        double EvalAt(int[] p)
        {
            double total = 0;
            for (int i = 0; i < n; i++)
            {
                if (i + 1 < n) total += TransitionCost(tracks[p[i]], tracks[p[i + 1]]);
                double e = tracks[p[i]].Energy is > 0 ? tracks[p[i]].Energy!.Value : 0.55;
                double target = EnergyArcTarget((double)i / Math.Max(1, n - 1));
                total += Math.Abs(e - target) * 10.0;
            }
            return total;
        }

        // 2. 2-opt subsegment reversals + pairwise swaps within SwapWindow (up to MaxPasses)
        double curCost = EvalAt(perm);
        for (int pass = 0; pass < MaxPasses; pass++)
        {
            bool improved = false;

            // Constrained 2-opt reversals & local swaps within SwapWindow
            for (int i = 0; i < n - 1; i++)
            {
                int maxJ = Math.Min(n - 1, i + SwapWindow);
                for (int j = i + 1; j <= maxJ; j++)
                {
                    // Swap i <-> j
                    (perm[i], perm[j]) = (perm[j], perm[i]);
                    double cSwap = EvalAt(perm);
                    if (cSwap < curCost - 1e-6)
                    {
                        curCost = cSwap;
                        improved = true;
                        continue;
                    }
                    (perm[i], perm[j]) = (perm[j], perm[i]);

                    // Reverse segment [i..j] if len >= 3
                    if (j - i >= 2)
                    {
                        Array.Reverse(perm, i, j - i + 1);
                        double cRev = EvalAt(perm);
                        if (cRev < curCost - 1e-6)
                        {
                            curCost = cRev;
                            improved = true;
                            continue;
                        }
                        Array.Reverse(perm, i, j - i + 1);
                    }
                }
            }

            if (!improved) break;
        }

        var ordered = new List<Track>(n);
        for (int i = 0; i < n; i++) ordered.Add(tracks[perm[i]]);
        int moved = CountMinimumMoves(perm);
        return new SmartOrderResult(ordered, perm.ToList(), Math.Round(beforeCost, 2), Math.Round(curCost, 2), moved);
    }

    public static List<Track> Reorder(IEnumerable<Track> tracks) => Optimize(tracks.ToList()).Ordered;

    /// <summary>MovesFor via Longest Increasing Subsequence (minimal non-moved backbone).</summary>
    public static int CountMinimumMoves(IReadOnlyList<int> perm)
    {
        if (perm.Count <= 1) return 0;
        var tails = new List<int>(perm.Count);
        foreach (int x in perm)
        {
            int pos = tails.BinarySearch(x);
            if (pos < 0) pos = ~pos;
            if (pos == tails.Count) tails.Add(x);
            else tails[pos] = x;
        }
        return perm.Count - tails.Count;
    }
}
