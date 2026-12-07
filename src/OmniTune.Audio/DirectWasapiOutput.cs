using System;
using System.Runtime.InteropServices;
using System.Threading;
using NAudio.CoreAudioApi;
using NAudio.Wave;
using OmniTune.Core;

namespace OmniTune.Audio;

/// <summary>
/// Direct WASAPI Shared/Exclusive audio render output modeled on ShadeTube's WasapiOutput.cpp.
/// Initializes shared-mode endpoints with stereo 32-bit IEEE float + AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM
/// at the endpoint's native MixFormat sample rate, preventing NAudio's ResamplerDmoStream from upmixing
/// stereo music to 7.1 surround channels on virtual audio devices like SteelSeries Sonar.
/// </summary>
public sealed class DirectWasapiOutput : IDisposable
{
    private readonly ISampleProvider _provider;
    private readonly MMDevice _device;
    private readonly bool _wantExclusive;

    private AudioClient? _audioClient;
    private AudioRenderClient? _renderClient;
    private AutoResetEvent? _eventHandle;
    private WasapiOut? _exclusiveFallback;
    private Thread? _thread;
    private volatile bool _stopRequested;
    private volatile bool _playing;
    private int _bufferFrames;
    private float[] _renderBuf = new float[8192];

    public string InfoText { get; private set; } = "";
    public PlaybackState PlaybackState =>
        _exclusiveFallback != null ? _exclusiveFallback.PlaybackState : (_playing ? PlaybackState.Playing : PlaybackState.Paused);

    public DirectWasapiOutput(MMDevice device, ISampleProvider provider, bool wantExclusive)
    {
        _device = device ?? throw new ArgumentNullException(nameof(device));
        _provider = provider ?? throw new ArgumentNullException(nameof(provider));
        _wantExclusive = wantExclusive;
        InitializeOutput();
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
            int sr = device.AudioClient.MixFormat.SampleRate;
            return Math.Clamp(sr, 44100, 192000);
        }
        catch
        {
            return 48000;
        }
    }

    private void InitializeOutput()
    {
        if (_wantExclusive)
        {
            try
            {
                _exclusiveFallback = new WasapiOut(_device, AudioClientShareMode.Exclusive, true, 40);
                _exclusiveFallback.Init(_provider);
                InfoText = $"WASAPI Exclusive · {_provider.WaveFormat.SampleRate / 1000.0:0.#} kHz · {_device.FriendlyName}";
                return;
            }
            catch (Exception ex)
            {
                AppLogger.Warn("AudioEngine", $"Exclusive mode refused ({ex.Message}); falling back to WASAPI Shared stereo.");
                _exclusiveFallback?.Dispose();
                _exclusiveFallback = null;
            }
        }

        // Shared mode: initialize AudioClient directly with 2ch IEEE float + AutoConvertPcm (matching ShadeTube WasapiOutput::openShared).
        // Never use ResamplerDmoStream 2ch -> 8ch upmixing!
        int sr = _provider.WaveFormat.SampleRate;
        int ch = _provider.WaveFormat.Channels;
        var stereoFloat = WaveFormat.CreateIeeeFloatWaveFormat(sr, ch);

        var ac = _device.AudioClient;
        bool useEventSync = true;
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

        // Pre-fill initial buffer with silence before starting pump thread
        FillBuffer(_bufferFrames);

        _stopRequested = false;
        _thread = new Thread(() => PumpLoop(useEventSync))
        {
            IsBackground = true,
            Priority = ThreadPriority.Highest,
            Name = "OmniTune-WasapiRender"
        };
        _thread.Start();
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
            _audioClient.Start();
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
            }
            catch (Exception ex)
            {
                AppLogger.Warn("AudioEngine", $"WASAPI pump warning: {ex.Message}");
                Thread.Sleep(20);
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

    public void Dispose()
    {
        _stopRequested = true;
        _playing = false;
        _eventHandle?.Set();
        if (_thread != null && _thread.IsAlive)
            _thread.Join(500);

        if (_exclusiveFallback != null)
        {
            try { _exclusiveFallback.Stop(); _exclusiveFallback.Dispose(); } catch { }
            _exclusiveFallback = null;
        }

        try { _audioClient?.Stop(); } catch { }
        _renderClient?.Dispose();
        _audioClient?.Dispose();
        _eventHandle?.Dispose();
        _device.Dispose();
    }
}
