using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Threading;
using System.Threading.Tasks;
using NAudio.CoreAudioApi;
using NAudio.Wave;
using OmniTune.Core;

namespace OmniTune.Services.Recognition;

public enum RecognitionPhase
{
    Listening,
    Identifying,
    Matched,
    NotFound,
    Silent,
    Failed
}

public enum RecognitionFailure
{
    None,
    NoDevice,
    DeviceBusy,
    AccessDenied,
    Capture,
    Network,
    RateLimited,
    Service
}

public sealed class RecognitionEvent
{
    public RecognitionPhase Phase { get; init; }
    public RecognizedSong? Song { get; init; }
    public RecognitionFailure Failure { get; init; }
    public int Status { get; init; }
    public double HeardSec { get; init; }
    public int Requests { get; init; }
    public bool Confirming { get; init; }
    public bool IsFinal => Phase is not RecognitionPhase.Listening and not RecognitionPhase.Identifying;
}

public sealed class RecognitionOptions
{
    public RecognitionSource Source { get; init; } = RecognitionSource.System;
    public double[] Checkpoints { get; init; } = [4.0, 7.0, 11.0];
    public double MaxSeconds { get; init; } = 12.0;
    public double SilenceWindowSec { get; init; } = 3.0;
    public float SilenceLevel { get; init; } = 0.002f;
    public double ConfidentSkew { get; init; } = 5e-4;
    public Func<ShazamSignature, CancellationToken, Task<ShazamAnswer>>? Service { get; init; }
    public float[]? TestAudio16k { get; init; }
    public double TestSpeed { get; init; } = 1.0;
}

public sealed class RecognitionSession : IDisposable
{
    private readonly RecognitionOptions _options;
    private readonly Action<RecognitionEvent> _onEvent;
    private readonly CancellationTokenSource _cts = new();
    private readonly object _queueLock = new();
    private readonly List<float> _pending16k = [];
    private Task? _worker;
    private volatile float _level;
    private double _heardSec;
    private IWaveIn? _capture;
    private CaptureResampler? _resampler;
    private bool _disposed;

    public float Level => _level;
    public double HeardSec => Volatile.Read(ref _heardSec);

    public RecognitionSession(RecognitionOptions options, Action<RecognitionEvent> onEvent)
    {
        _options = options;
        _onEvent = onEvent;
        _worker = Task.Run(() => RunAsync(_cts.Token));
    }

    public void Stop()
    {
        if (!_cts.IsCancellationRequested)
        {
            try { _cts.Cancel(); } catch { }
        }
        StopCapture();
    }

    public void Dispose()
    {
        if (_disposed) return;
        _disposed = true;
        Stop();
        try { _worker?.Wait(400); } catch { }
        _cts.Dispose();
    }

    private void StopCapture()
    {
        var cap = Interlocked.Exchange(ref _capture, null);
        if (cap != null)
        {
            try { cap.StopRecording(); } catch { }
            try { cap.Dispose(); } catch { }
        }
    }

    private bool StartCapture(out RecognitionFailure failure)
    {
        failure = RecognitionFailure.None;
        try
        {
            using var enumerator = new MMDeviceEnumerator();
            var flow = _options.Source == RecognitionSource.Microphone ? DataFlow.Capture : DataFlow.Render;
            if (!enumerator.HasDefaultAudioEndpoint(flow, Role.Multimedia))
            {
                failure = RecognitionFailure.NoDevice;
                return false;
            }
            using var dev = enumerator.GetDefaultAudioEndpoint(flow, Role.Multimedia);

            IWaveIn cap = _options.Source == RecognitionSource.Microphone
                ? new WasapiCapture(dev)
                : new WasapiLoopbackCapture(dev);

            var fmt = cap.WaveFormat;
            _resampler = new CaptureResampler(fmt.SampleRate);

            cap.DataAvailable += (_, a) => OnCaptureBytes(a.Buffer, a.BytesRecorded, fmt);
            cap.RecordingStopped += (_, e) =>
            {
                if (e.Exception != null)
                    AppLogger.Warn("Recognize", $"Capture stopped with error: {e.Exception.Message}");
            };

            cap.StartRecording();
            _capture = cap;
            return true;
        }
        catch (UnauthorizedAccessException)
        {
            failure = RecognitionFailure.AccessDenied;
            return false;
        }
        catch (COMException ex)
        {
            uint code = unchecked((uint)ex.HResult);
            failure = code switch
            {
                0x8889000A or 0x8889000F => RecognitionFailure.DeviceBusy, // AUDCLNT_E_DEVICE_IN_USE / EXCLUSIVE_MODE_NOT_ALLOWED
                0x80070005 => RecognitionFailure.AccessDenied,
                0x88890004 => RecognitionFailure.NoDevice,
                _ => RecognitionFailure.Capture
            };
            return false;
        }
        catch
        {
            failure = RecognitionFailure.Capture;
            return false;
        }
    }

    private void OnCaptureBytes(byte[] buffer, int bytesRecorded, WaveFormat fmt)
    {
        if (bytesRecorded <= 0 || _resampler == null) return;
        int channels = Math.Max(1, fmt.Channels);
        int bytesPerSample = Math.Max(1, fmt.BitsPerSample / 8);
        int frameBytes = channels * bytesPerSample;
        int frames = bytesRecorded / frameBytes;
        if (frames <= 0) return;

        var mono = new float[frames];
        if (fmt.Encoding == WaveFormatEncoding.IeeeFloat && bytesPerSample == 4)
        {
            for (int i = 0; i < frames; i++)
            {
                float sum = 0;
                int baseOff = i * frameBytes;
                for (int c = 0; c < channels; c++)
                    sum += BitConverter.ToSingle(buffer, baseOff + c * 4);
                mono[i] = sum / channels;
            }
        }
        else if (bytesPerSample == 2)
        {
            for (int i = 0; i < frames; i++)
            {
                float sum = 0;
                int baseOff = i * frameBytes;
                for (int c = 0; c < channels; c++)
                    sum += BitConverter.ToInt16(buffer, baseOff + c * 2) / 32768f;
                mono[i] = sum / channels;
            }
        }
        else if (bytesPerSample == 3)
        {
            for (int i = 0; i < frames; i++)
            {
                float sum = 0;
                int baseOff = i * frameBytes;
                for (int c = 0; c < channels; c++)
                {
                    int o = baseOff + c * 3;
                    int s = (buffer[o] | (buffer[o + 1] << 8) | ((sbyte)buffer[o + 2] << 16));
                    sum += s / 8388608f;
                }
                mono[i] = sum / channels;
            }
        }
        else if (bytesPerSample == 4)
        {
            for (int i = 0; i < frames; i++)
            {
                float sum = 0;
                int baseOff = i * frameBytes;
                for (int c = 0; c < channels; c++)
                    sum += BitConverter.ToInt32(buffer, baseOff + c * 4) / 2147483648f;
                mono[i] = sum / channels;
            }
        }

        var out16 = _resampler.Process(mono, out float blockPeak);
        if (blockPeak >= 0f) _level = blockPeak;
        if (out16.Length > 0)
        {
            lock (_queueLock) _pending16k.AddRange(out16);
        }
    }

    private void Emit(RecognitionPhase phase, RecognizedSong? song = null, RecognitionFailure failure = RecognitionFailure.None,
                      int status = 0, int requests = 0, bool confirming = false)
    {
        if (_cts.IsCancellationRequested) return;
        _onEvent(new RecognitionEvent
        {
            Phase = phase,
            Song = song,
            Failure = failure,
            Status = status,
            HeardSec = HeardSec,
            Requests = requests,
            Confirming = confirming
        });
    }

    private async Task RunAsync(CancellationToken ct)
    {
        if (_options.TestAudio16k == null)
        {
            if (!StartCapture(out var err))
            {
                Emit(RecognitionPhase.Failed, failure: err);
                return;
            }
        }

        Emit(RecognitionPhase.Listening);

        var gen = new ShazamSignatureGenerator();
        int maxSamples = (int)(_options.MaxSeconds * ShazamSignature.DefaultSampleRate);
        int nextCheckpoint = 0;
        int requests = 0;
        int testPos = 0;
        float loudest = 0f;
        bool confirming = false;
        RecognizedSong? candidate = null;
        Task<(ShazamAnswer? Answer, RecognitionFailure Failure, int Status)>? inflight = null;
        CancellationTokenSource? reqCts = null;

        var sw = Stopwatch.StartNew();

        try
        {
            while (!ct.IsCancellationRequested)
            {
                await Task.Delay(30, ct);
                double wall = sw.Elapsed.TotalSeconds;

                float[] chunk;
                if (_options.TestAudio16k != null)
                {
                    var src = _options.TestAudio16k;
                    int due = Math.Min(src.Length, (int)(wall * _options.TestSpeed * ShazamSignature.DefaultSampleRate));
                    int count = Math.Max(0, due - testPos);
                    chunk = count > 0 ? src.AsSpan(testPos, count).ToArray() : [];
                    testPos = Math.Max(testPos, due);
                    float pk = 0f;
                    foreach (var v in chunk) pk = Math.Max(pk, Math.Abs(v));
                    _level = Math.Min(1f, pk);
                }
                else
                {
                    lock (_queueLock)
                    {
                        chunk = _pending16k.Count > 0 ? _pending16k.ToArray() : [];
                        _pending16k.Clear();
                    }
                }

                int room = Math.Max(0, maxSamples - (int)gen.SamplesFed);
                int take = Math.Min(room, chunk.Length);
                if (take > 0)
                {
                    gen.Feed(chunk.AsSpan(0, take));
                    for (int i = 0; i < take; i++)
                        loudest = Math.Max(loudest, Math.Abs(chunk[i]));
                }

                Volatile.Write(ref _heardSec, (double)gen.SamplesFed / ShazamSignature.DefaultSampleRate);

                if (inflight == null && requests == 0 && wall >= _options.SilenceWindowSec && loudest < _options.SilenceLevel)
                {
                    Emit(RecognitionPhase.Silent, requests: requests);
                    return;
                }

                if (inflight != null)
                {
                    if (!inflight.IsCompleted) continue;
                    var (answer, failure, status) = await inflight;
                    inflight = null;
                    reqCts?.Dispose();
                    reqCts = null;

                    if (answer?.Song != null)
                    {
                        var s = answer.Song;
                        double skew = Math.Max(Math.Abs(s.TimeSkew), Math.Abs(s.FrequencySkew));
                        if (skew <= _options.ConfidentSkew || confirming || nextCheckpoint >= _options.Checkpoints.Length)
                        {
                            Emit(RecognitionPhase.Matched, song: s, requests: requests, confirming: confirming);
                            return;
                        }
                        candidate = s;
                        confirming = true;
                        Emit(RecognitionPhase.Listening, requests: requests, confirming: true);
                    }
                    else if (answer == null)
                    {
                        if (failure == RecognitionFailure.None) return;
                        Emit(RecognitionPhase.Failed, failure: failure, status: status, requests: requests);
                        return;
                    }
                    else
                    {
                        if (nextCheckpoint >= _options.Checkpoints.Length)
                        {
                            if (candidate != null)
                                Emit(RecognitionPhase.Matched, song: candidate, requests: requests, confirming: true);
                            else
                                Emit(RecognitionPhase.NotFound, requests: requests);
                            return;
                        }
                        Emit(RecognitionPhase.Listening, requests: requests, confirming: confirming);
                    }
                }

                bool full = gen.SamplesFed >= maxSamples;
                if (nextCheckpoint < _options.Checkpoints.Length && (HeardSec >= _options.Checkpoints[nextCheckpoint] || full))
                {
                    nextCheckpoint++;
                    if (full) nextCheckpoint = _options.Checkpoints.Length;

                    if (loudest < _options.SilenceLevel)
                    {
                        if (nextCheckpoint >= _options.Checkpoints.Length)
                        {
                            Emit(RecognitionPhase.Silent, requests: requests);
                            return;
                        }
                        continue;
                    }

                    var sig = gen.BuildSignature();
                    requests++;
                    reqCts = CancellationTokenSource.CreateLinkedTokenSource(ct);
                    var rToken = reqCts.Token;
                    inflight = Task.Run(async () =>
                    {
                        try
                        {
                            var ans = _options.Service != null
                                ? await _options.Service(sig, rToken)
                                : await ShazamRecognizer.IdentifyAsync(sig, rToken);
                            return ((ShazamAnswer?)ans, RecognitionFailure.None, 0);
                        }
                        catch (OperationCanceledException)
                        {
                            return ((ShazamAnswer?)null, RecognitionFailure.None, 0);
                        }
                        catch (ShazamServiceException ex)
                        {
                            var failKind = ex.Status == 429 ? RecognitionFailure.RateLimited
                                : ex.Status == 0 ? RecognitionFailure.Network
                                : RecognitionFailure.Service;
                            return ((ShazamAnswer?)null, failKind, ex.Status);
                        }
                        catch
                        {
                            return ((ShazamAnswer?)null, RecognitionFailure.Service, 0);
                        }
                    }, rToken);

                    Emit(RecognitionPhase.Identifying, requests: requests, confirming: confirming);
                }
            }
        }
        catch (OperationCanceledException) { }
        finally
        {
            reqCts?.Cancel();
            reqCts?.Dispose();
            StopCapture();
        }
    }

    private sealed class CaptureResampler
    {
        private readonly double _step;
        private readonly float _alpha;
        private float _lpState;
        private float _prevSample;
        private double _phase;
        private float _blockPeak;
        private int _blockSamples;

        public CaptureResampler(int inputRate)
        {
            double inRate = Math.Max(8000, inputRate);
            _step = inRate / ShazamSignature.DefaultSampleRate;
            // Gentle single-pole anti-alias low-pass at ~7.2 kHz when downsampling
            double rc = 1.0 / (2.0 * Math.PI * 7200.0);
            double dt = 1.0 / inRate;
            _alpha = inRate > ShazamSignature.DefaultSampleRate ? (float)(dt / (rc + dt)) : 1f;
        }

        public float[] Process(float[] mono, out float updatedBlockPeak)
        {
            updatedBlockPeak = -1f;
            if (mono.Length == 0) return [];

            var filtered = new float[mono.Length];
            if (_alpha < 0.999f)
            {
                for (int i = 0; i < mono.Length; i++)
                {
                    _lpState += _alpha * (mono[i] - _lpState);
                    filtered[i] = _lpState;
                }
            }
            else
            {
                Array.Copy(mono, filtered, mono.Length);
            }

            if (Math.Abs(_step - 1.0) < 1e-4)
            {
                for (int i = 0; i < filtered.Length; i++)
                {
                    _blockPeak = Math.Max(_blockPeak, Math.Abs(filtered[i]));
                    if (++_blockSamples >= 512)
                    {
                        updatedBlockPeak = Math.Min(1f, _blockPeak);
                        _blockPeak = 0;
                        _blockSamples = 0;
                    }
                }
                return filtered;
            }

            var outList = new List<float>((int)(filtered.Length / _step) + 4);
            while (_phase < filtered.Length)
            {
                int idx = (int)_phase;
                double frac = _phase - idx;
                float s0 = idx == 0 ? _prevSample : filtered[idx - 1];
                float s1 = filtered[idx];
                float val = (float)(s0 + (s1 - s0) * frac);
                outList.Add(val);

                _blockPeak = Math.Max(_blockPeak, Math.Abs(val));
                if (++_blockSamples >= 512)
                {
                    updatedBlockPeak = Math.Min(1f, _blockPeak);
                    _blockPeak = 0;
                    _blockSamples = 0;
                }

                _phase += _step;
            }
            _phase -= filtered.Length;
            _prevSample = filtered[^1];
            return outList.ToArray();
        }
    }
}
