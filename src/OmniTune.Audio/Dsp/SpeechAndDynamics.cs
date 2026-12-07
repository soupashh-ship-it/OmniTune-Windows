using System;
using System.Numerics;

namespace OmniTune.Audio.Dsp;

public sealed class SpeechProcessor
{
    private readonly BiquadFilter _highPass = new();
    private readonly BiquadFilter _presence = new();
    private float _compEnv;
    public bool VoiceBoost { get; set; }
    public bool TrimSilence { get; set; }
    public long SilenceTrimmedMs { get; private set; }

    public void Configure(int sampleRate, bool voiceBoost, bool trimSilence)
    {
        VoiceBoost = voiceBoost;
        TrimSilence = trimSilence;
        _highPass.SetLowShelf(sampleRate, 110, 0.7, -5.0);
        _presence.SetPeakingEq(sampleRate, 2800, 1.1, 4.5);
    }

    public void Process(Span<float> interleavedStereo)
    {
        if (!VoiceBoost) return;
        _highPass.ProcessStereo(interleavedStereo);
        _presence.ProcessStereo(interleavedStereo);
        for (int i = 0; i < interleavedStereo.Length; i += 2)
        {
            float peak = Math.Max(Math.Abs(interleavedStereo[i]), Math.Abs(interleavedStereo[i + 1]));
            _compEnv = _compEnv * 0.995f + peak * 0.005f;
            float gain = _compEnv > 0.25f ? 0.25f / _compEnv : 1.25f;
            gain = Math.Clamp(gain, 0.5f, 1.4f);
            interleavedStereo[i] *= gain;
            interleavedStereo[i + 1] *= gain;
        }
    }

    public bool ShouldSkipSilenceBlock(ReadOnlySpan<float> interleavedStereo, int sampleRate)
    {
        if (!TrimSilence || interleavedStereo.Length == 0) return false;
        double sumSq = 0;
        for (int i = 0; i < interleavedStereo.Length; i++)
            sumSq += interleavedStereo[i] * interleavedStereo[i];
        double rms = Math.Sqrt(sumSq / interleavedStereo.Length);
        if (rms < 0.006) // ~ -44 dBFS silence threshold
        {
            SilenceTrimmedMs += (long)((interleavedStereo.Length / 2.0) * 1000.0 / sampleRate);
            return true;
        }
        return false;
    }
}

public sealed class LookAheadLimiter
{
    private float _env;

    public void Process(Span<float> interleavedStereo, float gainLinear = 1.0f)
    {
        const float ceiling = 0.944f; // -0.5 dBFS
        for (int i = 0; i < interleavedStereo.Length; i++)
        {
            float s = interleavedStereo[i] * gainLinear;
            float abs = Math.Abs(s);
            _env = abs > _env ? _env * 0.85f + abs * 0.15f : _env * 0.999f + abs * 0.001f;
            float limitGain = _env > ceiling ? ceiling / _env : 1.0f;
            interleavedStereo[i] = Math.Clamp(s * limitGain, -0.99f, 0.99f);
        }
    }
}

public sealed class SpectrumAndWaveTap
{
    private const int FftSize = 1024;
    private readonly float[] _ring = new float[FftSize];
    private int _writePos;
    private readonly Complex[] _fftBuf = new Complex[FftSize];
    private readonly float[] _window = new float[FftSize];
    private readonly object _lock = new();

    public SpectrumAndWaveTap()
    {
        for (int i = 0; i < FftSize; i++)
            _window[i] = (float)(0.5 * (1.0 - Math.Cos(2.0 * Math.PI * i / (FftSize - 1))));
    }

    public void PushStereo(ReadOnlySpan<float> interleavedStereo)
    {
        lock (_lock)
        {
            for (int i = 0; i + 1 < interleavedStereo.Length; i += 2)
            {
                _ring[_writePos] = (interleavedStereo[i] + interleavedStereo[i + 1]) * 0.5f;
                _writePos = (_writePos + 1) & (FftSize - 1);
            }
        }
    }

    public void ReadWaveform(Span<float> destination)
    {
        lock (_lock)
        {
            int count = Math.Min(destination.Length, FftSize);
            int start = (_writePos - count + FftSize) & (FftSize - 1);
            for (int i = 0; i < count; i++)
                destination[i] = _ring[(start + i) & (FftSize - 1)];
        }
    }

    public void ReadSpectrumBands(Span<float> bands)
    {
        lock (_lock)
        {
            for (int i = 0; i < FftSize; i++)
            {
                float sample = _ring[(_writePos + i) & (FftSize - 1)] * _window[i];
                _fftBuf[i] = new Complex(sample, 0);
            }
        }
        FftInPlace(_fftBuf);

        int half = FftSize / 2;
        int nBands = bands.Length;
        for (int b = 0; b < nBands; b++)
        {
            double t0 = (double)b / nBands;
            double t1 = (double)(b + 1) / nBands;
            int bin0 = Math.Clamp((int)Math.Pow(half, t0), 1, half - 1);
            int bin1 = Math.Clamp((int)Math.Pow(half, t1), bin0 + 1, half);
            double sum = 0;
            for (int k = bin0; k < bin1; k++)
                sum += _fftBuf[k].Magnitude;
            double avg = sum / Math.Max(1, bin1 - bin0);
            double db = 20.0 * Math.Log10(avg / (FftSize * 0.25) + 1e-6);
            float norm = (float)Math.Clamp((db + 64.0) / 60.0, 0.0, 1.0);
            bands[b] = norm;
        }
    }

    private static void FftInPlace(Complex[] buffer)
    {
        int n = buffer.Length;
        for (int i = 1, j = 0; i < n; i++)
        {
            int bit = n >> 1;
            for (; (j & bit) != 0; bit >>= 1) j ^= bit;
            j ^= bit;
            if (i < j) (buffer[i], buffer[j]) = (buffer[j], buffer[i]);
        }
        for (int len = 2; len <= n; len <<= 1)
        {
            double ang = -2.0 * Math.PI / len;
            var wlen = new Complex(Math.Cos(ang), Math.Sin(ang));
            for (int i = 0; i < n; i += len)
            {
                var w = Complex.One;
                for (int j = 0; j < len / 2; j++)
                {
                    var u = buffer[i + j];
                    var v = buffer[i + j + len / 2] * w;
                    buffer[i + j] = u + v;
                    buffer[i + j + len / 2] = u - v;
                    w *= wlen;
                }
            }
        }
    }
}
