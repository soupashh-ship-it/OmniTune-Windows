using System;
using System.Threading;
using NAudio.Wave;

namespace OmniTune.Audio;

/// <summary>
/// Dedicated background audio decode thread + 1.0s stereo float PCM ring buffer (1:1 ShadeTube PcmTrackDecoder).
/// Isolates HTTP waiting, Matroska/Ogg/MF decoding, Kaiser resampling, and WSOLA time-stretching
/// from the real-time WASAPI render thread.
/// </summary>
public sealed class PcmTrackDecoder : IDisposable
{
    private readonly ISampleProvider _source;
    private readonly Action<long>? _seekSourceMs;
    private readonly Action? _interruptWaiters;
    private readonly object _sync = new();

    private readonly float[] _ring;
    private readonly int _capacitySamples;      // stereo samples (frames * 2) = 1.0s
    private readonly int _prebufferSamples;     // 0.25s initial fill
    private readonly int _rebufferSamples;      // 0.75s post-underrun target

    private int _head;
    private int _tail;
    private int _count;
    private bool _eof;
    private bool _error;
    private bool _rebuffering;
    private bool _prebuffered;
    private volatile bool _stopRequested;
    private bool _seekPending;
    private long _pendingSeekMs;
    private long _readFrames;
    private readonly float[] _decodeChunk;
    private readonly Thread _thread;

    public int SampleRate { get; }
    public int Channels { get; }
    public bool Rebuffering { get { lock (_sync) return _rebuffering; } }
    public bool EndOfStream { get { lock (_sync) return _eof && _count == 0; } }
    public bool Faulted { get { lock (_sync) return _error; } }
    public long BufferedMs { get { lock (_sync) return SampleRate > 0 ? (_count / Channels) * 1000L / SampleRate : 0; } }

    public PcmTrackDecoder(
        ISampleProvider source,
        Action<long>? seekSourceMs = null,
        Action? interruptWaiters = null)
    {
        _source = source ?? throw new ArgumentNullException(nameof(source));
        _seekSourceMs = seekSourceMs;
        _interruptWaiters = interruptWaiters;
        SampleRate = source.WaveFormat.SampleRate;
        Channels = source.WaveFormat.Channels;

        _capacitySamples = Math.Max(4096, SampleRate * Channels);           // 1.0s ring
        _prebufferSamples = Math.Max(1024, _capacitySamples / 4);            // 0.25s prebuffer
        _rebufferSamples = Math.Max(2048, (_capacitySamples * 3) / 4);       // 0.75s rebuffer
        _ring = new float[_capacitySamples];
        _decodeChunk = new float[Math.Min(4096 * Channels, _capacitySamples / 2)];

        _thread = new Thread(DecodeLoop)
        {
            IsBackground = true,
            Name = "OmniTune-AudioDecode"
        };
        _thread.Start();
    }

    public int Read(float[] buffer, int offset, int count)
    {
        lock (_sync)
        {
            if (!_prebuffered && !_eof && !_error)
            {
                if (_count < _prebufferSamples)
                    return 0;
                _prebuffered = true;
            }

            if (_rebuffering && !_eof && !_error)
            {
                if (_count < _rebufferSamples)
                    return 0;
                _rebuffering = false;
            }

            if (_count == 0)
            {
                if (!_eof && !_error)
                    _rebuffering = true;
                return 0;
            }

            int take = Math.Min(count, _count);
            int first = Math.Min(take, _capacitySamples - _head);
            Array.Copy(_ring, _head, buffer, offset, first);
            int rem = take - first;
            if (rem > 0)
                Array.Copy(_ring, 0, buffer, offset + first, rem);

            _head = (_head + take) % _capacitySamples;
            _count -= take;
            _readFrames += take / Math.Max(1, Channels);
            Monitor.PulseAll(_sync);
            return take;
        }
    }

    public void SeekMs(long ms)
    {
        _interruptWaiters?.Invoke();
        lock (_sync)
        {
            _seekPending = true;
            _pendingSeekMs = Math.Max(0, ms);
            _head = _tail = _count = 0;
            _eof = false;
            _error = false;
            _prebuffered = false;
            _rebuffering = false;
            Monitor.PulseAll(_sync);
        }
    }

    private void DecodeLoop()
    {
        while (!_stopRequested)
        {
            bool doSeek = false;
            long seekMs = 0;
            lock (_sync)
            {
                if (_seekPending)
                {
                    doSeek = true;
                    seekMs = _pendingSeekMs;
                    _seekPending = false;
                    _head = _tail = _count = 0;
                    _eof = false;
                    _error = false;
                }
            }

            if (doSeek)
            {
                try { _seekSourceMs?.Invoke(seekMs); }
                catch { }
            }

            int free;
            lock (_sync)
            {
                while (!_stopRequested && !_seekPending && (_count >= _capacitySamples || _eof || _error))
                    Monitor.Wait(_sync, 40);

                if (_stopRequested) break;
                if (_seekPending) continue;
                free = Math.Min(_decodeChunk.Length, _capacitySamples - _count);
            }

            if (free <= 0) continue;

            int got;
            try
            {
                got = _source.Read(_decodeChunk, 0, free);
            }
            catch
            {
                lock (_sync)
                {
                    if (_seekPending || _stopRequested) continue;
                    _error = true;
                    Monitor.PulseAll(_sync);
                }
                continue;
            }

            lock (_sync)
            {
                if (_seekPending || _stopRequested) continue;

                if (got <= 0)
                {
                    _eof = true;
                    _prebuffered = true;
                    _rebuffering = false;
                    Monitor.PulseAll(_sync);
                    continue;
                }

                int put = Math.Min(got, _capacitySamples - _count);
                int first = Math.Min(put, _capacitySamples - _tail);
                Array.Copy(_decodeChunk, 0, _ring, _tail, first);
                int rem = put - first;
                if (rem > 0)
                    Array.Copy(_decodeChunk, first, _ring, 0, rem);

                _tail = (_tail + put) % _capacitySamples;
                _count += put;
                if (!_prebuffered && _count >= _prebufferSamples)
                    _prebuffered = true;
                if (_rebuffering && _count >= _rebufferSamples)
                    _rebuffering = false;
                Monitor.PulseAll(_sync);
            }
        }
    }

    public void Dispose()
    {
        _stopRequested = true;
        _interruptWaiters?.Invoke();
        lock (_sync) Monitor.PulseAll(_sync);
        if (_thread.IsAlive && Thread.CurrentThread != _thread)
            _thread.Join(1000);
    }
}
