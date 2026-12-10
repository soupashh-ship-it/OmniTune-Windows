using System;
using System.Collections.Generic;
using System.Diagnostics;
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

/// <summary>
/// True 5ms circular look-ahead brickwall peak limiter with linked stereo peak monotonic deque,
/// 150ms linear release, 5ms box-filter gain smoothing, and -0.3 dBFS (0.966) ceiling.
/// </summary>
public sealed class LookAheadLimiter
{
    public const float CeilingLinear = 0.966051f; // -0.3 dBFS
    private int _sampleRate = 48000;
    private int _lookAheadFrames = 240; // 5 ms @ 48 kHz
    private float[] _delayBuf = new float[240 * 2];
    private int _delayWritePos;

    private float[] _peakHist = new float[240];
    private readonly LinkedList<(int Index, float Value)> _peakDeque = new();
    private int _histCursor;

    private float[] _smoothRing = new float[240];
    private int _smoothPos;
    private double _smoothSum = 240.0;

    private float _releaseEnv;
    private float _releasePerFrame;

    public int LatencyFrames => _lookAheadFrames;

    public LookAheadLimiter(int sampleRate = 48000)
    {
        Configure(sampleRate);
    }

    public void Configure(int sampleRate)
    {
        int sr = Math.Clamp(sampleRate, 8000, 384000);
        if (sr == _sampleRate && _delayBuf.Length == _lookAheadFrames * 2) return;
        _sampleRate = sr;
        _lookAheadFrames = Math.Max(16, (int)Math.Round(sr * 0.005));
        _delayBuf = new float[_lookAheadFrames * 2];
        _peakHist = new float[_lookAheadFrames];
        _smoothRing = new float[_lookAheadFrames];
        _releasePerFrame = 1.0f / Math.Max(1.0f, sr * 0.150f);
        Reset();
    }

    public void Reset()
    {
        Array.Clear(_delayBuf);
        Array.Clear(_peakHist);
        _peakDeque.Clear();
        _delayWritePos = 0;
        _histCursor = 0;
        Array.Fill(_smoothRing, 1.0f);
        _smoothPos = 0;
        _smoothSum = _lookAheadFrames;
        _releaseEnv = 0f;
    }

    public void Process(Span<float> interleavedStereo, float gainLinear = 1.0f, int sampleRate = 48000)
    {
        Configure(sampleRate);
        int frames = interleavedStereo.Length / 2;
        if (frames <= 0) return;

        for (int f = 0; f < frames; f++)
        {
            int idx = f * 2;
            float inL = interleavedStereo[idx] * gainLinear;
            float inR = interleavedStereo[idx + 1] * gainLinear;

            // Push incoming frame into circular 5ms delay buffer, pop oldest delayed frame
            int dIdx = _delayWritePos * 2;
            float outL = _delayBuf[dIdx];
            float outR = _delayBuf[dIdx + 1];
            _delayBuf[dIdx] = inL;
            _delayBuf[dIdx + 1] = inR;
            _delayWritePos = (_delayWritePos + 1) % _lookAheadFrames;

            // Track sliding window max peak via monotonic deque
            float linkedPeak = Math.Max(Math.Abs(inL), Math.Abs(inR));
            int seq = _histCursor++;
            int dropSeq = seq - _lookAheadFrames;
            while (_peakDeque.First != null && _peakDeque.First.Value.Index <= dropSeq)
                _peakDeque.RemoveFirst();
            while (_peakDeque.Last != null && _peakDeque.Last.Value.Value <= linkedPeak)
                _peakDeque.RemoveLast();
            _peakDeque.AddLast((seq, linkedPeak));

            float windowPeak = _peakDeque.First!.Value.Value;

            // Instant attack to future window peak, 150 ms linear release
            _releaseEnv = windowPeak >= _releaseEnv
                ? windowPeak
                : Math.Max(windowPeak, _releaseEnv - _releasePerFrame);

            float rawGain = _releaseEnv > CeilingLinear ? CeilingLinear / _releaseEnv : 1.0f;

            // 5 ms box-filter smoothing of target gain
            _smoothSum -= _smoothRing[_smoothPos];
            _smoothRing[_smoothPos] = rawGain;
            _smoothSum += rawGain;
            _smoothPos = (_smoothPos + 1) % _lookAheadFrames;

            float smoothGain = Math.Min(rawGain, (float)(_smoothSum / _lookAheadFrames));
            interleavedStereo[idx] = Math.Clamp(outL * smoothGain, -CeilingLinear, CeilingLinear);
            interleavedStereo[idx + 1] = Math.Clamp(outR * smoothGain, -CeilingLinear, CeilingLinear);
        }
    }
}

/// <summary>
/// 2048-pt Hann FFT spectrum tap over 30 Hz..16 kHz log-spaced bands, -70..-10 dBFS,
/// with asymmetric 25 ms attack / 180 ms decay exponential smoothing.
/// </summary>
public sealed class SpectrumAndWaveTap
{
    private const int FftSize = 2048;
    private readonly float[] _ring = new float[FftSize];
    private int _writePos;
    private int _sampleRate = 48000;
    private readonly Complex[] _fftBuf = new Complex[FftSize];
    private readonly float[] _window = new float[FftSize];
    private float[] _smoothed = [];
    private long _lastSpecTicks = Stopwatch.GetTimestamp();
    private readonly object _lock = new();

    public SpectrumAndWaveTap()
    {
        for (int i = 0; i < FftSize; i++)
            _window[i] = (float)(0.5 * (1.0 - Math.Cos(2.0 * Math.PI * i / (FftSize - 1))));
    }

    public void SetSampleRate(int sampleRate) => Volatile.Write(ref _sampleRate, Math.Clamp(sampleRate, 8000, 384000));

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
        int sr = Volatile.Read(ref _sampleRate);
        lock (_lock)
        {
            for (int i = 0; i < FftSize; i++)
            {
                float sample = _ring[(_writePos + i) & (FftSize - 1)] * _window[i];
                _fftBuf[i] = new Complex(sample, 0);
            }
        }
        FftInPlace(_fftBuf);

        long now = Stopwatch.GetTimestamp();
        double dtSec = Math.Clamp((double)(now - Interlocked.Exchange(ref _lastSpecTicks, now)) / Math.Max(1, Stopwatch.Frequency), 0.001, 0.25);
        double atkAlpha = 1.0 - Math.Exp(-dtSec / 0.025); // 25 ms attack
        double decAlpha = 1.0 - Math.Exp(-dtSec / 0.180); // 180 ms decay

        int half = FftSize / 2;
        int nBands = bands.Length;
        if (_smoothed.Length != nBands) _smoothed = new float[nBands];

        const double fMin = 30.0;
        double fMax = Math.Min(16000.0, sr * 0.48);

        for (int b = 0; b < nBands; b++)
        {
            double f0 = fMin * Math.Pow(fMax / fMin, (double)b / nBands);
            double f1 = fMin * Math.Pow(fMax / fMin, (double)(b + 1) / nBands);
            int bin0 = Math.Clamp((int)Math.Floor(f0 * FftSize / sr), 1, half - 1);
            int bin1 = Math.Clamp((int)Math.Ceiling(f1 * FftSize / sr), bin0 + 1, half);

            double peak = 0;
            for (int k = bin0; k < bin1; k++)
            {
                double mag = _fftBuf[k].Magnitude;
                if (mag > peak) peak = mag;
            }
            double db = 20.0 * Math.Log10(peak / (FftSize * 0.25) + 1e-7);
            float target = (float)Math.Clamp((db + 70.0) / 60.0, 0.0, 1.0); // -70..-10 dBFS
            double alpha = target > _smoothed[b] ? atkAlpha : decAlpha;
            _smoothed[b] = (float)(_smoothed[b] + (target - _smoothed[b]) * alpha);
            bands[b] = _smoothed[b];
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
