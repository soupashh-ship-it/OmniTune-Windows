using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Net.Http;
using System.Text;
using System.Threading;
using System.Threading.Tasks;
using Concentus;
using Concentus.Oggfile;
using Concentus.Structs;
using NAudio.CoreAudioApi;
using NAudio.Wave;
using NAudio.Wave.SampleProviders;
using OmniTune.Audio.Dsp;
using OmniTune.Core;

namespace OmniTune.Audio;

public enum AudioEngineState { Idle, Loading, Playing, Paused, Ended, Error }

public sealed record OutputDeviceInfo(string Id, string Name, bool IsDefault);

public sealed class StreamSource
{
    public string Url { get; set; } = "";
    public string LocalPath { get; set; } = "";
    public string MimeType { get; set; } = "";
    public long DurationMsHint { get; set; }
    public long StartAtMs { get; set; }
    public float GainDb { get; set; }
    public int CrossfadeMs { get; set; }
    public string Transition { get; set; } = "smart";
    public float Speed { get; set; } = 1.0f;
    public bool Live { get; set; }
    public bool SpeechVoiceBoost { get; set; }
    public bool SpeechTrimSilence { get; set; }
    public ulong Tag { get; set; }
    public Action<string>? OnCachedLocalFile { get; set; }
}

internal sealed class OggOpusSampleProvider : ISampleProvider, IDisposable
{
    private readonly Stream _stream;
    private readonly IOpusDecoder _decoder;
    private readonly OpusOggReadStream _ogg;
    private readonly float[] _pcmBuffer = new float[5760 * 2];
    private int _pcmPos;
    private int _pcmLen;

    public WaveFormat WaveFormat { get; } = WaveFormat.CreateIeeeFloatWaveFormat(48000, 2);

    public OggOpusSampleProvider(Stream stream)
    {
        _stream = stream;
        _decoder = OpusCodecFactory.CreateDecoder(48000, 2);
        _ogg = new OpusOggReadStream(_decoder, _stream);
    }

    public int Read(float[] buffer, int offset, int count)
    {
        int written = 0;
        while (written < count)
        {
            if (_pcmPos >= _pcmLen)
            {
                if (!_ogg.HasNextPacket) break;
                var packet = _ogg.DecodeNextPacket();
                if (packet == null || packet.Length == 0) continue;
                int samples = Math.Min(packet.Length, _pcmBuffer.Length);
                for (int i = 0; i < samples; i++)
                    _pcmBuffer[i] = packet[i] / 32768f;
                _pcmPos = 0;
                _pcmLen = samples;
            }
            int toCopy = Math.Min(count - written, _pcmLen - _pcmPos);
            Array.Copy(_pcmBuffer, _pcmPos, buffer, offset + written, toCopy);
            _pcmPos += toCopy;
            written += toCopy;
        }
        return written;
    }

    public void Dispose() => _stream.Dispose();
}

internal sealed class ActiveTrackSlot : IDisposable
{
    public StreamSource Source { get; init; } = new();
    public WaveStream? WaveStream { get; set; }
    public ISampleProvider? SampleProvider { get; set; }
    public IDisposable? ExtraDisposable { get; set; }
    public ProgressiveBuffer? Buffer { get; set; }
    public string TempFileToDelete { get; set; } = "";
    public long EditOffsetMs { get; init; }
    public long DurationMs { get; set; }
    public long SamplesPlayed { get; set; }
    public int SampleRate { get; set; } = 48000;
    public int Channels { get; set; } = 2;
    public double PositionMs => SampleRate > 0 ? SamplesPlayed * 1000.0 / (SampleRate * Channels) : 0;

    public WsolaTimeStretchSampleProvider? TimeStretch { get; set; }
    public Action? OnSeekReset { get; set; }

    public void SeekMs(long ms)
    {
        if (WaveStream == null || !WaveStream.CanSeek) return;
        ms = Math.Clamp(ms, 0, Math.Max(0, DurationMs));
        long maxWaveMs = (long)WaveStream.TotalTime.TotalMilliseconds;
        long physMs = EditOffsetMs > 0 && maxWaveMs > EditOffsetMs ? Math.Clamp(ms + EditOffsetMs, 0, maxWaveMs) : ms;
        WaveStream.CurrentTime = TimeSpan.FromMilliseconds(physMs);
        SamplesPlayed = (long)(ms / 1000.0 * SampleRate * Channels);
        TimeStretch?.Clear();
        OnSeekReset?.Invoke();
    }

    public void Dispose()
    {
        WaveStream?.Dispose();
        ExtraDisposable?.Dispose();
        Buffer?.Dispose();
        if (!string.IsNullOrEmpty(TempFileToDelete))
        {
            try { if (File.Exists(TempFileToDelete)) File.Delete(TempFileToDelete); } catch { }
        }
    }
}

public sealed class AudioEngine : ISampleProvider, IDisposable
{
    private readonly object _lock = new();
    private DirectWasapiOutput? _output;
    private ActiveTrackSlot? _current;
    private ActiveTrackSlot? _nextPreloaded;
    private ActiveTrackSlot? _crossfadingOut;
    private ActiveTrackSlot? _previewSlot;

    private readonly Equalizer10Band _eq = new();
    private readonly ParametricEqProcessor _peq = new();
    private readonly SpeechProcessor _speech = new();
    private readonly LookAheadLimiter _limiter = new();
    private readonly SpectrumAndWaveTap _tap = new();
    private readonly AutoMixBassSwapMixer _autoMix = new();

    private CancellationTokenSource? _loadCts;
    private CancellationTokenSource? _previewCts;
    private CancellationTokenSource? _radioCts;
    private readonly CancellationTokenSource _disposeCts = new();

    private float[] _preBuf = [];
    private float[] _mainBuf = [];
    private float[] _outBuf = [];
    private float _volume = 0.7f;
    private float _focusGain = 1.0f;
    private float _focusGainTarget = 1.0f;
    private readonly AudioFocusRules _focusRules = new();
    private readonly Stopwatch _focusClock = Stopwatch.StartNew();
    private AudioFocusWatcher? _focusWatcher;
    private float _crossfadeProgress;
    private float _crossfadeTotalSamples;
    private float _previewFade = 0f;
    private bool _previewActive;
    private long _previewSamplesPlayed;
    private long _previewMaxSamples;
    private string _activeOutputInfo = "WASAPI Shared · 48 kHz";

    public WaveFormat WaveFormat { get; private set; } = WaveFormat.CreateIeeeFloatWaveFormat(48000, 2);
    public AudioEngineState State { get; private set; } = AudioEngineState.Idle;
    public string OutputInfo => _activeOutputInfo;
    public long SilenceTrimmedMs => _speech.SilenceTrimmedMs;
    public const long PreviewLimitMs = 20_000;
    public long PreviewElapsedMs { get; private set; }

    public event Action<AudioEngineState, ulong>? OnStateChanged;
    public event Action<ulong, ulong>? OnTrackEnded;
    public event Action<string, ulong>? OnError;
    public event Action<string, ulong>? OnLiveTitleChanged;
    public event Action<AudioEngineState, ulong>? OnPreviewStateChanged;

    public AudioEngine()
    {
        _volume = Math.Clamp(AppSettings.Current.Volume, 0f, 1f);
        int mixRate = DirectWasapiOutput.GetEndpointMixRate(AppSettings.Current.OutputDeviceId);
        WaveFormat = WaveFormat.CreateIeeeFloatWaveFormat(mixRate, 2);
        _activeOutputInfo = $"WASAPI Shared Direct · {mixRate / 1000.0:0.#} kHz stereo";
        ApplySettings();
        StartDeviceAndFocusWatcher();
    }

    public void SetSpeed(float speed)
    {
        lock (_lock)
        {
            if (_current != null)
            {
                _current.Source.Speed = Math.Clamp(speed, 0.5f, 2.0f);
                _current.TimeStretch?.SetTempo(_current.Source.Speed);
            }
        }
    }

    private void StartDeviceAndFocusWatcher()
    {
        var s = AppSettings.Current;
        SyncFocusRulesOptions();
        _focusWatcher = new AudioFocusWatcher(
            HandleFocusEvent,
            s.OutputDeviceId,
            AudioFocusRules.ParseCallMode(s.CallAction) != FocusCallMode.Nothing);
    }

    private void SyncFocusRulesOptions()
    {
        var s = AppSettings.Current;
        _focusRules.PauseOnLoss = s.PauseOnDeviceLoss;
        _focusRules.ResumeOnReturn = s.ResumeOnDeviceReturn;
        _focusRules.Calls = AudioFocusRules.ParseCallMode(s.CallAction);
    }

    public void NotifyUserChangedPlayback()
    {
        lock (_lock)
            _focusRules.NotifyUserChangedPlayback();
    }

    private void HandleFocusEvent(AudioFocusWatcher.FocusEvent ev)
    {
        FocusAction act = FocusAction.None;
        lock (_lock)
        {
            SyncFocusRulesOptions();
            bool playing = State is AudioEngineState.Playing or AudioEngineState.Loading;
            bool paused = State == AudioEngineState.Paused;
            long nowMs = _focusClock.ElapsedMilliseconds;

            switch (ev.Kind)
            {
                case AudioFocusWatcher.EventKind.Init:
                    _focusRules.Init(ev.Device, AppSettings.Current.OutputDeviceId, ev.Active);
                    break;
                case AudioFocusWatcher.EventKind.DefaultChanged:
                    act = _focusRules.OnDefaultChanged(ev.Device, playing, paused, nowMs);
                    break;
                case AudioFocusWatcher.EventKind.StateChanged:
                    act = _focusRules.OnDeviceStateChanged(ev.Device, ev.Active, playing, paused, nowMs);
                    break;
                case AudioFocusWatcher.EventKind.CallStarted:
                    act = _focusRules.OnCallStarted(playing);
                    break;
                case AudioFocusWatcher.EventKind.CallEnded:
                    act = _focusRules.OnCallEnded(paused);
                    break;
            }
        }

        switch (act)
        {
            case FocusAction.Pause:
                PauseInternal(userInitiated: false);
                AppLogger.Info("AudioFocus", "Paused playback on audio focus / device loss");
                break;
            case FocusAction.Resume:
                ReopenOutputDevice();
                PlayInternal(userInitiated: false);
                AppLogger.Info("AudioFocus", "Resumed playback on device return / call end");
                break;
            case FocusAction.Duck:
                _focusGainTarget = 0.25f;
                break;
            case FocusAction.Unduck:
                _focusGainTarget = 1.0f;
                break;
        }
    }

    public static List<OutputDeviceInfo> GetOutputDevices()
    {
        var list = new List<OutputDeviceInfo>();
        try
        {
            using var enumerator = new MMDeviceEnumerator();
            var def = enumerator.HasDefaultAudioEndpoint(DataFlow.Render, Role.Multimedia)
                ? enumerator.GetDefaultAudioEndpoint(DataFlow.Render, Role.Multimedia).ID
                : "";
            foreach (var dev in enumerator.EnumerateAudioEndPoints(DataFlow.Render, DeviceState.Active))
                list.Add(new OutputDeviceInfo(dev.ID, dev.FriendlyName, dev.ID == def));
        }
        catch { }
        return list;
    }

    public float Volume
    {
        get => _volume;
        set => _volume = Math.Clamp(value, 0f, 1f);
    }

    public long PositionMs
    {
        get { lock (_lock) return _current != null ? (long)_current.PositionMs : 0; }
    }

    public long DurationMs
    {
        get { lock (_lock) return _current?.DurationMs ?? 0; }
    }

    public float BufferFraction
    {
        get { lock (_lock) return _current?.Buffer?.Fraction ?? (_current != null ? 1f : 0f); }
    }

    public ulong CurrentTag
    {
        get { lock (_lock) return _current?.Source.Tag ?? 0; }
    }

    public void ApplySettings()
    {
        var s = AppSettings.Current;
        _eq.Configure(s.EqEnabled, s.EqGains, s.EqPreampDb, WaveFormat.SampleRate);
        _speech.Configure(WaveFormat.SampleRate, s.PodcastVoiceBoost, s.PodcastTrimSilence);

        var allPeq = PeqProfile.GetAllProfiles();
        var devId = string.IsNullOrEmpty(s.OutputDeviceId) ? "default" : s.OutputDeviceId;
        if (s.DeviceEqProfiles.TryGetValue(devId, out var profName))
        {
            var match = allPeq.FirstOrDefault(p => p.Name == profName);
            _peq.SetProfile(match, WaveFormat.SampleRate);
        }
        else
        {
            _peq.SetProfile(null, WaveFormat.SampleRate);
        }

        lock (_lock)
        {
            SyncFocusRulesOptions();
            if (_focusRules.Calls == FocusCallMode.Nothing && !_focusRules.IsDucked)
                _focusGainTarget = 1.0f;
        }
        _focusWatcher?.UpdateSettings(
            s.OutputDeviceId,
            AudioFocusRules.ParseCallMode(s.CallAction) != FocusCallMode.Nothing);
    }

    public void ReopenOutputDevice()
    {
        lock (_lock)
        {
            bool wasPlaying = State == AudioEngineState.Playing;
            DisposeOutput();
            int mixRate = DirectWasapiOutput.GetEndpointMixRate(AppSettings.Current.OutputDeviceId);
            if (mixRate != WaveFormat.SampleRate)
            {
                WaveFormat = WaveFormat.CreateIeeeFloatWaveFormat(mixRate, 2);
                ApplySettings();
            }
            EnsureOutputStarted(wasPlaying);
        }
    }

    private void EnsureOutputStarted(bool play)
    {
        if (_output != null)
        {
            if (play && _output.PlaybackState != PlaybackState.Playing) _output.Play();
            return;
        }
        var s = AppSettings.Current;
        try
        {
            int devMixRate = DirectWasapiOutput.GetEndpointMixRate(s.OutputDeviceId);
            if (devMixRate != WaveFormat.SampleRate)
            {
                WaveFormat = WaveFormat.CreateIeeeFloatWaveFormat(devMixRate, 2);
                ApplySettings();
            }

            _output = new DirectWasapiOutput(s.OutputDeviceId, this, s.ExclusiveAudio);
            _output.OnDeviceError += () => _ = Task.Run(ReopenOutputDevice);
            _activeOutputInfo = _output.InfoText;
            if (play) _output.Play();
        }
        catch (Exception ex)
        {
            _activeOutputInfo = "No active audio device";
            AppLogger.Error("AudioEngine", "Failed to open WASAPI device", ex);
            OnError?.Invoke(ex.Message, CurrentTag);
        }
    }

    public async Task<bool> OpenAsync(StreamSource source, CancellationToken externalCt = default, bool suppressErrorEvent = false)
    {
        _loadCts?.Cancel();
        _radioCts?.Cancel();
        _loadCts = CancellationTokenSource.CreateLinkedTokenSource(externalCt);
        var ct = _loadCts.Token;

        // Release old track & stale preloaded next track immediately so finishing audio cannot race with loading.
        lock (_lock)
        {
            _current?.Dispose();
            _current = null;
            _nextPreloaded?.Dispose();
            _nextPreloaded = null;
            _crossfadingOut?.Dispose();
            _crossfadingOut = null;
        }

        SetState(AudioEngineState.Loading, source.Tag);
        try
        {
            if (source.Live)
            {
                await OpenLiveRadioAsync(source, ct);
                return !ct.IsCancellationRequested;
            }

            var slot = await BuildSlotAsync(source, ct);
            if (ct.IsCancellationRequested)
            {
                slot.Dispose();
                return false;
            }

            lock (_lock)
            {
                _current?.Dispose();
                _crossfadingOut?.Dispose();
                _crossfadingOut = null;
                _current = slot;
                _speech.Configure(WaveFormat.SampleRate, source.SpeechVoiceBoost, source.SpeechTrimSilence);
                _speech.ResetTrimmer();
                EnsureOutputStarted(true);
            }
            SetState(AudioEngineState.Playing, source.Tag);
            return true;
        }
        catch (OperationCanceledException) { return false; }
        catch (Exception ex)
        {
            AppLogger.Error("AudioEngine", $"Failed to open source {source.Url}", ex);
            SetState(AudioEngineState.Error, source.Tag);
            if (!suppressErrorEvent)
                OnError?.Invoke(ex.Message, source.Tag);
            return false;
        }
    }

    public async Task PreloadNextAsync(StreamSource source, CancellationToken ct = default)
    {
        try
        {
            var slot = await BuildSlotAsync(source, ct);
            if (ct.IsCancellationRequested) { slot.Dispose(); return; }
            lock (_lock)
            {
                _nextPreloaded?.Dispose();
                _nextPreloaded = slot;
            }
        }
        catch { }
    }

    public void ClearPreload()
    {
        lock (_lock)
        {
            _nextPreloaded?.Dispose();
            _nextPreloaded = null;
        }
    }

    public static async Task DownloadStreamAsync(string url, string destPath, Action<long, long>? onProgress, CancellationToken ct)
    {
        string ua = url.Contains("c=IOS", StringComparison.OrdinalIgnoreCase)
            ? "com.google.ios.youtube/20.10.4 (iPhone16,2; U; CPU iOS 18_3_2 like Mac OS X;)"
            : url.Contains("c=ANDROID_VR", StringComparison.OrdinalIgnoreCase)
                ? "com.google.android.apps.youtube.vr.oculus/1.61.48 (Linux; U; Android 12L; eureka-user Build/SQ3A.220605.009.A1) gzip"
                : url.Contains("c=ANDROID", StringComparison.OrdinalIgnoreCase)
                    ? "com.google.android.youtube/21.26.364 (Linux; U; Android 11) gzip"
                    : "Mozilla/5.0 (Macintosh; Intel Mac OS X 15_7_3) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/26.0 Safari/605.1.15";

        bool isGoogleVideo = url.Contains("googlevideo.com", StringComparison.OrdinalIgnoreCase);
        long clen = 0;
        var clenMatch = System.Text.RegularExpressions.Regex.Match(url, @"[?&]clen=(\d+)");
        if (clenMatch.Success) long.TryParse(clenMatch.Groups[1].Value, out clen);

        try
        {
            await using var fs = new FileStream(destPath, FileMode.Create, FileAccess.Write, FileShare.None, 65536, useAsync: true);
            if (isGoogleVideo && clen > 0)
            {
                const int chunkSize = 512 * 1024;
                long offset = 0;
                while (offset < clen)
                {
                    ct.ThrowIfCancellationRequested();
                    long end = Math.Min(clen - 1, offset + chunkSize - 1);
                    var sep = url.Contains('?') ? "&" : "?";
                    using var req = new HttpRequestMessage(HttpMethod.Get, $"{url}{sep}range={offset}-{end}");
                    req.Headers.TryAddWithoutValidation("User-Agent", ua);
                    using var resp = await HttpHelper.NeutralClient.SendAsync(req, HttpCompletionOption.ResponseHeadersRead, ct);
                    resp.EnsureSuccessStatusCode();
                    await using var net = await resp.Content.ReadAsStreamAsync(ct);
                    var buf = new byte[65536];
                    long chunkRead = 0;
                    int n;
                    while ((n = await net.ReadAsync(buf, ct)) > 0)
                    {
                        await fs.WriteAsync(buf.AsMemory(0, n), ct);
                        chunkRead += n;
                    }
                    if (chunkRead == 0) break;
                    offset += chunkRead;
                    onProgress?.Invoke(offset, clen);
                }
            }
            else
            {
                using var req = new HttpRequestMessage(HttpMethod.Get, url);
                req.Headers.TryAddWithoutValidation("User-Agent", ua);
                using var resp = await HttpHelper.NeutralClient.SendAsync(req, HttpCompletionOption.ResponseHeadersRead, ct);
                resp.EnsureSuccessStatusCode();
                long total = resp.Content.Headers.ContentLength ?? 0;
                await using var net = await resp.Content.ReadAsStreamAsync(ct);
                var buf = new byte[65536];
                long readTotal = 0;
                int n;
                while ((n = await net.ReadAsync(buf, ct)) > 0)
                {
                    await fs.WriteAsync(buf.AsMemory(0, n), ct);
                    readTotal += n;
                    if (total > 0) onProgress?.Invoke(readTotal, total);
                }
            }
        }
        catch
        {
            try { if (File.Exists(destPath)) File.Delete(destPath); } catch { }
            throw;
        }
    }

    private async Task<ActiveTrackSlot> BuildSlotAsync(StreamSource source, CancellationToken ct)
    {
        string pathToOpen = source.LocalPath;
        ProgressiveBuffer? progBuffer = null;

        if (string.IsNullOrEmpty(pathToOpen) && !string.IsNullOrEmpty(source.Url))
        {
            progBuffer = new ProgressiveBuffer(source.Url, source.MimeType, 0, source.OnCachedLocalFile);
            progBuffer.Start();
            long totalLen = await progBuffer.WaitForLengthAsync(ct);
            if (ct.IsCancellationRequested || totalLen <= 0)
            {
                string err = progBuffer.Failed ? progBuffer.ErrorMessage : "Stream length unavailable";
                progBuffer.Dispose();
                if (ct.IsCancellationRequested) throw new OperationCanceledException(ct);
                throw new InvalidDataException($"Progressive stream failed ({err})");
            }
        }
        else if (string.IsNullOrEmpty(pathToOpen) || !File.Exists(pathToOpen))
        {
            throw new FileNotFoundException("Audio source file not available", pathToOpen);
        }

        return await Task.Run(() =>
        {
            WaveStream? waveStream = null;
            ISampleProvider sampleProvider;
            IDisposable? extra = null;
            long editOffsetMs = 0;

            try
            {
                ct.ThrowIfCancellationRequested();
                bool isOggOrOpus = (!string.IsNullOrEmpty(pathToOpen) && (
                                        pathToOpen.EndsWith(".ogg", StringComparison.OrdinalIgnoreCase) ||
                                        pathToOpen.EndsWith(".opus", StringComparison.OrdinalIgnoreCase)))
                                    || source.MimeType.Contains("ogg", StringComparison.OrdinalIgnoreCase);

                if (isOggOrOpus)
                {
                    Stream oggStream = progBuffer != null ? progBuffer.OpenView() : File.OpenRead(pathToOpen);
                    try
                    {
                        var ogg = new OggOpusSampleProvider(oggStream);
                        extra = ogg;
                        sampleProvider = ogg;
                    }
                    catch
                    {
                        oggStream.Dispose();
                        if (!string.IsNullOrEmpty(pathToOpen))
                        {
                            var afr = new AudioFileReader(pathToOpen);
                            waveStream = afr;
                            sampleProvider = afr;
                        }
                        else
                        {
                            var view = progBuffer!.OpenView();
                            var mf = new StreamMediaFoundationReader(view);
                            extra = view;
                            waveStream = mf;
                            sampleProvider = mf.ToSampleProvider();
                        }
                    }
                }
                else if (progBuffer != null)
                {
                    var view = progBuffer.OpenView();
                    var editFix = Fmp4EditFixStream.TryCreate(view);
                    if (editFix != null)
                    {
                        editOffsetMs = editFix.EditUs / 1000;
                        AppLogger.Info("AudioEngine", $"Patched progressive fMP4 edit list ({editFix.EditUs / 1000.0:0.0} ms) for MediaFoundation");
                        var mf = new StreamMediaFoundationReader(editFix);
                        extra = editFix;
                        waveStream = mf;
                        if (editOffsetMs > 0 && mf.CanSeek && mf.TotalTime.TotalMilliseconds > editOffsetMs + 100)
                            mf.CurrentTime = TimeSpan.FromMilliseconds(editOffsetMs);
                        sampleProvider = mf.ToSampleProvider();
                    }
                    else
                    {
                        view.Position = 0;
                        var mf = new StreamMediaFoundationReader(view);
                        extra = view;
                        waveStream = mf;
                        sampleProvider = mf.ToSampleProvider();
                    }
                }
                else
                {
                    var editFix = Fmp4EditFixStream.TryCreate(pathToOpen);
                    if (editFix != null)
                    {
                        editOffsetMs = editFix.EditUs / 1000;
                        AppLogger.Info("AudioEngine", $"Patched fragmented MP4 edit list ({editFix.EditUs / 1000.0:0.0} ms) for MediaFoundation");
                        var mf = new StreamMediaFoundationReader(editFix);
                        extra = editFix;
                        waveStream = mf;
                        if (editOffsetMs > 0 && mf.CanSeek && mf.TotalTime.TotalMilliseconds > editOffsetMs + 100)
                            mf.CurrentTime = TimeSpan.FromMilliseconds(editOffsetMs);
                        sampleProvider = mf.ToSampleProvider();
                    }
                    else
                    {
                        var mf = new MediaFoundationReader(pathToOpen);
                        waveStream = mf;
                        sampleProvider = mf.ToSampleProvider();
                    }
                }

                if (sampleProvider.WaveFormat.Channels == 1)
                    sampleProvider = new MonoToStereoSampleProvider(sampleProvider);

                KaiserResamplerSampleProvider? resampler = null;
                if (sampleProvider.WaveFormat.SampleRate != WaveFormat.SampleRate)
                {
                    resampler = new KaiserResamplerSampleProvider(sampleProvider, WaveFormat.SampleRate);
                    sampleProvider = resampler;
                }

                var stretch = new WsolaTimeStretchSampleProvider(sampleProvider, source.Speed);
                sampleProvider = stretch;

                // Validate seekable decoders produce samples so broken/empty streams are caught before playback & cache storage.
                if (waveStream != null && waveStream.CanSeek)
                {
                    var probeBuf = new float[2048];
                    int probeRead = sampleProvider.Read(probeBuf, 0, probeBuf.Length);
                    if (probeRead <= 0)
                        throw new InvalidDataException($"Decoder produced zero audio samples for {(progBuffer != null ? source.Url : Path.GetFileName(pathToOpen))}");
                    long startMs = editOffsetMs > 0 && waveStream.TotalTime.TotalMilliseconds > editOffsetMs + 100 ? editOffsetMs : 0;
                    waveStream.CurrentTime = TimeSpan.FromMilliseconds(startMs);
                    resampler?.Reset();
                    stretch.Clear();
                }

                long rawDurMs = waveStream != null ? (long)waveStream.TotalTime.TotalMilliseconds : source.DurationMsHint;
                long durMs = rawDurMs > editOffsetMs ? rawDurMs - editOffsetMs : rawDurMs;
                return new ActiveTrackSlot
                {
                    Source = source,
                    WaveStream = waveStream,
                    SampleProvider = sampleProvider,
                    ExtraDisposable = extra,
                    Buffer = progBuffer,
                    EditOffsetMs = editOffsetMs,
                    TimeStretch = stretch,
                    OnSeekReset = resampler != null ? resampler.Reset : null,
                    DurationMs = durMs > 0 ? durMs : source.DurationMsHint,
                    SampleRate = WaveFormat.SampleRate,
                    Channels = 2
                };
            }
            catch
            {
                waveStream?.Dispose();
                extra?.Dispose();
                progBuffer?.Dispose();
                throw;
            }
        }, ct);
    }

    private async Task OpenLiveRadioAsync(StreamSource source, CancellationToken ct)
    {
        _radioCts = CancellationTokenSource.CreateLinkedTokenSource(ct);
        var rct = _radioCts.Token;

        var buffered = new BufferedWaveProvider(new WaveFormat(44100, 16, 2))
        {
            BufferDuration = TimeSpan.FromSeconds(15),
            DiscardOnBufferOverflow = true
        };
        ISampleProvider sp = buffered.ToSampleProvider();
        if (sp.WaveFormat.SampleRate != WaveFormat.SampleRate)
            sp = new KaiserResamplerSampleProvider(sp, WaveFormat.SampleRate);

        lock (_lock)
        {
            _current?.Dispose();
            _current = new ActiveTrackSlot
            {
                Source = source,
                SampleProvider = sp,
                DurationMs = 0,
                SampleRate = WaveFormat.SampleRate,
                Channels = 2
            };
            EnsureOutputStarted(true);
        }
        SetState(AudioEngineState.Playing, source.Tag);

        _ = Task.Run(async () =>
        {
            try
            {
                using var req = new HttpRequestMessage(HttpMethod.Get, source.Url);
                req.Headers.Add("Icy-MetaData", "1");
                using var resp = await HttpHelper.Client.SendAsync(req, HttpCompletionOption.ResponseHeadersRead, rct);
                resp.EnsureSuccessStatusCode();
                int metaInt = 0;
                if (resp.Headers.TryGetValues("icy-metaint", out var vals) && int.TryParse(vals.FirstOrDefault(), out var mi))
                    metaInt = mi;

                using var netStream = await resp.Content.ReadAsStreamAsync(rct);
                using var mp3Buffer = new MemoryStream();
                var readBuf = new byte[16384];
                int audioBytesUntilMeta = metaInt;

                IMp3FrameDecompressor? decompressor = null;
                while (!rct.IsCancellationRequested)
                {
                    int n = await netStream.ReadAsync(readBuf, rct);
                    if (n <= 0) break;

                    int pos = 0;
                    while (pos < n)
                    {
                        if (metaInt > 0 && audioBytesUntilMeta == 0)
                        {
                            int metaLen = readBuf[pos++] * 16;
                            if (metaLen > 0)
                            {
                                var metaBytes = new byte[Math.Min(metaLen, n - pos)];
                                Array.Copy(readBuf, pos, metaBytes, 0, metaBytes.Length);
                                pos += metaBytes.Length;
                                var metaStr = Encoding.UTF8.GetString(metaBytes).TrimEnd('\0');
                                var marker = "StreamTitle='";
                                int idx = metaStr.IndexOf(marker, StringComparison.OrdinalIgnoreCase);
                                if (idx >= 0)
                                {
                                    int end = metaStr.IndexOf("';", idx + marker.Length, StringComparison.Ordinal);
                                    var title = end > idx ? metaStr[(idx + marker.Length)..end] : metaStr[(idx + marker.Length)..];
                                    OnLiveTitleChanged?.Invoke(title.Trim(), source.Tag);
                                }
                            }
                            audioBytesUntilMeta = metaInt;
                            continue;
                        }

                        int chunk = metaInt > 0 ? Math.Min(n - pos, audioBytesUntilMeta) : (n - pos);
                        mp3Buffer.Write(readBuf, pos, chunk);
                        pos += chunk;
                        if (metaInt > 0) audioBytesUntilMeta -= chunk;
                    }

                    mp3Buffer.Position = 0;
                    try
                    {
                        while (mp3Buffer.Length - mp3Buffer.Position >= 2048)
                        {
                            var frame = Mp3Frame.LoadFromStream(mp3Buffer);
                            if (frame == null) break;
                            decompressor ??= new AcmMp3FrameDecompressor(new Mp3WaveFormat(frame.SampleRate, frame.ChannelMode == ChannelMode.Mono ? 1 : 2, frame.FrameLength, frame.BitRate));
                            var pcm = new byte[16384];
                            int dec = decompressor.DecompressFrame(frame, pcm, 0);
                            if (dec > 0) buffered.AddSamples(pcm, 0, dec);
                        }
                        var rem = mp3Buffer.ToArray()[(int)mp3Buffer.Position..];
                        mp3Buffer.SetLength(0);
                        mp3Buffer.Write(rem, 0, rem.Length);
                    }
                    catch { mp3Buffer.SetLength(0); }
                }
            }
            catch (Exception ex) when (ex is not OperationCanceledException)
            {
                OnError?.Invoke(ex.Message, source.Tag);
            }
        }, rct);
    }

    public async Task StartPreviewAsync(StreamSource previewSource)
    {
        _previewCts?.Cancel();
        _previewCts = new CancellationTokenSource();
        var ct = _previewCts.Token;
        OnPreviewStateChanged?.Invoke(AudioEngineState.Loading, previewSource.Tag);
        try
        {
            var slot = await BuildSlotAsync(previewSource, ct);
            if (ct.IsCancellationRequested) { slot.Dispose(); return; }
            if (previewSource.StartAtMs > 0 && slot.WaveStream?.CanSeek == true)
                slot.SeekMs(previewSource.StartAtMs);
            lock (_lock)
            {
                _previewSlot?.Dispose();
                _previewSlot = slot;
                _previewActive = true;
                _previewFade = 0f;
                _previewSamplesPlayed = 0;
                _previewMaxSamples = WaveFormat.SampleRate * (long)WaveFormat.Channels * (PreviewLimitMs / 1000);
                PreviewElapsedMs = 0;
                EnsureOutputStarted(true);
            }
            OnPreviewStateChanged?.Invoke(AudioEngineState.Playing, previewSource.Tag);
        }
        catch
        {
            OnPreviewStateChanged?.Invoke(AudioEngineState.Error, previewSource.Tag);
        }
    }

    public void StopPreview()
    {
        _previewCts?.Cancel();
        lock (_lock)
        {
            _previewActive = false;
            _previewSlot?.Dispose();
            _previewSlot = null;
            _previewFade = 0;
            _previewSamplesPlayed = 0;
            PreviewElapsedMs = 0;
        }
        OnPreviewStateChanged?.Invoke(AudioEngineState.Idle, 0);
    }

    public void Play() => PlayInternal(userInitiated: true);
    public void Pause() => PauseInternal(userInitiated: true);

    private void PlayInternal(bool userInitiated)
    {
        lock (_lock)
        {
            if (userInitiated) _focusRules.NotifyUserChangedPlayback();
            if (_current == null) return;
            EnsureOutputStarted(true);
            SetState(AudioEngineState.Playing, _current.Source.Tag);
        }
    }

    private void PauseInternal(bool userInitiated)
    {
        lock (_lock)
        {
            if (userInitiated) _focusRules.NotifyUserChangedPlayback();
            _output?.Pause();
            if (_current != null)
                SetState(AudioEngineState.Paused, _current.Source.Tag);
        }
    }

    public void Stop()
    {
        _loadCts?.Cancel();
        _radioCts?.Cancel();
        lock (_lock)
        {
            _focusRules.NotifyUserChangedPlayback();
            _output?.Stop();
            _current?.Dispose();
            _current = null;
            _nextPreloaded?.Dispose();
            _nextPreloaded = null;
            _crossfadingOut?.Dispose();
            _crossfadingOut = null;
            _speech.ResetTrimmer();
            SetState(AudioEngineState.Idle, 0);
        }
    }

    public void Seek(long positionMs)
    {
        lock (_lock)
        {
            _speech.ResetTrimmer();
            _current?.SeekMs(positionMs);
        }
    }

    public void ReadSpectrumBands(Span<float> bands) => _tap.ReadSpectrumBands(bands);
    public void ReadWaveform(Span<float> samples) => _tap.ReadWaveform(samples);

    private static float SlotGainLinear(ActiveTrackSlot? slot) =>
        AppSettings.Current.NormalizeVolume && slot != null
            ? MathF.Pow(10f, Math.Clamp(slot.Source.GainDb, -20f, 12f) / 20f)
            : 1.0f;

    public int Read(float[] buffer, int offset, int count)
    {
        Array.Clear(buffer, offset, count);
        var span = buffer.AsSpan(offset, count);
        ulong finishedTag = 0, promotedTag = 0;
        bool raiseEnded = false;
        bool raisePreviewEnded = false;
        ulong endedPreviewTag = 0;

        lock (_lock)
        {
            if (_previewActive && _previewSlot?.SampleProvider != null)
            {
                _previewFade = Math.Min(1f, _previewFade + 0.04f);
                long remaining = Math.Max(0, _previewMaxSamples - _previewSamplesPlayed);
                int maxRead = (int)Math.Min(count, remaining);
                int preRead = 0;
                if (maxRead > 0)
                {
                    if (_preBuf.Length < maxRead) _preBuf = new float[maxRead];
                    preRead = _previewSlot.SampleProvider.Read(_preBuf, 0, maxRead);
                }

                if (preRead > 0)
                {
                    float preScale = _previewFade * SlotGainLinear(_previewSlot);
                    // Gentle 250ms fade-out at end of 20s preview
                    long remAfter = Math.Max(0, _previewMaxSamples - (_previewSamplesPlayed + preRead));
                    long fadeTailSamples = WaveFormat.SampleRate * (long)WaveFormat.Channels / 4;
                    if (remAfter < fadeTailSamples && fadeTailSamples > 0)
                        preScale *= Math.Clamp((float)(_previewMaxSamples - _previewSamplesPlayed) / fadeTailSamples, 0f, 1f);

                    for (int i = 0; i < preRead; i++)
                        span[i] = _preBuf[i] * preScale;

                    _previewSamplesPlayed += preRead;
                    PreviewElapsedMs = WaveFormat.SampleRate > 0
                        ? (long)Math.Round(_previewSamplesPlayed * 1000.0 / (WaveFormat.SampleRate * WaveFormat.Channels))
                        : 0;
                }

                if (preRead <= 0 || _previewSamplesPlayed >= _previewMaxSamples)
                {
                    endedPreviewTag = _previewSlot.Source.Tag;
                    _previewActive = false;
                    _previewSlot.Dispose();
                    _previewSlot = null;
                    _previewFade = 0;
                    _previewSamplesPlayed = 0;
                    PreviewElapsedMs = 0;
                    raisePreviewEnded = true;
                }
            }

            if ((!_previewActive || _previewFade < 0.99f) && _current?.SampleProvider != null)
            {
                float mainDuck = _previewActive ? (1f - _previewFade) : 1f;
                if (_mainBuf.Length < count) _mainBuf = new float[count];
                int read;
                double tempo = _current.TimeStretch?.Tempo ?? 1.0;

                if (_current.Source.IsSilenceCheckEnabled() && _speech.TrimSilence)
                {
                    read = _speech.ReadTrimmedSamples(
                        (dst, needed) => _current.SampleProvider.Read(dst, 0, needed),
                        _mainBuf.AsSpan(0, count),
                        count,
                        out long droppedSamples,
                        out _);
                    _current.SamplesPlayed += (long)Math.Round((read + droppedSamples) * tempo);
                }
                else
                {
                    read = _current.SampleProvider.Read(_mainBuf, 0, count);
                    if (read > 0)
                        _current.SamplesPlayed += (long)Math.Round(read * tempo);
                }

                if (read > 0)
                {
                    // Apply independent per-slot loudness normalization BEFORE mixing so _current never leaks into _crossfadingOut or preview.
                    float mainNorm = SlotGainLinear(_current);
                    if (Math.Abs(mainNorm - 1.0f) > 0.0005f)
                    {
                        for (int i = 0; i < read; i++)
                            _mainBuf[i] *= mainNorm;
                    }

                    // Check AutoMix / Crossfade trigger into preloaded next track
                    var s = AppSettings.Current;
                    if (_nextPreloaded != null && s.Transition != "gapless" && s.CrossfadeSec > 0 && _current.DurationMs > 0 &&
                        _current.DurationMs - _current.PositionMs <= s.CrossfadeSec * 1000.0 &&
                        _crossfadingOut == null)
                    {
                        _crossfadingOut = _current;
                        _current = _nextPreloaded;
                        _nextPreloaded = null;
                        _crossfadeProgress = 0;
                        _crossfadeTotalSamples = s.CrossfadeSec * WaveFormat.SampleRate * 2;
                        _autoMix.Reset(WaveFormat.SampleRate);
                        finishedTag = _crossfadingOut.Source.Tag;
                        promotedTag = _current.Source.Tag;
                        raiseEnded = true;
                    }

                    if (_crossfadingOut?.SampleProvider != null)
                    {
                        if (_outBuf.Length < count) _outBuf = new float[count];
                        int outRead = _crossfadingOut.SampleProvider.Read(_outBuf, 0, count);
                        float outNorm = SlotGainLinear(_crossfadingOut);
                        if (outRead > 0 && Math.Abs(outNorm - 1.0f) > 0.0005f)
                        {
                            for (int i = 0; i < outRead; i++)
                                _outBuf[i] *= outNorm;
                        }
                        _autoMix.MixStereo(span, _mainBuf, read, _outBuf, outRead, ref _crossfadeProgress, _crossfadeTotalSamples, mainDuck, s.Transition == "smart");
                        if (_crossfadeProgress >= _crossfadeTotalSamples || outRead == 0)
                        {
                            _crossfadingOut.Dispose();
                            _crossfadingOut = null;
                        }
                    }
                    else
                    {
                        for (int i = 0; i < read; i++)
                            span[i] += _mainBuf[i] * mainDuck;
                    }
                }
                else if (!_current.Source.Live)
                {
                    finishedTag = _current.Source.Tag;
                    _current.Dispose();
                    if (_nextPreloaded != null)
                    {
                        _current = _nextPreloaded;
                        _nextPreloaded = null;
                        _speech.Configure(WaveFormat.SampleRate, _current.Source.SpeechVoiceBoost, _current.Source.SpeechTrimSilence);
                        _speech.ResetTrimmer();
                        promotedTag = _current.Source.Tag;
                        raiseEnded = true;
                    }
                    else
                    {
                        _current = null;
                        raiseEnded = true;
                    }
                }
            }

            if (_current != null || _previewActive)
            {
                _speech.Process(span);
                _eq.Process(span);
                _peq.Process(span);

                _focusGain += (_focusGainTarget - _focusGain) * 0.15f;
                _limiter.Process(span, _volume * _focusGain);
                _tap.PushStereo(span);
            }
        }

        if (raisePreviewEnded)
        {
            var pTag = endedPreviewTag;
            _ = Task.Run(() => OnPreviewStateChanged?.Invoke(AudioEngineState.Ended, pTag));
        }

        if (raiseEnded)
        {
            var fTag = finishedTag;
            var pTag = promotedTag;
            _ = Task.Run(() =>
            {
                if (pTag == 0) SetState(AudioEngineState.Ended, fTag);
                OnTrackEnded?.Invoke(fTag, pTag);
            });
        }

        return count;
    }

    private void SetState(AudioEngineState state, ulong tag)
    {
        State = state;
        OnStateChanged?.Invoke(state, tag);
    }

    private void DisposeOutput()
    {
        try { _output?.Stop(); } catch { }
        try { _output?.Dispose(); } catch { }
        _output = null;
    }

    public void Dispose()
    {
        _focusWatcher?.Dispose();
        _disposeCts.Cancel();
        _loadCts?.Cancel();
        _previewCts?.Cancel();
        _radioCts?.Cancel();
        DisposeOutput();
        lock (_lock)
        {
            _current?.Dispose();
            _nextPreloaded?.Dispose();
            _crossfadingOut?.Dispose();
            _previewSlot?.Dispose();
        }
    }
}

internal static class StreamSourceExtensions
{
    public static bool IsSilenceCheckEnabled(this StreamSource s) => s.SpeechTrimSilence;
}
