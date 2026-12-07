using System;
using NAudio.Wave;

namespace OmniTune.Audio.Dsp;

/// <summary>
/// High-precision polyphase Kaiser-windowed sinc resampler ported directly from ShadeTube's Resampler.cpp
/// (112+ taps, Kaiser beta = 7.86, cutoff = 0.95, ~80 dB stopband attenuation, zero per-read allocation).
/// </summary>
public sealed class KaiserResamplerSampleProvider : ISampleProvider
{
    private const int TableSteps = 1024;
    private const int BaseHalf = 56;
    private const int MaxHalf = 384;
    private const double Beta = 7.86;
    private const double Cutoff = 0.95;

    private readonly ISampleProvider _source;
    private readonly int _inRate;
    private readonly int _outRate;
    private readonly int _channels;
    private readonly int _half;
    private readonly float[] _kernel;
    private readonly float[] _coef;

    private float[] _buf = [];
    private int _bufFrames;
    private long _bufStart;
    private long _received;
    private long _nextOut;
    private float[] _inScratch = new float[8192];
    private bool _eos;

    public WaveFormat WaveFormat { get; }

    public KaiserResamplerSampleProvider(ISampleProvider source, int targetSampleRate)
    {
        _source = source ?? throw new ArgumentNullException(nameof(source));
        _inRate = source.WaveFormat.SampleRate;
        _outRate = targetSampleRate;
        _channels = source.WaveFormat.Channels;
        WaveFormat = WaveFormat.CreateIeeeFloatWaveFormat(targetSampleRate, _channels);

        if (_inRate == _outRate || _inRate <= 0 || _outRate <= 0)
        {
            _half = 0;
            _kernel = [];
            _coef = [];
            return;
        }

        double ratio = Math.Max(1.0, (double)_inRate / _outRate);
        _half = Math.Min(MaxHalf, (int)Math.Ceiling(BaseHalf * ratio));
        double fc = Cutoff * Math.Min(_inRate, _outRate) / _inRate;
        double i0b = BesselI0(Beta);

        int len = 2 * _half * TableSteps + 2;
        _kernel = new float[len];
        for (int u = 0; u < len; u++)
        {
            double x = (double)u / TableSteps - _half;
            double r = x / _half;
            if (Math.Abs(r) >= 1.0)
            {
                _kernel[u] = 0f;
                continue;
            }
            double t = Math.PI * fc * x;
            double sinc = Math.Abs(t) < 1e-9 ? 1.0 : Math.Sin(t) / t;
            _kernel[u] = (float)(fc * sinc * BesselI0(Beta * Math.Sqrt(1.0 - r * r)) / i0b);
        }

        _coef = new float[2 * _half];
        _buf = new float[Math.Max(16384, _half * 6) * _channels];
        Reset();
    }

    public void Reset()
    {
        _nextOut = 0;
        _received = 0;
        _eos = false;
        if (_half > 0)
        {
            Array.Clear(_buf, 0, _half * _channels);
            _bufFrames = _half;
            _bufStart = -_half;
        }
    }

    public int Read(float[] buffer, int offset, int count)
    {
        if (_half == 0)
            return _source.Read(buffer, offset, count);

        int framesWanted = count / _channels;
        int framesProduced = 0;
        int taps = 2 * _half;
        ulong inRate = (ulong)_inRate;
        ulong outRate = (ulong)_outRate;

        while (framesProduced < framesWanted)
        {
            ulong num = (ulong)_nextOut * inRate;
            long n = (long)(num / outRate);
            ulong frac = num % outRate;
            long bufEnd = _bufStart + _bufFrames;

            // Pull more input if we don't yet have frames up to n + _half
            if (!_eos && n + _half >= bufEnd)
            {
                int needFrames = (int)(n + _half - bufEnd) + 2048;
                int wantSamples = Math.Max(4096, needFrames * _channels);
                if (_inScratch.Length < wantSamples)
                    _inScratch = new float[wantSamples];

                int readSamples = _source.Read(_inScratch, 0, wantSamples);
                if (readSamples <= 0)
                {
                    _eos = true;
                    EnsureCapacity(_bufFrames + _half);
                    Array.Clear(_buf, _bufFrames * _channels, _half * _channels);
                    _bufFrames += _half;
                }
                else
                {
                    int gotFrames = readSamples / _channels;
                    EnsureCapacity(_bufFrames + gotFrames);
                    Array.Copy(_inScratch, 0, _buf, _bufFrames * _channels, gotFrames * _channels);
                    _bufFrames += gotFrames;
                    _received += gotFrames;
                }
                bufEnd = _bufStart + _bufFrames;
            }

            if (_eos ? n >= _received : n + _half >= bufEnd)
                break;

            double q = (1.0 - (double)frac / outRate) * TableSteps;
            int q0 = (int)q;
            float w = (float)(q - q0);
            if (q0 >= TableSteps)
            {
                q0 = TableSteps;
                w = 0f;
            }

            for (int i = 0; i < taps; i++)
            {
                int kIdx = i * TableSteps + q0;
                _coef[i] = _kernel[kIdx] + w * (_kernel[kIdx + 1] - _kernel[kIdx]);
            }

            int srcOffset = (int)(n - _half + 1 - _bufStart) * _channels;
            int dstIdx = offset + framesProduced * _channels;

            if (_channels == 2)
            {
                float l = 0f, r = 0f;
                for (int i = 0; i < taps; i++)
                {
                    float c = _coef[i];
                    int sIdx = srcOffset + 2 * i;
                    l += _buf[sIdx] * c;
                    r += _buf[sIdx + 1] * c;
                }
                buffer[dstIdx] = l;
                buffer[dstIdx + 1] = r;
            }
            else
            {
                for (int ch = 0; ch < _channels; ch++)
                {
                    float s = 0f;
                    for (int i = 0; i < taps; i++)
                        s += _buf[srcOffset + i * _channels + ch] * _coef[i];
                    buffer[dstIdx + ch] = s;
                }
            }

            _nextOut++;
            framesProduced++;

            // Drop already-consumed input frames in blocks so array shifts stay rare
            long needFrom = (long)(((ulong)_nextOut * inRate) / outRate) - _half + 1;
            long drop = needFrom - _bufStart;
            if (drop > 4096)
            {
                int dropInt = (int)drop;
                int keepFrames = _bufFrames - dropInt;
                if (keepFrames > 0)
                    Array.Copy(_buf, dropInt * _channels, _buf, 0, keepFrames * _channels);
                _bufFrames = Math.Max(0, keepFrames);
                _bufStart += dropInt;
            }
        }

        return framesProduced * _channels;
    }

    private static double BesselI0(double x)
    {
        double sum = 1.0, term = 1.0;
        double q = x * x / 4.0;
        for (int k = 1; k < 64; k++)
        {
            term *= q / (k * (double)k);
            sum += term;
            if (term < sum * 1e-12) break;
        }
        return sum;
    }

    private void EnsureCapacity(int frames)
    {
        int needed = frames * _channels;
        if (_buf.Length >= needed) return;
        int next = Math.Max(needed, _buf.Length * 2);
        Array.Resize(ref _buf, next);
    }
}
