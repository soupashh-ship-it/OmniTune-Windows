using System;
using System.Numerics;

namespace OmniTune.Audio.Dsp;

public sealed class SpeechProcessor
{
    private readonly BiquadFilter _highPass = new();
    private readonly BiquadFilter _presence = new();
    private readonly BiquadFilter _mudCut = new();

    private double _envSq;
    private double _grDb;
    private double _envCoef;
    private double _attackCoef;
    private double _releaseCoef;
    private float _makeupLinear = 1.0f;
    private int _sampleRate = 48000;

    // Look-ahead silence trimmer (matches ShadeTube SpeechDsp.cpp)
    private const float SilenceThresholdPeak = 0.008f; // ~ -42 dBFS
    private const double ChunkMs = 20.0;
    private const double KeepHeadMs = 150.0;
    private const double KeepTailMs = 150.0;

    private int _chunkFrames = 960;
    private int _keepHeadChunks = 8;
    private int _keepTailChunks = 8;
    private readonly List<float> _trimBuf = [];
    private readonly Queue<bool> _quietChunks = [];
    private float[] _pullScratch = new float[8192];
    private int _headFrames;
    private int _classifiedFrames;
    private int _keepLeftFrames;
    private int _quietRunChunks;

    public bool VoiceBoost { get; set; }
    public bool TrimSilence { get; set; }
    public long SilenceTrimmedMs { get; private set; }

    public void Configure(int sampleRate, bool voiceBoost, bool trimSilence)
    {
        VoiceBoost = voiceBoost;
        TrimSilence = trimSilence;
        int sr = Math.Max(8000, sampleRate);
        if (sr != _sampleRate || _envCoef == 0)
        {
            _sampleRate = sr;
            _highPass.SetHighPass(sr, 70.0, 0.7071);
            _mudCut.SetPeakingEq(sr, 300.0, 1.0, -2.5);
            _presence.SetPeakingEq(sr, 2800.0, 1.0, 3.5);

            _envCoef = Math.Exp(-1.0 / (0.010 * sr));
            _attackCoef = Math.Exp(-1.0 / (0.008 * sr));
            _releaseCoef = Math.Exp(-1.0 / (0.150 * sr));
            _makeupLinear = MathF.Pow(10f, 7.0f / 20.0f);

            _chunkFrames = Math.Max(1, (int)Math.Round(sr * ChunkMs / 1000.0));
            _keepHeadChunks = (int)Math.Ceiling(KeepHeadMs / ChunkMs);
            _keepTailChunks = Math.Max(1, (int)Math.Ceiling(KeepTailMs / ChunkMs));
            ResetTrimmer();
        }
    }

    public void ResetTrimmer()
    {
        _trimBuf.Clear();
        _quietChunks.Clear();
        _headFrames = 0;
        _classifiedFrames = 0;
        _keepLeftFrames = 0;
        _quietRunChunks = 0;
    }

    public void Process(Span<float> interleavedStereo)
    {
        if (!VoiceBoost || interleavedStereo.Length == 0) return;
        _highPass.ProcessStereo(interleavedStereo);
        _mudCut.ProcessStereo(interleavedStereo);
        _presence.ProcessStereo(interleavedStereo);

        const double thresholdDb = -24.0;
        const double kneeDb = 6.0;
        const double slope = 1.0 - 1.0 / 3.0; // 3:1 compression

        for (int i = 0; i + 1 < interleavedStereo.Length; i += 2)
        {
            double l = interleavedStereo[i];
            double r = interleavedStereo[i + 1];
            double m = Math.Max(l * l, r * r);
            _envSq = _envCoef * _envSq + (1.0 - _envCoef) * m;

            double levelDb = 10.0 * Math.Log10(_envSq * 2.0 + 1e-12);
            double over = levelDb - thresholdDb;
            double targetGr = 0.0;
            if (2.0 * over >= kneeDb)
                targetGr = slope * over;
            else if (2.0 * over > -kneeDb)
                targetGr = slope * (over + kneeDb * 0.5) * (over + kneeDb * 0.5) / (2.0 * kneeDb);

            double coef = targetGr > _grDb ? _attackCoef : _releaseCoef;
            _grDb = coef * _grDb + (1.0 - coef) * targetGr;
            float g = _makeupLinear * (float)Math.Pow(10.0, -_grDb / 20.0);

            interleavedStereo[i] = (float)(l * g);
            interleavedStereo[i + 1] = (float)(r * g);
        }
        if (_envSq < 1e-20) _envSq = 0.0;
    }

    /// <summary>
    /// Look-ahead stereo silence trimmer: keeps ~150 ms head/tail pauses and physically drops
    /// middle silent chunks so audio advances smoothly without dead air.
    /// </summary>
    public int ReadTrimmedSamples(
        Func<float[], int, int> pullSamples,
        Span<float> outStereoSamples,
        int desiredStereoSamples,
        out long droppedSamples,
        out bool inputEnded)
    {
        droppedSamples = 0;
        inputEnded = false;
        bool ended = false;

        int desiredFrames = desiredStereoSamples / 2;
        if (desiredFrames <= 0) return 0;

        int wantPullFrames = Math.Max(desiredFrames, _chunkFrames * (_keepTailChunks + 2));
        int producedFrames = 0;

        bool FillOnce()
        {
            int samplesNeeded = wantPullFrames * 2;
            if (_pullScratch.Length < samplesNeeded) _pullScratch = new float[samplesNeeded];
            int gotSamples = pullSamples(_pullScratch, samplesNeeded);
            if (gotSamples <= 0)
            {
                ended = true;
                return false;
            }
            for (int i = 0; i < gotSamples; i++)
                _trimBuf.Add(_pullScratch[i]);
            return true;
        }

        void ClassifyReadyChunks()
        {
            int totalFrames = _trimBuf.Count / 2;
            int decideFrame = _headFrames + _keepLeftFrames;
            while (decideFrame + _classifiedFrames + _chunkFrames <= totalFrames)
            {
                int startSample = (decideFrame + _classifiedFrames) * 2;
                int chunkSamples = _chunkFrames * 2;
                float peak = 0f;
                for (int i = 0; i < chunkSamples; i++)
                {
                    float a = Math.Abs(_trimBuf[startSample + i]);
                    if (a > peak) peak = a;
                }
                _quietChunks.Enqueue(peak < SilenceThresholdPeak);
                _classifiedFrames += _chunkFrames;
            }
        }

        void KeepNextChunk()
        {
            _quietChunks.Dequeue();
            _classifiedFrames -= _chunkFrames;
            _keepLeftFrames += _chunkFrames;
        }

        int HeldFrames() => (_trimBuf.Count / 2) - _headFrames;

        while (producedFrames < desiredFrames)
        {
            if (_keepLeftFrames > 0)
            {
                int k = Math.Min(_keepLeftFrames, desiredFrames - producedFrames);
                int srcStart = _headFrames * 2;
                int dstStart = producedFrames * 2;
                for (int i = 0; i < k * 2; i++)
                    outStereoSamples[dstStart + i] = _trimBuf[srcStart + i];
                _headFrames += k;
                _keepLeftFrames -= k;
                producedFrames += k;
                continue;
            }

            ClassifyReadyChunks();

            if (_quietChunks.Count == 0)
            {
                if (!ended && FillOnce()) continue;
                int rem = HeldFrames();
                if (ended && rem > 0)
                {
                    _keepLeftFrames = rem;
                    _quietChunks.Clear();
                    _classifiedFrames = 0;
                    _quietRunChunks = 0;
                    continue;
                }
                break;
            }

            bool frontQuiet = _quietChunks.Peek();
            if (!frontQuiet)
            {
                _quietRunChunks = 0;
                KeepNextChunk();
                continue;
            }

            if (_quietRunChunks < _keepHeadChunks)
            {
                _quietRunChunks++;
                KeepNextChunk();
                continue;
            }

            while (_quietChunks.Count < 1 + _keepTailChunks && !ended)
            {
                if (!FillOnce()) break;
                ClassifyReadyChunks();
            }

            if (_quietChunks.Count < 1 + _keepTailChunks)
            {
                if (ended)
                {
                    _quietRunChunks++;
                    KeepNextChunk();
                    continue;
                }
                break;
            }

            bool restAllQuiet = true;
            int idx = 0;
            foreach (bool q in _quietChunks)
            {
                if (idx >= 1 && idx <= _keepTailChunks && !q)
                {
                    restAllQuiet = false;
                    break;
                }
                idx++;
                if (idx > _keepTailChunks) break;
            }

            _quietRunChunks++;
            if (!restAllQuiet)
            {
                KeepNextChunk();
                continue;
            }

            // Middle of a long pause: physically drop the chunk from queue.
            _quietChunks.Dequeue();
            _classifiedFrames -= _chunkFrames;
            _headFrames += _chunkFrames;
            droppedSamples += _chunkFrames * 2L;
            SilenceTrimmedMs += (long)Math.Round(_chunkFrames * 1000.0 / _sampleRate);
        }

        inputEnded = ended;

        if (_headFrames >= 8192 || (_headFrames > 0 && _headFrames * 2 >= _trimBuf.Count / 2))
        {
            _trimBuf.RemoveRange(0, _headFrames * 2);
            _headFrames = 0;
        }

        return producedFrames * 2;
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
