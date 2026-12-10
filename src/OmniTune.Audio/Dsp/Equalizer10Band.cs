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

    public void SetLowPass(double sampleRate, double freq, double q = 0.7071)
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

        _b0 = ((1.0 - cosW0) * 0.5) / a0;
        _b1 = (1.0 - cosW0) / a0;
        _b2 = ((1.0 - cosW0) * 0.5) / a0;
        _a1 = (-2.0 * cosW0) / a0;
        _a2 = (1.0 - alpha) / a0;
    }

    public double EvaluateMagnitudeSquared(double freq, double sampleRate)
    {
        if (_b0 == 1 && _b1 == 0 && _b2 == 0 && _a1 == 0 && _a2 == 0) return 1.0;
        double w = 2.0 * Math.PI * freq / Math.Max(8000.0, sampleRate);
        double c1 = Math.Cos(w), s1 = Math.Sin(w);
        double c2 = Math.Cos(2.0 * w), s2 = Math.Sin(2.0 * w);
        double numR = _b0 + _b1 * c1 + _b2 * c2;
        double numI = -(_b1 * s1 + _b2 * s2);
        double denR = 1.0 + _a1 * c1 + _a2 * c2;
        double denI = -(_a1 * s1 + _a2 * s2);
        double denMag = denR * denR + denI * denI;
        return denMag > 1e-30 ? (numR * numR + numI * numI) / denMag : 1.0;
    }

    public void ProcessStereo(Span<float> interleaved, char channel = 'A')
    {
        if (_b0 == 1 && _b1 == 0 && _b2 == 0 && _a1 == 0 && _a2 == 0) return;
        bool doL = channel != 'R';
        bool doR = channel != 'L';
        for (int i = 0; i + 1 < interleaved.Length; i += 2)
        {
            if (doL)
            {
                double xL = interleaved[i];
                double yL = _b0 * xL + _z1L;
                _z1L = _b1 * xL - _a1 * yL + _z2L;
                _z2L = _b2 * xL - _a2 * yL;
                if (Math.Abs(_z1L) < 1e-20) _z1L = 0;
                if (Math.Abs(_z2L) < 1e-20) _z2L = 0;
                interleaved[i] = (float)yL;
            }
            if (doR)
            {
                double xR = interleaved[i + 1];
                double yR = _b0 * xR + _z1R;
                _z1R = _b1 * xR - _a1 * yR + _z2R;
                _z2R = _b2 * xR - _a2 * yR;
                if (Math.Abs(_z1R) < 1e-20) _z1R = 0;
                if (Math.Abs(_z2R) < 1e-20) _z2R = 0;
                interleaved[i + 1] = (float)yR;
            }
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
    private double _autoHeadroomDb;
    private int _sampleRate = 48000;
    private bool _enabled;

    public double AutoHeadroomDb => _autoHeadroomDb;

    public Equalizer10Band()
    {
        for (int i = 0; i < 10; i++) _filters[i] = new BiquadFilter();
    }

    public static double ComputeHeadroomDb(IReadOnlyList<float> gainsDb, int sampleRate = 48000)
    {
        var temp = new BiquadFilter[10];
        for (int i = 0; i < 10; i++)
        {
            temp[i] = new BiquadFilter();
            double g = i < gainsDb.Count ? Math.Clamp(gainsDb[i], -12f, 12f) : 0;
            temp[i].SetPeakingEq(sampleRate, BandsHz[i], 1.41, g);
        }

        double maxDb = 0.0;
        // 1/12-octave sweep from 20 Hz to 20 kHz (~120 points) matching ShadeTube eqHeadroomDb()
        for (double f = 20.0; f <= 20000.0; f *= Math.Pow(2.0, 1.0 / 12.0))
        {
            double magSq = 1.0;
            for (int i = 0; i < 10; i++)
                magSq *= temp[i].EvaluateMagnitudeSquared(f, sampleRate);
            double db = 10.0 * Math.Log10(Math.Max(1e-12, magSq));
            if (db > maxDb) maxDb = db;
        }
        return -maxDb;
    }

    public double EvaluateResponseDb(double freqHz, float userPreampDb, bool autoHeadroom = true)
    {
        double magSq = 1.0;
        for (int i = 0; i < 10; i++)
            magSq *= _filters[i].EvaluateMagnitudeSquared(freqHz, _sampleRate);
        double db = 10.0 * Math.Log10(Math.Max(1e-12, magSq));
        return db + Math.Clamp(userPreampDb, -15f, 15f) + (autoHeadroom ? _autoHeadroomDb : 0.0);
    }

    public void Configure(bool enabled, IReadOnlyList<float> gainsDb, float preampDb, int sampleRate)
    {
        _enabled = enabled;
        _sampleRate = Math.Max(8000, sampleRate);
        for (int i = 0; i < 10; i++)
        {
            double g = i < gainsDb.Count ? Math.Clamp(gainsDb[i], -12f, 12f) : 0;
            _filters[i].SetPeakingEq(_sampleRate, BandsHz[i], 1.41, g);
        }
        _autoHeadroomDb = ComputeHeadroomDb(gainsDb, _sampleRate);
        double totalPreamp = Math.Clamp(preampDb, -15f, 15f) + _autoHeadroomDb;
        _preampGain = (float)Math.Pow(10.0, totalPreamp / 20.0);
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
