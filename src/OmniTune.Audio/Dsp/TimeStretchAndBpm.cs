using System;
using System.Collections.Generic;
using System.IO;
using NAudio.Wave;

namespace OmniTune.Audio.Dsp;

/// <summary>
/// Full Krumhansl-Schmuckler / Temperley / EDMA 12-pitch-class chromagram key detector +
/// autocorrelation onset BPM analyzer ported from ShadeTube's Key.cpp.
/// </summary>
public static class BpmKeyAnalyzer
{
    private static readonly string[] PitchNames = ["C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"];
    private static readonly string[] CamelotMinor = ["5A", "12A", "7A", "2A", "9A", "4A", "11A", "6A", "1A", "8A", "3A", "10A"];
    private static readonly string[] CamelotMajor = ["8B", "3B", "10B", "5B", "12B", "7B", "2B", "9B", "4B", "11B", "6B", "1B"];

    private static readonly double[] TemperleyMajor = [5.0, 2.0, 3.5, 2.0, 4.5, 4.0, 2.0, 4.5, 2.0, 3.5, 1.5, 4.0];
    private static readonly double[] TemperleyMinor = [5.0, 2.0, 3.5, 4.5, 2.0, 4.0, 2.0, 4.5, 3.5, 2.0, 1.5, 4.0];
    private static readonly double[] EdmaMajor = [1.00, 0.29, 0.50, 0.40, 0.60, 0.56, 0.32, 0.80, 0.31, 0.45, 0.42, 0.39];
    private static readonly double[] EdmaMinor = [1.00, 0.31, 0.44, 0.58, 0.33, 0.49, 0.29, 0.78, 0.43, 0.29, 0.53, 0.32];

    public static (double Bpm, string MusicalKey, string CamelotKey, double Energy) AnalyzeFile(string path)
    {
        try
        {
            using var reader = new MediaFoundationReader(path);
            int sr = reader.WaveFormat.SampleRate;
            int ch = reader.WaveFormat.Channels;
            var sp = reader.ToSampleProvider();

            int maxSamples = sr * Math.Min(45, (int)Math.Max(5, reader.TotalTime.TotalSeconds));
            var buf = new float[4096 * ch];
            var mono = new float[maxSamples];
            int filled = 0;
            while (filled < maxSamples)
            {
                int read = sp.Read(buf, 0, buf.Length);
                if (read <= 0) break;
                for (int i = 0; i + ch - 1 < read && filled < maxSamples; i += ch)
                {
                    float sum = 0;
                    for (int c = 0; c < ch; c++) sum += buf[i + c];
                    mono[filled++] = sum / ch;
                }
            }
            if (filled < sr * 4) return (120.0, "C maj", "8B", 0.5);

            return AnalyzePcm(mono.AsSpan(0, filled), sr);
        }
        catch
        {
            return (120.0, "A min", "8A", 0.5);
        }
    }

    public static (double Bpm, string MusicalKey, string CamelotKey, double Energy) AnalyzePcm(ReadOnlySpan<float> mono, int sampleRate)
    {
        int filled = mono.Length;
        double totalSq = 0;
        int hop = Math.Max(1, sampleRate / 100);
        int envLen = filled / hop;
        var env = new double[envLen];
        for (int e = 0; e < envLen; e++)
        {
            double sq = 0;
            int offset = e * hop;
            for (int j = 0; j < hop; j++)
            {
                double s = mono[offset + j];
                sq += s * s;
                totalSq += s * s;
            }
            env[e] = Math.Sqrt(sq / hop);
        }
        double rms = Math.Sqrt(totalSq / Math.Max(1, filled));
        double loudnessDb = rms > 1e-9 ? 20.0 * Math.Log10(rms) : -90.0;
        double energy = Math.Round(Math.Clamp((loudnessDb + 30.0) / 20.0, 0.05, 1.0), 2);

        var onset = new double[envLen];
        for (int i = 1; i < envLen; i++)
            onset[i] = Math.Max(0, env[i] - env[i - 1]);

        int bestLag = 50;
        double bestScore = -1;
        for (int lag = 33; lag <= 86; lag++)
        {
            double score = 0;
            for (int i = 0; i < envLen - lag; i++)
                score += onset[i] * onset[i + lag];
            if (score > bestScore) { bestScore = score; bestLag = lag; }
        }
        double bpm = Math.Round(6000.0 / bestLag, 1);

        // True 12-pitch-class Chromagram via FFT + Harmonic weighting + Temperley/EDMA Key correlation
        int fftN = 1;
        int targetN = (int)(sampleRate * 0.4);
        while (fftN < targetN) fftN <<= 1;
        fftN = Math.Min(fftN, 32768);
        int frameHop = fftN / 2;
        int frames = Math.Max(0, (filled - fftN) / frameHop + 1);

        double[] chroma = new double[12];
        double[] bass = new double[12];

        if (frames > 0)
        {
            var re = new double[fftN];
            var im = new double[fftN];
            var win = new double[fftN];
            for (int i = 0; i < fftN; i++)
                win[i] = 0.5 - 0.5 * Math.Cos(2.0 * Math.PI * i / fftN);

            int kLo = Math.Max(2, (int)Math.Floor(50.0 * fftN / sampleRate));
            int kHi = Math.Min(fftN / 2 - 2, (int)Math.Ceiling(3500.0 * fftN / sampleRate));

            int step = Math.Max(1, frames / 24);
            for (int f = 0; f < frames; f += step)
            {
                int baseIdx = f * frameHop;
                for (int i = 0; i < fftN; i++)
                {
                    re[i] = mono[baseIdx + i] * win[i];
                    im[i] = 0;
                }
                FftRadix2(re, im);

                for (int k = kLo; k <= kHi; k++)
                {
                    double mag = Math.Sqrt(re[k] * re[k] + im[k] * im[k]);
                    if (mag < 1e-6) continue;
                    double hz = (double)k * sampleRate / fftN;
                    double midi = 69.0 + 12.0 * Math.Log2(hz / 440.0);
                    double w = Math.Sqrt(mag);
                    SpreadPitchClass(chroma, midi, w);
                    if (hz < 250.0) SpreadPitchClass(bass, midi, w);
                }
            }
        }

        double bMean = 0, bMax = 0;
        for (int i = 0; i < 12; i++) { bMean += bass[i]; if (bass[i] > bMax) bMax = bass[i]; }
        bMean /= 12.0;

        int bestKey = 0;
        double bestR = double.NegativeInfinity;
        for (int k = 0; k < 24; k++)
        {
            bool minor = k >= 12;
            int tonic = k % 12;
            double r = 0.5 * (Correlate(chroma, minor ? TemperleyMinor : TemperleyMajor, tonic) +
                              Correlate(chroma, minor ? EdmaMinor : EdmaMajor, tonic));
            double bonus = bMax > 0 ? 0.08 * (bass[tonic] - bMean) / bMax : 0.0;
            if (r + bonus > bestR) { bestR = r + bonus; bestKey = k; }
        }

        bool isMin = bestKey >= 12;
        int rootIdx = bestKey % 12;
        string musical = $"{PitchNames[rootIdx]} {(isMin ? "min" : "maj")}";
        string camelot = isMin ? CamelotMinor[rootIdx] : CamelotMajor[rootIdx];
        return (bpm, musical, camelot, energy);
    }

    private static void SpreadPitchClass(double[] bins, double midi, double weight)
    {
        double c = ((midi % 12.0) + 12.0) % 12.0;
        int baseIdx = (int)Math.Floor(c);
        for (int j = baseIdx - 1; j <= baseIdx + 1; j++)
        {
            double d = Math.Abs(c - j);
            if (d >= 0.667) continue;
            double v = Math.Cos(Math.PI * 0.5 * d / 0.667);
            bins[((j % 12) + 12) % 12] += weight * v * v;
        }
    }

    private static double Correlate(double[] chroma, double[] profile, int tonic)
    {
        double mc = 0, mp = 0;
        for (int i = 0; i < 12; i++) { mc += chroma[i]; mp += profile[i]; }
        mc /= 12.0; mp /= 12.0;
        double num = 0, dc = 0, dp = 0;
        for (int pc = 0; pc < 12; pc++)
        {
            double a = chroma[pc] - mc;
            double b = profile[(pc - tonic + 12) % 12] - mp;
            num += a * b;
            dc += a * a;
            dp += b * b;
        }
        return dc > 0 && dp > 0 ? num / Math.Sqrt(dc * dp) : 0;
    }

    private static void FftRadix2(double[] re, double[] im)
    {
        int n = re.Length;
        for (int i = 1, j = 0; i < n; i++)
        {
            int bit = n >> 1;
            for (; (j & bit) != 0; bit >>= 1) j ^= bit;
            j ^= bit;
            if (i < j) { (re[i], re[j]) = (re[j], re[i]); (im[i], im[j]) = (im[j], im[i]); }
        }
        for (int len = 2; len <= n; len <<= 1)
        {
            double ang = -2.0 * Math.PI / len;
            double wrStep = Math.Cos(ang), wiStep = Math.Sin(ang);
            for (int i = 0; i < n; i += len)
            {
                double wr = 1.0, wi = 0.0;
                for (int j = 0; j < len / 2; j++)
                {
                    double tr = re[i + j + len / 2] * wr - im[i + j + len / 2] * wi;
                    double ti = re[i + j + len / 2] * wi + im[i + j + len / 2] * wr;
                    re[i + j + len / 2] = re[i + j] - tr;
                    im[i + j + len / 2] = im[i + j] - ti;
                    re[i + j] += tr;
                    im[i + j] += ti;
                    double nextWr = wr * wrStep - wi * wiStep;
                    wi = wr * wiStep + wi * wrStep;
                    wr = nextWr;
                }
            }
        }
    }
}
