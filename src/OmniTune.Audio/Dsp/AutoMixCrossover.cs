using System;

namespace OmniTune.Audio.Dsp;

/// <summary>
/// Two-way 4th-order Linkwitz-Riley crossover (160 Hz) + quarter-power bass-swap DJ mixer
/// ported from ShadeTube's AutoMix.cpp. Low + High reconstructs flat allpass response.
/// </summary>
public sealed class LinkwitzRileyCrossover
{
    private const double CrossoverHz = 160.0;
    private double _lpB0 = 1, _lpB1, _lpB2, _lpA1, _lpA2;
    private double _hpB0 = 1, _hpB1, _hpB2, _hpA1, _hpA2;
    private readonly double[] _z = new double[2 * 8]; // 2 channels x 4 biquad stages x 2 states
    private int _rate;

    public void Configure(int sampleRate)
    {
        if (sampleRate == _rate && sampleRate > 0) return;
        _rate = Math.Max(8000, sampleRate);
        double w = 2.0 * Math.PI * CrossoverHz / _rate;
        double cw = Math.Cos(w);
        double alpha = Math.Sin(w) / Math.Sqrt(2.0); // Butterworth Q = 1/sqrt(2); cascaded twice = LR4
        double a0 = 1.0 + alpha;

        _lpB0 = (1.0 - cw) / 2.0 / a0;
        _lpB1 = (1.0 - cw) / a0;
        _lpB2 = (1.0 - cw) / 2.0 / a0;
        _lpA1 = -2.0 * cw / a0;
        _lpA2 = (1.0 - alpha) / a0;

        _hpB0 = (1.0 + cw) / 2.0 / a0;
        _hpB1 = -(1.0 + cw) / a0;
        _hpB2 = (1.0 + cw) / 2.0 / a0;
        _hpA1 = -2.0 * cw / a0;
        _hpA2 = (1.0 - alpha) / a0;

        Reset();
    }

    public void Reset() => Array.Clear(_z);

    public void SplitStereo(float inL, float inR, out float loL, out float loR, out float hiL, out float hiR)
    {
        loL = (float)Stage(_lpB0, _lpB1, _lpB2, _lpA1, _lpA2, 2, Stage(_lpB0, _lpB1, _lpB2, _lpA1, _lpA2, 0, inL));
        hiL = (float)Stage(_hpB0, _hpB1, _hpB2, _hpA1, _hpA2, 6, Stage(_hpB0, _hpB1, _hpB2, _hpA1, _hpA2, 4, inL));
        loR = (float)Stage(_lpB0, _lpB1, _lpB2, _lpA1, _lpA2, 10, Stage(_lpB0, _lpB1, _lpB2, _lpA1, _lpA2, 8, inR));
        hiR = (float)Stage(_hpB0, _hpB1, _hpB2, _hpA1, _hpA2, 14, Stage(_hpB0, _hpB1, _hpB2, _hpA1, _hpA2, 12, inR));
    }

    private double Stage(double b0, double b1, double b2, double a1, double a2, int zIdx, double x)
    {
        double y = b0 * x + _z[zIdx];
        _z[zIdx] = b1 * x - a1 * y + _z[zIdx + 1];
        _z[zIdx + 1] = b2 * x - a2 * y;
        return y;
    }
}

public sealed class AutoMixBassSwapMixer
{
    private readonly LinkwitzRileyCrossover _outX = new();
    private readonly LinkwitzRileyCrossover _inX = new();

    public void Reset(int sampleRate)
    {
        _outX.Configure(sampleRate);
        _inX.Configure(sampleRate);
    }

    /// <summary>
    /// Mixes stereo incoming and outgoing buffers over [progressSamples .. totalSamples) using
    /// Linkwitz-Riley 160 Hz bass swap at the midpoint window (25% -> 75% around the drop).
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

        // Swap bass over a tight quarter-power window centered at midpoint (0.42 .. 0.58) while highs cross smoothly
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
