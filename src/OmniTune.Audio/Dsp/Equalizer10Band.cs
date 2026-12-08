using System;
using System.Collections.Generic;

namespace OmniTune.Audio.Dsp;

public sealed class BiquadFilter
{
    private double _b0 = 1, _b1, _b2, _a1, _a2;
    private double _z1L, _z2L, _z1R, _z2R;

    public void SetPeakingEq(double sampleRate, double freq, double q, double gainDb)
    {
        if (Math.Abs(gainDb) < 0.01 || freq >= sampleRate * 0.49)
        {
            _b0 = 1; _b1 = 0; _b2 = 0; _a1 = 0; _a2 = 0;
            return;
        }
        double a = Math.Pow(10.0, gainDb / 40.0);
        double w0 = 2.0 * Math.PI * freq / sampleRate;
        double cosW0 = Math.Cos(w0);
        double alpha = Math.Sin(w0) / (2.0 * q);
        double a0 = 1.0 + alpha / a;

        _b0 = (1.0 + alpha * a) / a0;
        _b1 = (-2.0 * cosW0) / a0;
        _b2 = (1.0 - alpha * a) / a0;
        _a1 = (-2.0 * cosW0) / a0;
        _a2 = (1.0 - alpha / a) / a0;
    }

    public void SetLowShelf(double sampleRate, double freq, double q, double gainDb)
    {
        double a = Math.Pow(10.0, gainDb / 40.0);
        double w0 = 2.0 * Math.PI * freq / sampleRate;
        double cosW0 = Math.Cos(w0);
        double alpha = Math.Sin(w0) / (2.0 * q);
        double twoSqrtAAlpha = 2.0 * Math.Sqrt(a) * alpha;
        double a0 = (a + 1) + (a - 1) * cosW0 + twoSqrtAAlpha;

        _b0 = (a * ((a + 1) - (a - 1) * cosW0 + twoSqrtAAlpha)) / a0;
        _b1 = (2 * a * ((a - 1) - (a + 1) * cosW0)) / a0;
        _b2 = (a * ((a + 1) - (a - 1) * cosW0 - twoSqrtAAlpha)) / a0;
        _a1 = (-2 * ((a - 1) + (a + 1) * cosW0)) / a0;
        _a2 = ((a + 1) + (a - 1) * cosW0 - twoSqrtAAlpha) / a0;
    }

    public void SetHighShelf(double sampleRate, double freq, double q, double gainDb)
    {
        double a = Math.Pow(10.0, gainDb / 40.0);
        double w0 = 2.0 * Math.PI * freq / sampleRate;
        double cosW0 = Math.Cos(w0);
        double alpha = Math.Sin(w0) / (2.0 * q);
        double twoSqrtAAlpha = 2.0 * Math.Sqrt(a) * alpha;
        double a0 = (a + 1) - (a - 1) * cosW0 + twoSqrtAAlpha;

        _b0 = (a * ((a + 1) + (a - 1) * cosW0 + twoSqrtAAlpha)) / a0;
        _b1 = (-2 * a * ((a - 1) + (a + 1) * cosW0)) / a0;
        _b2 = (a * ((a + 1) + (a - 1) * cosW0 - twoSqrtAAlpha)) / a0;
        _a1 = (2 * ((a - 1) - (a + 1) * cosW0)) / a0;
        _a2 = ((a + 1) - (a - 1) * cosW0 - twoSqrtAAlpha) / a0;
    }

    public void SetHighPass(double sampleRate, double freq, double q = 0.7071)
    {
        if (freq <= 0 || freq >= sampleRate * 0.49)
        {
            _b0 = 1; _b1 = 0; _b2 = 0; _a1 = 0; _a2 = 0;
            return;
        }
        double w0 = 2.0 * Math.PI * freq / sampleRate;
        double cosW0 = Math.Cos(w0);
        double alpha = Math.Sin(w0) / (2.0 * q);
        double a0 = 1.0 + alpha;

        _b0 = ((1.0 + cosW0) * 0.5) / a0;
        _b1 = -(1.0 + cosW0) / a0;
        _b2 = ((1.0 + cosW0) * 0.5) / a0;
        _a1 = (-2.0 * cosW0) / a0;
        _a2 = (1.0 - alpha) / a0;
    }

    public void ProcessStereo(Span<float> interleaved)
    {
        if (_b0 == 1 && _b1 == 0 && _b2 == 0 && _a1 == 0 && _a2 == 0) return;
        for (int i = 0; i + 1 < interleaved.Length; i += 2)
        {
            double xL = interleaved[i];
            double yL = _b0 * xL + _z1L;
            _z1L = _b1 * xL - _a1 * yL + _z2L;
            _z2L = _b2 * xL - _a2 * yL;
            interleaved[i] = (float)yL;

            double xR = interleaved[i + 1];
            double yR = _b0 * xR + _z1R;
            _z1R = _b1 * xR - _a1 * yR + _z2R;
            _z2R = _b2 * xR - _a2 * yR;
            interleaved[i + 1] = (float)yR;
        }
    }

    public void Reset() => _z1L = _z2L = _z1R = _z2R = 0;
}

public sealed class Equalizer10Band
{
    public static readonly double[] BandsHz = [31, 62, 125, 250, 500, 1000, 2000, 4000, 8000, 16000];

    public static readonly IReadOnlyDictionary<string, float[]> Presets = new Dictionary<string, float[]>
    {
        ["flat"] = [0, 0, 0, 0, 0, 0, 0, 0, 0, 0],
        ["acoustic"] = [4, 4, 3, 1, 2, 2, 3, 4, 3, 2],
        ["bass_booster"] = [6, 5, 4, 2, 0, 0, 0, 0, 0, 0],
        ["bass_reducer"] = [-6, -5, -4, -2, 0, 0, 0, 0, 0, 0],
        ["classical"] = [4, 3, 2, 1, -1, -1, 0, 2, 3, 4],
        ["dance"] = [5, 4, 2, 0, 0, -2, -1, 2, 4, 4],
        ["deep"] = [5, 4, 2, 1, 3, 2, 1, -2, -3, -4],
        ["electronic"] = [5, 4, 1, 0, -2, 2, 1, 2, 4, 5],
        ["hip_hop"] = [5, 4, 1, 3, -1, -1, 1, -1, 2, 3],
        ["jazz"] = [4, 3, 1, 2, -2, -2, 0, 2, 3, 4],
        ["latin"] = [4, 3, 0, 0, -2, -2, -2, 1, 3, 4],
        ["loudness"] = [5, 4, 0, 0, -2, 0, -1, -3, 4, 2],
        ["lounge"] = [-3, -1, 0, 2, 4, 2, 0, -1, 2, 1],
        ["piano"] = [3, 2, 0, 2, 3, 1, 3, 4, 3, 2],
        ["pop"] = [-2, -1, 0, 2, 4, 4, 2, 0, -1, -2],
        ["rnb"] = [3, 6, 4, 1, -2, -1, 2, 2, 3, 4],
        ["rock"] = [5, 4, 2, 1, -1, -1, 1, 3, 4, 4],
        ["small_speakers"] = [5, 4, 3, 2, 1, 0, -1, -2, -3, -4],
        ["spoken_word"] = [-4, -2, 0, 1, 4, 5, 4, 2, 0, -3],
        ["treble_booster"] = [0, 0, 0, 0, 0, 1, 2, 4, 5, 6],
        ["treble_reducer"] = [0, 0, 0, 0, 0, -1, -2, -4, -5, -6],
        ["vocal_booster"] = [-2, -3, -2, 1, 4, 5, 4, 2, 0, -2]
    };

    private readonly BiquadFilter[] _filters = new BiquadFilter[10];
    private float _preampGain = 1.0f;
    private int _sampleRate = 48000;
    private bool _enabled;

    public Equalizer10Band()
    {
        for (int i = 0; i < 10; i++) _filters[i] = new BiquadFilter();
    }

    public void Configure(bool enabled, IReadOnlyList<float> gainsDb, float preampDb, int sampleRate)
    {
        _enabled = enabled;
        _sampleRate = Math.Max(8000, sampleRate);
        _preampGain = (float)Math.Pow(10.0, Math.Clamp(preampDb, -15f, 15f) / 20.0);
        for (int i = 0; i < 10; i++)
        {
            double g = i < gainsDb.Count ? Math.Clamp(gainsDb[i], -12f, 12f) : 0;
            _filters[i].SetPeakingEq(_sampleRate, BandsHz[i], 1.41, g);
        }
    }

    public void Process(Span<float> interleavedStereo)
    {
        if (!_enabled) return;
        if (Math.Abs(_preampGain - 1.0f) > 0.001f)
        {
            for (int i = 0; i < interleavedStereo.Length; i++)
                interleavedStereo[i] *= _preampGain;
        }
        for (int i = 0; i < 10; i++)
            _filters[i].ProcessStereo(interleavedStereo);
    }

    public void Reset()
    {
        foreach (var f in _filters) f.Reset();
    }
}
