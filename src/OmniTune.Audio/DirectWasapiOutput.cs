using System;
using System.Runtime.InteropServices;
using System.Threading;
using NAudio.CoreAudioApi;
using NAudio.Wave;
using OmniTune.Core;

namespace OmniTune.Audio;

/// <summary>
/// Direct WASAPI Shared/Exclusive audio render output modeled on ShadeTube's WasapiOutput.cpp.
/// Owns all MMDevice / AudioClient / AudioRenderClient COM instances exclusively on a dedicated MTA
/// render thread so WPF STA callers never cause cross-apartment InvalidCastException marshaling errors.
/// </summary>
public sealed class DirectWasapiOutput : IDisposable
{
    private readonly string? _outputDeviceId;
    private readonly ISampleProvider _provider;
    private readonly bool _wantExclusive;

    private Thread? _thread;
    private readonly ManualResetEventSlim _initDone = new(false);
    private Exception? _initError;

    private MMDevice? _device;
    private AudioClient? _audioClient;
    private AudioRenderClient? _renderClient;
    private AutoResetEvent? _eventHandle;
    private WasapiOut? _exclusiveFallback;
    private volatile bool _stopRequested;
    private volatile bool _playing;
    private int _bufferFrames;
    private float[] _renderBuf = new float[8192];

    public string InfoText { get; private set; } = "";
    public PlaybackState PlaybackState =>
        _exclusiveFallback != null ? _exclusiveFallback.PlaybackState : (_playing ? PlaybackState.Playing : PlaybackState.Paused);

    public event Action? OnDeviceError;

    public DirectWasapiOutput(string? outputDeviceId, ISampleProvider provider, bool wantExclusive)
    {
        _outputDeviceId = outputDeviceId;
        _provider = provider ?? throw new ArgumentNullException(nameof(provider));
        _wantExclusive = wantExclusive;

        _thread = new Thread(RenderThreadMain)
        {
            IsBackground = true,
            Priority = ThreadPriority.Highest,
            Name = "OmniTune-WasapiRender"
        };
        _thread.SetApartmentState(ApartmentState.MTA);
        _thread.Start();

        _initDone.Wait();
        if (_initError != null)
            throw _initError;
    }

    public static int GetEndpointMixRate(string? outputDeviceId)
    {
        try
        {
            using var enumerator = new MMDeviceEnumerator();
            MMDevice? device = null;
            if (!string.IsNullOrEmpty(outputDeviceId))
            {
                try { device = enumerator.GetDevice(outputDeviceId); } catch { device = null; }
            }
            device ??= enumerator.GetDefaultAudioEndpoint(DataFlow.Render, Role.Multimedia);
            using (device)
            {
                int sr = device.AudioClient.MixFormat.SampleRate;
                return Math.Clamp(sr, 44100, 192000);
            }
        }
        catch
        {
            return 48000;
        }
    }

    private void RenderThreadMain()
    {
        bool useEventSync = true;
        try
        {
            using var enumerator = new MMDeviceEnumerator();
            MMDevice? device = null;
            if (!string.IsNullOrEmpty(_outputDeviceId))
            {
                try { device = enumerator.GetDevice(_outputDeviceId); } catch { device = null; }
            }
            device ??= enumerator.GetDefaultAudioEndpoint(DataFlow.Render, Role.Multimedia);
            _device = device ?? throw new InvalidOperationException("No audio output device available.");

            if (_wantExclusive)
            {
                try
                {
                    _exclusiveFallback = new WasapiOut(_device, AudioClientShareMode.Exclusive, true, 40);
                    _exclusiveFallback.Init(_provider);
                    InfoText = $"WASAPI Exclusive · {_provider.WaveFormat.SampleRate / 1000.0:0.#} kHz · {_device.FriendlyName}";
                    _initDone.Set();
                    return; // Exclusive WasapiOut runs its own render thread
                }
                catch (Exception ex)
                {
                    AppLogger.Warn("AudioEngine", $"Exclusive mode refused ({ex.Message}); falling back to WASAPI Shared stereo.");
                    _exclusiveFallback?.Dispose();
                    _exclusiveFallback = null;
                }
            }

            // Shared mode: initialize AudioClient directly on this MTA thread with 2ch IEEE float + AutoConvertPcm.
            int sr = _provider.WaveFormat.SampleRate;
            int ch = _provider.WaveFormat.Channels;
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
            if (_renderBuf.Length < _bufferFrames * ch)
                _renderBuf = new float[_bufferFrames * ch];

            InfoText = $"WASAPI Shared Direct · {sr / 1000.0:0.#} kHz stereo · {_device.FriendlyName}";
            AppLogger.Info("AudioEngine", $"{InfoText} (mix={ac.MixFormat.SampleRate}Hz/{ac.MixFormat.Channels}ch, buffer={_bufferFrames} frames, event={useEventSync})");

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
        if (_exclusiveFallback != null)
        {
            _exclusiveFallback.Play();
            return;
        }
        if (_audioClient != null && !_playing)
        {
            _playing = true;
            try { _audioClient.Start(); }
            catch (Exception ex) { AppLogger.Warn("AudioEngine", $"WASAPI start warning: {ex.Message}"); }
        }
    }

    public void Pause()
    {
        if (_exclusiveFallback != null)
        {
            _exclusiveFallback.Pause();
            return;
        }
        if (_audioClient != null && _playing)
        {
            _playing = false;
            try { _audioClient.Stop(); } catch { }
        }
    }

    public void Stop()
    {
        if (_exclusiveFallback != null)
        {
            _exclusiveFallback.Stop();
            return;
        }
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
                int padding = _audioClient.CurrentPadding;
                int writable = _bufferFrames - padding;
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

    private void FillBuffer(int frames)
    {
        if (_renderClient == null || frames <= 0) return;
        int ch = _provider.WaveFormat.Channels;
        int samplesNeeded = frames * ch;
        if (_renderBuf.Length < samplesNeeded)
            _renderBuf = new float[samplesNeeded];

        int read = _playing ? _provider.Read(_renderBuf, 0, samplesNeeded) : 0;
        if (read < samplesNeeded)
            Array.Clear(_renderBuf, read, samplesNeeded - read);

        nint ptr = _renderClient.GetBuffer(frames);
        Marshal.Copy(_renderBuf, 0, ptr, samplesNeeded);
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

        if (_exclusiveFallback != null)
        {
            try { _exclusiveFallback.Stop(); _exclusiveFallback.Dispose(); } catch { }
            _exclusiveFallback = null;
        }
        _initDone.Dispose();
    }
}
