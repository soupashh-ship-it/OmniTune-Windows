using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Threading;
using NAudio.CoreAudioApi;
using NAudio.Wave;
using OmniTune.Core;

namespace OmniTune.Audio;

public enum ExclusiveFallbackReason { None, Busy, NotAllowed, Format, Other }

/// <summary>
/// Selects hardware sample rate per track in Exclusive mode (or endpoint mix rate in Shared mode).
/// </summary>
public static class RatePolicy
{
    public static readonly int[] CandidateRates = [44100, 48000, 88200, 96000, 176400, 192000];

    public static int Pick(int sourceRate, bool exclusive, IReadOnlyList<int> exclusiveRates, int mixRate)
    {
        int fallback = mixRate > 0 ? mixRate : 48000;
        if (!exclusive || exclusiveRates == null || exclusiveRates.Count == 0)
            return fallback;

        if (sourceRate > 0)
        {
            foreach (int r in exclusiveRates)
                if (r == sourceRate) return r;

            // Prefer integer multiple (2x / 4x) above sourceRate, else closest supported rate
            int bestUp = int.MaxValue;
            foreach (int r in exclusiveRates)
                if (r > sourceRate && r % sourceRate == 0 && r < bestUp) bestUp = r;
            if (bestUp != int.MaxValue) return bestUp;

            int closest = exclusiveRates[0];
            int bestDiff = Math.Abs(closest - sourceRate);
            foreach (int r in exclusiveRates)
            {
                int diff = Math.Abs(r - sourceRate);
                if (diff < bestDiff) { bestDiff = diff; closest = r; }
            }
            return closest;
        }

        foreach (int r in exclusiveRates)
            if (r == fallback) return r;
        return exclusiveRates[0];
    }
}

/// <summary>
/// Direct WASAPI output supporting both Shared-mode AudioClient rendering and true Exclusive-mode
/// hardware probing (32-bit int -> 24-bit int -> 32-bit float -> 16-bit int + TPDF dither),
/// AUDCLNT_E_BUFFER_SIZE_NOT_ALIGNED recovery, and explicit fallback classification.
/// </summary>
public sealed class DirectWasapiOutput : IDisposable
{
    private const int AUDCLNT_E_DEVICE_IN_USE = unchecked((int)0x8889000A);
    private const int AUDCLNT_E_EXCLUSIVE_MODE_NOT_ALLOWED = unchecked((int)0x8889000E);
    private const int AUDCLNT_E_UNSUPPORTED_FORMAT = unchecked((int)0x88890008);
    private const int AUDCLNT_E_BUFFER_SIZE_NOT_ALIGNED = unchecked((int)0x88890019);

    private enum SampleEncoding { Float32, Int32, Int24, Int16 }

    private readonly string _deviceId;
    private readonly ISampleProvider _provider;
    private readonly bool _wantExclusive;
    private readonly ManualResetEventSlim _initDone = new(false);
    private readonly Thread? _thread;

    private MMDevice? _device;
    private AudioClient? _audioClient;
    private AudioRenderClient? _renderClient;
    private AutoResetEvent? _eventHandle;
    private Exception? _initError;

    private SampleEncoding _encoding = SampleEncoding.Float32;
    private int _renderChannels = 2;
    private volatile bool _stopRequested;
    private volatile bool _playing;
    private int _bufferFrames;
    private float[] _renderBuf = new float[8192];
    private byte[] _encodeBuf = new byte[32768];
    private uint _ditherRng = 0x12345678u;

    public string InfoText { get; private set; } = "";
    public bool IsExclusiveActive { get; private set; }
    public ExclusiveFallbackReason FallbackReason { get; private set; } = ExclusiveFallbackReason.None;
    public string FallbackMessage { get; private set; } = "";
    public int OpenedSampleRate => _provider.WaveFormat.SampleRate;
    public int LatencyFrames => Volatile.Read(ref _lastPaddingFrames);
    private int _lastPaddingFrames;

    public PlaybackState PlaybackState => _playing ? PlaybackState.Playing : PlaybackState.Paused;

    public event Action? OnDeviceError;

    public DirectWasapiOutput(string deviceId, ISampleProvider provider, bool exclusive)
    {
        _deviceId = deviceId;
        _provider = provider;
        _wantExclusive = exclusive;

        _thread = new Thread(AudioThreadMain)
        {
            IsBackground = true,
            Priority = ThreadPriority.Highest,
            Name = "OmniTune-WASAPI"
        };
        _thread.SetApartmentState(ApartmentState.MTA);
        _thread.Start();

        _initDone.Wait();
        if (_initError != null)
            throw _initError;
    }

    public static int GetEndpointMixRate(string deviceId)
    {
        try
        {
            using var dev = OpenEndpoint(deviceId);
            return dev?.AudioClient?.MixFormat?.SampleRate ?? 48000;
        }
        catch
        {
            return 48000;
        }
    }

    public static List<int> GetExclusiveSupportedRates(string deviceId)
    {
        var rates = new List<int>();
        try
        {
            using var dev = OpenEndpoint(deviceId);
            if (dev?.AudioClient == null) return rates;
            foreach (int rate in RatePolicy.CandidateRates)
            {
                if (TryFindExclusiveFormat(dev.AudioClient, rate, 2, out _, out _, out _) != null)
                    rates.Add(rate);
            }
        }
        catch { }
        return rates;
    }

    private static MMDevice? OpenEndpoint(string deviceId)
    {
        using var enumerator = new MMDeviceEnumerator();
        if (!string.IsNullOrEmpty(deviceId))
        {
            try { return enumerator.GetDevice(deviceId); }
            catch { }
        }
        return enumerator.HasDefaultAudioEndpoint(DataFlow.Render, Role.Multimedia)
            ? enumerator.GetDefaultAudioEndpoint(DataFlow.Render, Role.Multimedia)
            : null;
    }

    private static WaveFormat? TryFindExclusiveFormat(
        AudioClient ac, int sampleRate, int channels,
        out SampleEncoding enc, out string desc, out AudioClient? refreshedAc)
    {
        refreshedAc = null;
        var candidates = new (WaveFormat Fmt, SampleEncoding Enc, string Desc)[]
        {
            (WaveFormatExtensibleForPcm(sampleRate, 32, channels), SampleEncoding.Int32, "32-bit int"),
            (new WaveFormat(sampleRate, 24, channels), SampleEncoding.Int24, "24-bit int"),
            (WaveFormat.CreateIeeeFloatWaveFormat(sampleRate, channels), SampleEncoding.Float32, "32-bit float"),
            (new WaveFormat(sampleRate, 16, channels), SampleEncoding.Int16, "16-bit int + TPDF dither"),
        };

        foreach (var (fmt, e, d) in candidates)
        {
            try
            {
                if (ac.IsFormatSupported(AudioClientShareMode.Exclusive, fmt))
                {
                    enc = e;
                    desc = d;
                    return fmt;
                }
            }
            catch { }
        }

        enc = SampleEncoding.Float32;
        desc = "";
        return null;
    }

    private static WaveFormat WaveFormatExtensibleForPcm(int sampleRate, int bits, int channels) =>
        new WaveFormatExtensible(sampleRate, bits, channels);

    private static ExclusiveFallbackReason ClassifyHResult(int hr, string message)
    {
        if (hr == AUDCLNT_E_DEVICE_IN_USE || message.Contains("0x8889000A", StringComparison.OrdinalIgnoreCase))
            return ExclusiveFallbackReason.Busy;
        if (hr == AUDCLNT_E_EXCLUSIVE_MODE_NOT_ALLOWED || message.Contains("0x8889000E", StringComparison.OrdinalIgnoreCase))
            return ExclusiveFallbackReason.NotAllowed;
        if (hr == AUDCLNT_E_UNSUPPORTED_FORMAT || message.Contains("0x88890008", StringComparison.OrdinalIgnoreCase))
            return ExclusiveFallbackReason.Format;
        return ExclusiveFallbackReason.Other;
    }

    private void AudioThreadMain()
    {
        bool useEventSync = true;
        try
        {
            _device = OpenEndpoint(_deviceId)
                ?? throw new InvalidOperationException("No active WASAPI audio output endpoint.");

            int sr = _provider.WaveFormat.SampleRate;
            int ch = _provider.WaveFormat.Channels;
            _renderChannels = ch;

            bool exclusiveOk = false;
            if (_wantExclusive)
            {
                var exAc = _device.AudioClient;
                var exFmt = TryFindExclusiveFormat(exAc, sr, ch, out var exEnc, out var exDesc, out _);
                if (exFmt == null)
                {
                    FallbackReason = ExclusiveFallbackReason.Format;
                    FallbackMessage = $"Device does not accept {sr / 1000.0:0.#} kHz Exclusive PCM/Float format";
                    exAc.Dispose();
                }
                else
                {
                    try
                    {
                        long periodHns = 100_000; // 10 ms default exclusive buffer
                        var flags = AudioClientStreamFlags.EventCallback;
                        try
                        {
                            exAc.Initialize(AudioClientShareMode.Exclusive, flags, periodHns, periodHns, exFmt, Guid.Empty);
                        }
                        catch (COMException cex) when (cex.HResult == AUDCLNT_E_BUFFER_SIZE_NOT_ALIGNED)
                        {
                            int alignedFrames = exAc.BufferSize;
                            long alignedHns = (long)Math.Round(10_000_000.0 * alignedFrames / sr);
                            exAc.Dispose();
                            exAc = _device.AudioClient;
                            exAc.Initialize(AudioClientShareMode.Exclusive, flags, alignedHns, alignedHns, exFmt, Guid.Empty);
                        }

                        _eventHandle = new AutoResetEvent(false);
                        exAc.SetEventHandle(_eventHandle.SafeWaitHandle.DangerousGetHandle());
                        _audioClient = exAc;
                        _encoding = exEnc;
                        _bufferFrames = exAc.BufferSize;
                        _renderClient = exAc.AudioRenderClient;
                        IsExclusiveActive = true;
                        FallbackReason = ExclusiveFallbackReason.None;
                        InfoText = $"WASAPI Exclusive · {sr / 1000.0:0.#} kHz · {exDesc} · {_device.FriendlyName}";
                        AppLogger.Info("AudioEngine", $"{InfoText} (buffer={_bufferFrames} frames)");
                        exclusiveOk = true;
                    }
                    catch (Exception ex)
                    {
                        FallbackReason = ClassifyHResult(ex.HResult, ex.Message);
                        FallbackMessage = ex.Message;
                        AppLogger.Warn("AudioEngine", $"Exclusive mode refused ({FallbackReason}: {ex.Message}); falling back to Shared.");
                        try { _eventHandle?.Dispose(); } catch { }
                        _eventHandle = null;
                        try { exAc.Dispose(); } catch { }
                    }
                }
            }

            if (!exclusiveOk)
            {
                // Shared mode: initialize AudioClient directly on this MTA thread with 2ch IEEE float + AutoConvertPcm.
                _encoding = SampleEncoding.Float32;
                var stereoFloat = WaveFormat.CreateIeeeFloatWaveFormat(sr, ch);

                var ac = _device.AudioClient;
                try
                {
                    var flags = AudioClientStreamFlags.EventCallback | AudioClientStreamFlags.AutoConvertPcm | AudioClientStreamFlags.NoPersist;
                    ac.Initialize(AudioClientShareMode.Shared, flags, 400_000, 0, stereoFloat, Guid.Empty);
                    _eventHandle = new AutoResetEvent(false);
                    ac.SetEventHandle(_eventHandle.SafeWaitHandle.DangerousGetHandle());
                }
                catch
                {
                    useEventSync = false;
                    ac.Dispose();
                    ac = _device.AudioClient;
                    var flags = AudioClientStreamFlags.AutoConvertPcm | AudioClientStreamFlags.NoPersist;
                    ac.Initialize(AudioClientShareMode.Shared, flags, 600_000, 0, stereoFloat, Guid.Empty);
                }

                _audioClient = ac;
                _bufferFrames = ac.BufferSize;
                _renderClient = ac.AudioRenderClient;
                string fbSuffix = FallbackReason != ExclusiveFallbackReason.None ? $" (Exclusive {FallbackReason})" : "";
                InfoText = $"WASAPI Shared Direct · {sr / 1000.0:0.#} kHz stereo · {_device.FriendlyName}{fbSuffix}";
                AppLogger.Info("AudioEngine", $"{InfoText} (mix={ac.MixFormat.SampleRate}Hz/{ac.MixFormat.Channels}ch, buffer={_bufferFrames} frames, event={useEventSync})");
            }

            if (_renderBuf.Length < _bufferFrames * ch)
                _renderBuf = new float[_bufferFrames * ch];

            // Pre-fill initial buffer with silence before unblocking constructor
            FillBuffer(_bufferFrames);
            _initDone.Set();
        }
        catch (Exception ex)
        {
            _initError = ex;
            _initDone.Set();
            CleanupCom();
            return;
        }

        PumpLoop(useEventSync);
        CleanupCom();
    }

    public void Play()
    {
        if (_audioClient != null && !_playing)
        {
            _playing = true;
            try { _audioClient.Start(); }
            catch (Exception ex) { AppLogger.Warn("AudioEngine", $"WASAPI start warning: {ex.Message}"); }
        }
    }

    public void Pause()
    {
        if (_audioClient != null && _playing)
        {
            _playing = false;
            try { _audioClient.Stop(); } catch { }
        }
    }

    public void Stop()
    {
        if (_audioClient != null)
        {
            _playing = false;
            try { _audioClient.Stop(); _audioClient.Reset(); } catch { }
        }
    }

    private void PumpLoop(bool useEventSync)
    {
        long lastWarnTicks = 0;
        int consecutiveFailures = 0;

        while (!_stopRequested)
        {
            if (useEventSync && _eventHandle != null)
                _eventHandle.WaitOne(25);
            else
                Thread.Sleep(10);

            if (_stopRequested) break;
            if (!_playing || _audioClient == null || _renderClient == null) continue;

            try
            {
                int padding = IsExclusiveActive ? 0 : _audioClient.CurrentPadding;
                Volatile.Write(ref _lastPaddingFrames, IsExclusiveActive ? _bufferFrames : padding);
                int writable = IsExclusiveActive ? _bufferFrames : (_bufferFrames - padding);
                if (writable > 0)
                    FillBuffer(writable);
                consecutiveFailures = 0;
            }
            catch (Exception ex)
            {
                consecutiveFailures++;
                long nowTicks = Environment.TickCount64;
                if (nowTicks - lastWarnTicks > 5000)
                {
                    lastWarnTicks = nowTicks;
                    AppLogger.Warn("AudioEngine", $"WASAPI pump warning: {ex.Message}");
                }
                if (consecutiveFailures >= 10)
                {
                    AppLogger.Warn("AudioEngine", "WASAPI device failed repeatedly; requesting output reopen.");
                    _playing = false;
                    OnDeviceError?.Invoke();
                    break;
                }
                Thread.Sleep(25);
            }
        }
    }

    private float NextUniform01()
    {
        uint x = _ditherRng;
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        _ditherRng = x;
        return (x & 0x00FFFFFFu) * (1.0f / 16777216.0f);
    }

    private float NextTpdf(float lsbScale) => (NextUniform01() - NextUniform01()) * lsbScale;

    private void FillBuffer(int frames)
    {
        if (_renderClient == null || frames <= 0) return;
        int ch = _renderChannels;
        int samplesNeeded = frames * ch;
        if (_renderBuf.Length < samplesNeeded)
            _renderBuf = new float[samplesNeeded];

        int read = _playing ? _provider.Read(_renderBuf, 0, samplesNeeded) : 0;
        if (read < samplesNeeded)
            Array.Clear(_renderBuf, read, samplesNeeded - read);

        nint ptr = _renderClient.GetBuffer(frames);
        switch (_encoding)
        {
            case SampleEncoding.Float32:
                Marshal.Copy(_renderBuf, 0, ptr, samplesNeeded);
                break;

            case SampleEncoding.Int32:
            {
                int bytes = samplesNeeded * 4;
                if (_encodeBuf.Length < bytes) _encodeBuf = new byte[bytes];
                var span32 = MemoryMarshal.Cast<byte, int>(_encodeBuf.AsSpan(0, bytes));
                for (int i = 0; i < samplesNeeded; i++)
                {
                    float s = Math.Clamp(_renderBuf[i], -1f, 1f);
                    double v = s * 2147483647.0;
                    span32[i] = (int)Math.Clamp(Math.Round(v), int.MinValue, int.MaxValue);
                }
                Marshal.Copy(_encodeBuf, 0, ptr, bytes);
                break;
            }

            case SampleEncoding.Int24:
            {
                int bytes = samplesNeeded * 3;
                if (_encodeBuf.Length < bytes) _encodeBuf = new byte[bytes];
                const float lsb24 = 1.0f / 8388608.0f;
                for (int i = 0, p = 0; i < samplesNeeded; i++, p += 3)
                {
                    float s = Math.Clamp(_renderBuf[i] + NextTpdf(lsb24), -1f, 1f);
                    int v = Math.Clamp((int)Math.Round(s * 8388607.0), -8388608, 8388607);
                    _encodeBuf[p] = (byte)(v & 0xFF);
                    _encodeBuf[p + 1] = (byte)((v >> 8) & 0xFF);
                    _encodeBuf[p + 2] = (byte)((v >> 16) & 0xFF);
                }
                Marshal.Copy(_encodeBuf, 0, ptr, bytes);
                break;
            }

            case SampleEncoding.Int16:
            {
                int bytes = samplesNeeded * 2;
                if (_encodeBuf.Length < bytes) _encodeBuf = new byte[bytes];
                var span16 = MemoryMarshal.Cast<byte, short>(_encodeBuf.AsSpan(0, bytes));
                const float lsb16 = 1.0f / 32768.0f;
                for (int i = 0; i < samplesNeeded; i++)
                {
                    float s = Math.Clamp(_renderBuf[i] + NextTpdf(lsb16), -1f, 1f);
                    span16[i] = (short)Math.Clamp((int)Math.Round(s * 32767.0), short.MinValue, short.MaxValue);
                }
                Marshal.Copy(_encodeBuf, 0, ptr, bytes);
                break;
            }
        }

        _renderClient.ReleaseBuffer(frames, AudioClientBufferFlags.None);
    }

    private void CleanupCom()
    {
        try { _audioClient?.Stop(); } catch { }
        try { _renderClient?.Dispose(); } catch { }
        try { _audioClient?.Dispose(); } catch { }
        try { _eventHandle?.Dispose(); } catch { }
        try { _device?.Dispose(); } catch { }
        _renderClient = null;
        _audioClient = null;
        _eventHandle = null;
        _device = null;
    }

    public void Dispose()
    {
        _stopRequested = true;
        _playing = false;
        try { _eventHandle?.Set(); } catch { }
        if (_thread != null && _thread.IsAlive && Thread.CurrentThread != _thread)
            _thread.Join(800);
        _initDone.Dispose();
    }
}
