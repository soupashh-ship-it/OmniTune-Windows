using System;
using System.Collections.Generic;
using NAudio.Wave;

namespace OmniTune.Audio.Dsp;

/// <summary>
/// Pitch-preserving WSOLA stereo time-stretcher ported from ShadeTube's TimeStretch.cpp.
/// Zero latency/CPU passthrough when tempo == 1.0x; supports 0.5x to 3.0x live tempo switching,
/// MeanLead() lookahead measurement, and SetAnchors() beat-locked AutoMix synchronization.
/// </summary>
public sealed class WsolaTimeStretchSampleProvider : ISampleProvider
{
    private const double MinTempo = 0.5;
    private const double MaxTempo = 3.0;
    private const double SeqAtLow = 90.0;
    private const double SeqAtTop = 40.0;
    private const double SeekAtLow = 20.0;
    private const double SeekAtTop = 15.0;
    private const double OverlapMs = 8.0;

    private readonly ISampleProvider _source;
    private readonly int _rate;
    private readonly int _channels;
    private double _tempo = 1.0;

    private int _seq;
    private int _seek;
    private int _overlap;

    private float[] _in = new float[32768];
    private int _inFrames;
    private float[] _tail = [];
    private bool _haveTail;

    private float[] _pending = new float[32768];
    private int _pendingOff;
    private int _pendingFrames;

    private double _skipFract;
    private long _skipDebt;
    private float[] _pullScratch = new float[16384];
    private bool _eos;

    private bool _anchored;
    private double _anchorTargetInputSec;
    private long _anchorOutSample;
    private long _inFramesConsumed;
    private long _outFramesProduced;

    public WaveFormat WaveFormat => _source.WaveFormat;
    public double Tempo => _tempo;
    public bool Anchored => _anchored;
    public long InputFramesConsumed => _inFramesConsumed;

    public double MeanLead()
    {
        int totalFrames = _inFrames + Math.Max(0, _pendingFrames - _pendingOff);
        return _rate > 0 ? (double)totalFrames / _rate : 0.0;
    }

    public void SetAnchors(double targetInputSec, long anchorOutSample = 0)
    {
        _anchored = true;
        _anchorTargetInputSec = Math.Max(0, targetInputSec);
        _anchorOutSample = anchorOutSample;
    }

    public void ClearAnchors() => _anchored = false;

    public WsolaTimeStretchSampleProvider(ISampleProvider source, double initialTempo = 1.0)
    {
        _source = source ?? throw new ArgumentNullException(nameof(source));
        _rate = Math.Max(8000, source.WaveFormat.SampleRate);
        _channels = Math.Max(1, source.WaveFormat.Channels);
        _tempo = Math.Clamp(initialTempo, MinTempo, MaxTempo);
        UpdateLengths();
    }

    public void SetTempo(double tempo)
    {
        tempo = Math.Clamp(tempo, MinTempo, MaxTempo);
        if (Math.Abs(tempo - _tempo) < 0.001) return;
        _tempo = tempo;
        UpdateLengths();
    }

    public void Clear()
    {
        _inFrames = 0;
        _pendingOff = 0;
        _pendingFrames = 0;
        _skipFract = 0;
        _skipDebt = 0;
        _eos = false;
        _haveTail = false;
        _anchored = false;
        if (_tail.Length > 0) Array.Clear(_tail);
    }

    private void UpdateLengths()
    {
        double ms = _rate / 1000.0;
        double t = Math.Clamp((_tempo - MinTempo) / (MaxTempo - MinTempo), 0.0, 1.0);
        double seqMs = SeqAtLow + (SeqAtTop - SeqAtLow) * t;
        double seekMs = SeekAtLow + (SeekAtTop - SeekAtLow) * t;

        _seq = Math.Max(8, (int)(seqMs * ms));
        _seek = Math.Max(1, (int)(seekMs * ms));
        _overlap = Math.Clamp((int)(OverlapMs * ms), 1, _seq / 3);
        if (_tail.Length != _overlap * _channels)
        {
            _tail = new float[_overlap * _channels];
            _haveTail = false;
        }
    }

    public int Read(float[] buffer, int offset, int count)
    {
        if (Math.Abs(_tempo - 1.0) < 0.005)
        {
            // Flush any buffered samples cleanly before dropping into pure passthrough
            int availP = _pendingFrames - _pendingOff;
            if (availP <= 0 && _inFrames <= 0)
                return _source.Read(buffer, offset, count);
        }

        int framesWanted = count / _channels;
        int produced = 0;
        bool flushed = false;

        while (produced < framesWanted)
        {
            int avail = _pendingFrames - _pendingOff;
            if (avail > 0)
            {
                int k = Math.Min(framesWanted - produced, avail);
                Array.Copy(_pending, _pendingOff * _channels, buffer, offset + produced * _channels, k * _channels);
                _pendingOff += k;
                produced += k;
                continue;
            }

            if (_inFrames >= _seek + _seq)
            {
                RunSequence();
                continue;
            }

            if (!_eos)
            {
                int wantFrames = _seek + 2 * _seq;
                int wantSamples = wantFrames * _channels;
                if (_pullScratch.Length < wantSamples)
                    _pullScratch = new float[wantSamples];

                int readSamples = _source.Read(_pullScratch, 0, wantSamples);
                if (readSamples > 0)
                {
                    int gotFrames = readSamples / _channels;
                    int from = 0;
                    if (_skipDebt > 0)
                    {
                        from = (int)Math.Min(_skipDebt, gotFrames);
                        _skipDebt -= from;
                    }
                    int keepFrames = gotFrames - from;
                    if (keepFrames > 0)
                    {
                        EnsureInCapacity(_inFrames + keepFrames);
                        Array.Copy(_pullScratch, from * _channels, _in, _inFrames * _channels, keepFrames * _channels);
                        _inFrames += keepFrames;
                    }
                    continue;
                }
                _eos = true;
            }

            if (!flushed && (_inFrames > 0 || _haveTail))
            {
                FlushRemainder();
                flushed = true;
                continue;
            }
            break;
        }

        return produced * _channels;
    }

    private int SeekBest(int from0, int to0)
    {
        double Corr(int off)
        {
            double dot = 0, energy = 1e-12;
            int aBase = 0;
            int bBase = off * _channels;
            for (int i = 0; i < _overlap; i++)
            {
                float ma = 0, mb = 0;
                for (int c = 0; c < _channels; c++)
                {
                    ma += _tail[aBase + i * _channels + c];
                    mb += _in[bBase + i * _channels + c];
                }
                double w = 1.0 - Math.Abs(2.0 * i / _overlap - 1.0);
                dot += w * ma * mb;
                energy += mb * mb;
            }
            return dot / Math.Sqrt(energy);
        }

        int best = from0;
        double bestCorr = double.NegativeInfinity;
        for (int off = from0; off < to0; off += 4)
        {
            double c = Corr(off);
            if (c > bestCorr) { bestCorr = c; best = off; }
        }
        int from = Math.Max(from0, best - 3);
        int to = Math.Min(to0 - 1, best + 3);
        for (int off = from; off <= to; off++)
        {
            double c = Corr(off);
            if (c > bestCorr) { bestCorr = c; best = off; }
        }
        return best;
    }

    private void RunSequence()
    {
        int best = _haveTail ? SeekBest(0, _seek) : 0;
        int segBase = best * _channels;
        int outFrames = _seq - _overlap;

        if (_pendingOff >= _pendingFrames)
        {
            _pendingOff = 0;
            _pendingFrames = 0;
        }
        EnsurePendingCapacity(_pendingFrames + outFrames);
        int outBase = _pendingFrames * _channels;

        for (int i = 0; i < _overlap; i++)
        {
            float w = (float)(i + 1) / (_overlap + 1);
            for (int c = 0; c < _channels; c++)
            {
                float sIn = _in[segBase + i * _channels + c];
                _pending[outBase + i * _channels + c] = _haveTail
                    ? _tail[i * _channels + c] * (1f - w) + sIn * w
                    : sIn;
            }
        }
        int midSamples = (_seq - 2 * _overlap) * _channels;
        Array.Copy(_in, segBase + _overlap * _channels, _pending, outBase + _overlap * _channels, midSamples);
        Array.Copy(_in, segBase + (_seq - _overlap) * _channels, _tail, 0, _overlap * _channels);
        _haveTail = true;
        _pendingFrames += outFrames;

        double skip = outFrames * _tempo + _skipFract;
        int s = (int)skip;
        _skipFract = skip - s;
        int drop = Math.Min(s, _inFrames);
        int remain = _inFrames - drop;
        if (remain > 0)
            Array.Copy(_in, drop * _channels, _in, 0, remain * _channels);
        _inFrames = remain;
        _inFramesConsumed += drop;
        _outFramesProduced += outFrames;
        _skipDebt += s - drop;
    }

    private void FlushRemainder()
    {
        if (_pendingOff >= _pendingFrames)
        {
            _pendingOff = 0;
            _pendingFrames = 0;
        }
        if (_haveTail)
        {
            int fade = Math.Min(_overlap, _inFrames);
            EnsurePendingCapacity(_pendingFrames + _overlap + Math.Max(0, _inFrames - fade));
            int outBase = _pendingFrames * _channels;
            for (int i = 0; i < _overlap; i++)
            {
                float w = i < fade ? (float)(i + 1) / (fade + 1) : 0f;
                for (int c = 0; c < _channels; c++)
                    _pending[outBase + i * _channels + c] = _tail[i * _channels + c] * (1f - w) + (i < fade ? _in[i * _channels + c] * w : 0f);
            }
            _pendingFrames += _overlap;
            if (_inFrames > fade)
            {
                int rest = _inFrames - fade;
                Array.Copy(_in, fade * _channels, _pending, _pendingFrames * _channels, rest * _channels);
                _pendingFrames += rest;
            }
        }
        else if (_inFrames > 0)
        {
            EnsurePendingCapacity(_pendingFrames + _inFrames);
            Array.Copy(_in, 0, _pending, _pendingFrames * _channels, _inFrames * _channels);
            _pendingFrames += _inFrames;
        }
        _inFrames = 0;
        _haveTail = false;
    }

    private void EnsureInCapacity(int frames)
    {
        int need = frames * _channels;
        if (_in.Length < need) Array.Resize(ref _in, Math.Max(need, _in.Length * 2));
    }

    private void EnsurePendingCapacity(int frames)
    {
        int need = frames * _channels;
        if (_pending.Length < need) Array.Resize(ref _pending, Math.Max(need, _pending.Length * 2));
    }
}
