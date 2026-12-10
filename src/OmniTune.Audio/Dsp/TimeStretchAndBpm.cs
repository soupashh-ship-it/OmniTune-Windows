using System;
using System.Collections.Generic;
using System.IO;
using NAudio.Wave;

namespace OmniTune.Audio.Dsp;

/// <summary>
/// Full Krumhansl-Schmuckler / Temperley / EDMA 12-pitch-class 8192-pt parabolic-peak 4-harmonic chromagram key detector +
/// 20-band log-frequency spectral flux comb + log-normal tempo (120 BPM, sigma=0.45) BPM analyzer +
/// spectral centroid / onset energy estimator (1:1 ShadeTube Bpm.cpp &amp; Key.cpp parity).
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
            var (provider, disposables, durMs) = LocalAudioDecoder.Open(path);
            try
            {
                int sr = provider.WaveFormat.SampleRate;
                int ch = provider.WaveFormat.Channels;

                // Seek to ~20% offset on long tracks and sample up to 70s (skipping intro ambient tails)
                if (durMs > 20_000 && disposables.Count > 0)
                {
                    long skipMs = durMs / 5;
                    if (disposables[0] is Containers.XiphSampleProvider xp)
                        xp.SeekMs(skipMs);
                    else
                    {
                        var ws = disposables.OfType<WaveStream>().FirstOrDefault();
                        if (ws != null && ws.CanSeek)
                            ws.CurrentTime = TimeSpan.FromMilliseconds(skipMs);
                    }
                }

                // Decimate toward ~22050 Hz to analyze up to 70s cleanly in low memory
                int decim = Math.Max(1, (int)Math.Round(sr / 22050.0));
                double effRate = (double)sr / decim;
                int targetSamples = (int)(effRate * Math.Min(70.0, Math.Max(8.0, durMs > 0 ? durMs / 1000.0 * 0.75 : 70.0)));
                targetSamples = Math.Clamp(targetSamples, 44100, 22050 * 75);

                var buf = new float[4096 * ch];
                var mono = new float[targetSamples];
                int filled = 0;
                int srcFrameIdx = 0;

                while (filled < targetSamples)
                {
                    int read = provider.Read(buf, 0, buf.Length);
                    if (read <= 0) break;
                    int frames = read / ch;
                    for (int f = 0; f < frames && filled < targetSamples; f++, srcFrameIdx++)
                    {
                        if (srcFrameIdx % decim != 0) continue;
                        float sum = 0;
                        for (int c = 0; c < ch; c++) sum += buf[f * ch + c];
                        mono[filled++] = sum / ch;
                    }
                }

                if (filled < (int)(effRate * 4)) return (120.0, "C maj", "8B", 0.5);
                return AnalyzePcm(mono.AsSpan(0, filled), (int)Math.Round(effRate));
            }
            finally
            {
                foreach (var d in disposables) { try { d.Dispose(); } catch { } }
            }
        }
        catch
        {
            return (120.0, "A min", "8A", 0.5);
        }
    }

    public static (double Bpm, string MusicalKey, string CamelotKey, double Energy) AnalyzePcm(ReadOnlySpan<float> mono, int sampleRate)
    {
        int filled = mono.Length;
        if (filled < Math.Max(1024, sampleRate * 2)) return (120.0, "C maj", "8B", 0.5);

        // ---- Part 1: 20-band Spectral Flux + Comb Filter + Log-Normal Tempo Prior ----
        const int fftTempoN = 1024;
        const int tempoHop = 256; // ~86 Hz @ 22050 Hz, ~187 Hz @ 48 kHz
        int tempoFrames = Math.Max(0, (filled - fftTempoN) / tempoHop + 1);
        double[] fluxEnv = new double[Math.Max(1, tempoFrames)];
        double frameRate = (double)sampleRate / tempoHop;

        const int numBands = 20;
        double[] bandEdges = new double[numBands + 1];
        for (int b = 0; b <= numBands; b++)
            bandEdges[b] = 40.0 * Math.Pow(8000.0 / 40.0, (double)b / numBands);

        double[] prevBandLog = new double[numBands];
        var tRe = new double[fftTempoN];
        var tIm = new double[fftTempoN];
        var tWin = new double[fftTempoN];
        for (int i = 0; i < fftTempoN; i++) tWin[i] = 0.5 - 0.5 * Math.Cos(2.0 * Math.PI * i / (fftTempoN - 1));

        double totalSq = 0;
        double centroidSum = 0;
        double centroidWeight = 0;

        for (int f = 0; f < tempoFrames; f++)
        {
            int off = f * tempoHop;
            for (int i = 0; i < fftTempoN; i++)
            {
                float s = mono[off + i];
                if (i < tempoHop) totalSq += s * s;
                tRe[i] = s * tWin[i];
                tIm[i] = 0;
            }
            FftRadix2(tRe, tIm);

            double flux = 0;
            for (int b = 0; b < numBands; b++)
            {
                int k0 = Math.Clamp((int)Math.Floor(bandEdges[b] * fftTempoN / sampleRate), 1, fftTempoN / 2 - 1);
                int k1 = Math.Clamp((int)Math.Ceiling(bandEdges[b + 1] * fftTempoN / sampleRate), k0 + 1, fftTempoN / 2);
                double bandE = 0;
                for (int k = k0; k < k1; k++)
                {
                    double m = Math.Sqrt(tRe[k] * tRe[k] + tIm[k] * tIm[k]);
                    bandE += m;
                    double hz = (double)k * sampleRate / fftTempoN;
                    centroidSum += hz * m;
                    centroidWeight += m;
                }
                double logE = Math.Log(1.0 + bandE);
                flux += Math.Max(0.0, logE - prevBandLog[b]);
                prevBandLog[b] = logE;
            }
            fluxEnv[f] = flux;
        }

        // Normalize spectral flux locally (sliding adaptive mean subtraction)
        var normFlux = new double[fluxEnv.Length];
        double meanFlux = 0;
        for (int i = 0; i < fluxEnv.Length; i++)
        {
            int w0 = Math.Max(0, i - 16), w1 = Math.Min(fluxEnv.Length - 1, i + 16);
            double sum = 0;
            for (int j = w0; j <= w1; j++) sum += fluxEnv[j];
            double localAvg = sum / (w1 - w0 + 1);
            normFlux[i] = Math.Max(0.0, fluxEnv[i] - localAvg * 0.9);
            meanFlux += normFlux[i];
        }
        meanFlux /= Math.Max(1, normFlux.Length);

        // Comb scoring over candidate BPMs [55..195] step 0.5 BPM with log-normal 120 BPM (sigma=0.45) prior
        double bestBpm = 120.0;
        double bestBpmScore = -1.0;
        for (double cand = 55.0; cand <= 195.0; cand += 0.5)
        {
            double lag = 60.0 * frameRate / cand;
            int l1 = Math.Max(2, (int)Math.Round(lag));
            int l2 = l1 * 2;
            double ac = 0;
            int cnt = 0;
            for (int i = 0; i < normFlux.Length - l1; i++)
            {
                ac += normFlux[i] * normFlux[i + l1];
                if (i + l2 < normFlux.Length) ac += 0.5 * normFlux[i] * normFlux[i + l2];
                cnt++;
            }
            if (cnt <= 0) continue;
            double z = Math.Log(cand / 120.0) / 0.45;
            double prior = Math.Exp(-0.5 * z * z);
            double score = (ac / cnt) * prior;
            if (score > bestBpmScore) { bestBpmScore = score; bestBpm = cand; }
        }
        while (bestBpm < 70.0) bestBpm *= 2.0;
        while (bestBpm > 175.0) bestBpm /= 2.0;
        double bpm = Math.Round(bestBpm, 1);

        // Energy combining RMS loudness + brightness (spectral centroid) + onset density
        double rms = Math.Sqrt(totalSq / Math.Max(1, filled));
        double loudnessDb = rms > 1e-9 ? 20.0 * Math.Log10(rms) : -90.0;
        double eRms = Math.Clamp((loudnessDb + 28.0) / 18.0, 0.0, 1.0);
        double centroidHz = centroidWeight > 1e-9 ? centroidSum / centroidWeight : 1500.0;
        double eCent = Math.Clamp((centroidHz - 700.0) / 2800.0, 0.0, 1.0);
        double eOnset = Math.Clamp(meanFlux * 2.2, 0.0, 1.0);
        double energy = Math.Round(Math.Clamp(0.55 * eRms + 0.25 * eCent + 0.20 * eOnset, 0.05, 1.0), 2);

        // ---- Part 2: 8192-pt Parabolic-Peak 4-Harmonic Chromagram Key Detection ----
        const int fftKeyN = 8192;
        int keyHop = fftKeyN / 2;
        int keyFrames = Math.Max(0, (filled - fftKeyN) / keyHop + 1);
        double[] chroma = new double[12];
        double[] bass = new double[12];

        if (keyFrames > 0)
        {
            var re = new double[fftKeyN];
            var im = new double[fftKeyN];
            var mag = new double[fftKeyN / 2];
            var win = new double[fftKeyN];
            for (int i = 0; i < fftKeyN; i++)
                win[i] = 0.5 - 0.5 * Math.Cos(2.0 * Math.PI * i / (fftKeyN - 1));

            int kLo = Math.Max(2, (int)Math.Floor(45.0 * fftKeyN / sampleRate));
            int kHi = Math.Min(fftKeyN / 2 - 2, (int)Math.Ceiling(4000.0 * fftKeyN / sampleRate));
            int frameStep = Math.Max(1, keyFrames / 32);

            for (int f = 0; f < keyFrames; f += frameStep)
            {
                int baseIdx = f * keyHop;
                for (int i = 0; i < fftKeyN; i++)
                {
                    re[i] = mono[baseIdx + i] * win[i];
                    im[i] = 0;
                }
                FftRadix2(re, im);

                for (int k = 0; k < fftKeyN / 2; k++)
                    mag[k] = Math.Sqrt(re[k] * re[k] + im[k] * im[k]);

                for (int k = kLo; k < kHi; k++)
                {
                    double m = mag[k];
                    if (m < 1e-6 || m < mag[k - 1] || m < mag[k + 1]) continue; // local spectral peak

                    // Quadratic parabolic peak interpolation
                    double denom = mag[k - 1] - 2.0 * m + mag[k + 1];
                    double delta = Math.Abs(denom) > 1e-12 ? Math.Clamp(0.5 * (mag[k - 1] - mag[k + 1]) / denom, -0.5, 0.5) : 0.0;
                    double hz = (k + delta) * sampleRate / fftKeyN;
                    if (hz < 40.0 || hz > 4000.0) continue;

                    double wBase = Math.Sqrt(m);
                    // Assign sub-harmonic weights (fundamental + octaves below for up to 4 harmonics)
                    for (int h = 1; h <= 4; h++)
                    {
                        double f0 = hz / h;
                        if (f0 < 40.0) break;
                        double midi = 69.0 + 12.0 * Math.Log2(f0 / 440.0);
                        double hWeight = wBase * Math.Pow(0.6, h - 1);
                        SpreadPitchClass(chroma, midi, hWeight);
                        if (h == 1 && f0 < 240.0) SpreadPitchClass(bass, midi, hWeight);
                    }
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
