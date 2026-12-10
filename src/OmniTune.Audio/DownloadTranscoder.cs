using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;
using System.Threading;
using NAudio.MediaFoundation;
using NAudio.Wave;
using NAudio.Wave.SampleProviders;
using OmniTune.Audio.Containers;
using OmniTune.Audio.Dsp;

namespace OmniTune.Audio;

public sealed record CutRange(long StartMs, long EndMs);

public sealed record TranscodeResult(
    int CutCount,
    long CutMs,
    double PeakLinear,
    long OutputDurationMs,
    IReadOnlyList<CutRange> AppliedCuts);

/// <summary>
/// Opens downloaded/cached audio streams (Ogg Opus/Vorbis, WebM/Matroska Opus/Vorbis/AAC,
/// fragmented MP4 with edit-list fix, AAC, FLAC, WAV, MP3) into a unified float ISampleProvider.
/// </summary>
public static class LocalAudioDecoder
{
    public static (ISampleProvider Provider, List<IDisposable> Disposables, long DurationMs) Open(
        string filePath, long fallbackDurationMs = 0)
    {
        var disposables = new List<IDisposable>();
        try
        {
            var magic = new byte[12];
            int headRead = 0;
            using (var probe = File.OpenRead(filePath))
                headRead = probe.Read(magic, 0, magic.Length);

            bool isOgg = headRead >= 4 &&
                         magic[0] == (byte)'O' && magic[1] == (byte)'g' &&
                         magic[2] == (byte)'g' && magic[3] == (byte)'S';
            bool isEbml = headRead >= 4 && MatroskaDemuxer.IsEbmlMagic(magic);

            ISampleProvider? sp = null;
            long durationMs = fallbackDurationMs;

            if (isOgg)
            {
                var xiph = XiphSampleProvider.TryOpenOgg(File.OpenRead(filePath), fallbackDurationMs);
                if (xiph != null)
                {
                    disposables.Add(xiph);
                    if (xiph.DurationMs > 0) durationMs = xiph.DurationMs;
                    sp = xiph;
                }
            }
            else if (isEbml)
            {
                var xiph = XiphSampleProvider.TryOpenMatroska(File.OpenRead(filePath), out _, fallbackDurationMs);
                if (xiph != null)
                {
                    disposables.Add(xiph);
                    if (xiph.DurationMs > 0) durationMs = xiph.DurationMs;
                    sp = xiph;
                }
            }

            if (sp == null && Fmp4EditFixStream.TryCreate(filePath) is { } editFix)
            {
                disposables.Add(editFix);
                var mf = new StreamMediaFoundationReader(editFix);
                disposables.Add(mf);
                long editOffsetMs = 0;
                if (editFix.EditUs > 0 && mf.TotalTime.TotalMicroseconds > editFix.EditUs + 100_000)
                {
                    mf.CurrentTime = TimeSpan.FromTicks(editFix.EditUs * 10);
                    editOffsetMs = editFix.EditUs / 1000;
                }
                if (mf.TotalTime.TotalMilliseconds > editOffsetMs)
                    durationMs = (long)Math.Round(mf.TotalTime.TotalMilliseconds - editOffsetMs);
                sp = mf.ToSampleProvider();
            }

            if (sp == null)
            {
                var reader = new MediaFoundationReader(filePath);
                disposables.Add(reader);
                if (reader.TotalTime.TotalMilliseconds > 0)
                    durationMs = (long)Math.Round(reader.TotalTime.TotalMilliseconds);
                sp = reader.ToSampleProvider();
            }

            if (sp.WaveFormat.Channels > 2)
                sp = new DownmixToStereoSampleProvider(sp);

            return (sp, disposables, durationMs);
        }
        catch
        {
            foreach (var d in disposables)
            {
                try { d.Dispose(); } catch { }
            }
            throw;
        }
    }

    private sealed class DownmixToStereoSampleProvider : ISampleProvider
    {
        private readonly ISampleProvider _source;
        private readonly int _inChannels;
        private float[] _scratch = [];

        public WaveFormat WaveFormat { get; }

        public DownmixToStereoSampleProvider(ISampleProvider source)
        {
            _source = source;
            _inChannels = source.WaveFormat.Channels;
            WaveFormat = WaveFormat.CreateIeeeFloatWaveFormat(source.WaveFormat.SampleRate, 2);
        }

        public int Read(float[] buffer, int offset, int count)
        {
            int frames = count / 2;
            if (frames <= 0) return 0;
            int need = frames * _inChannels;
            if (_scratch.Length < need) _scratch = new float[need];
            int got = _source.Read(_scratch, 0, need);
            int gotFrames = got / _inChannels;
            for (int f = 0; f < gotFrames; f++)
            {
                int i = f * _inChannels;
                buffer[offset + f * 2] = _scratch[i];
                buffer[offset + f * 2 + 1] = _inChannels > 1 ? _scratch[i + 1] : _scratch[i];
            }
            return gotFrames * 2;
        }
    }
}

/// <summary>
/// Splices out normalized cut intervals (SponsorBlock segments) from a decoded float stream
/// using 8 ms raised-cosine fade-out / fade-in ramps so zero discontinuities remain in output PCM.
/// </summary>
public sealed class SponsorSplicerSampleProvider : ISampleProvider
{
    private readonly struct FrameCut
    {
        public readonly long StartFrame;
        public readonly long EndFrame;
        public readonly CutRange Original;

        public FrameCut(long startFrame, long endFrame, CutRange original)
        {
            StartFrame = startFrame;
            EndFrame = endFrame;
            Original = original;
        }
    }

    private readonly ISampleProvider _source;
    private readonly int _sampleRate;
    private readonly int _channels;
    private readonly int _fadeFrames;
    private readonly List<FrameCut> _cuts;
    private readonly bool[] _applied;
    private readonly float[] _skipBuf;
    private readonly CancellationToken _ct;
    private readonly Action<long>? _onFrameProgress;

    private long _inFrame;
    private int _cutIdx;
    private long _nextProgressFrame;

    public WaveFormat WaveFormat => _source.WaveFormat;
    public double PeakLinear { get; private set; }
    public long DroppedFrames { get; private set; }
    public long KeptFrames { get; private set; }
    public long InputFramesRead => _inFrame;

    public SponsorSplicerSampleProvider(
        ISampleProvider source,
        IEnumerable<CutRange> cuts,
        Action<long>? onFrameProgress = null,
        CancellationToken ct = default)
    {
        _source = source ?? throw new ArgumentNullException(nameof(source));
        _sampleRate = source.WaveFormat.SampleRate;
        _channels = source.WaveFormat.Channels;
        _fadeFrames = Math.Max(1, (int)Math.Round(0.008 * _sampleRate));
        _onFrameProgress = onFrameProgress;
        _ct = ct;
        _skipBuf = new float[4096 * _channels];

        _cuts = [];
        foreach (var c in cuts.OrderBy(x => x.StartMs))
        {
            long sf = (long)Math.Round(c.StartMs * _sampleRate / 1000.0);
            long ef = (long)Math.Round(c.EndMs * _sampleRate / 1000.0);
            if (ef > sf && sf >= 0)
                _cuts.Add(new FrameCut(sf, ef, c));
        }
        _applied = new bool[_cuts.Count];
        _nextProgressFrame = _sampleRate / 2;
    }

    public IReadOnlyList<CutRange> GetAppliedCuts()
    {
        var list = new List<CutRange>();
        for (int i = 0; i < _cuts.Count; i++)
            if (_applied[i]) list.Add(_cuts[i].Original);
        return list;
    }

    public int Read(float[] buffer, int offset, int count)
    {
        int written = 0;
        while (written < count)
        {
            _ct.ThrowIfCancellationRequested();

            while (_cutIdx < _cuts.Count && _inFrame >= _cuts[_cutIdx].EndFrame)
                _cutIdx++;

            if (_cutIdx < _cuts.Count && _inFrame >= _cuts[_cutIdx].StartFrame)
            {
                long skipRemaining = _cuts[_cutIdx].EndFrame - _inFrame;
                while (skipRemaining > 0)
                {
                    _ct.ThrowIfCancellationRequested();
                    int stepFrames = (int)Math.Min(skipRemaining, _skipBuf.Length / _channels);
                    int got = _source.Read(_skipBuf, 0, stepFrames * _channels);
                    if (got <= 0)
                    {
                        ReportProgress(force: true);
                        return written;
                    }
                    int gotFrames = got / _channels;
                    _applied[_cutIdx] = true;
                    _inFrame += gotFrames;
                    DroppedFrames += gotFrames;
                    skipRemaining -= gotFrames;
                    if (gotFrames < stepFrames)
                    {
                        ReportProgress(force: true);
                        return written;
                    }
                }
                _cutIdx++;
                continue;
            }

            int roomFrames = (count - written) / _channels;
            if (roomFrames <= 0) break;

            long untilNextCut = _cutIdx < _cuts.Count
                ? Math.Max(0, _cuts[_cutIdx].StartFrame - _inFrame)
                : long.MaxValue;
            int wantFrames = (int)Math.Min(roomFrames, untilNextCut);
            if (wantFrames <= 0) continue;

            int samplesRead = _source.Read(buffer, offset + written, wantFrames * _channels);
            if (samplesRead <= 0)
            {
                ReportProgress(force: true);
                break;
            }

            int framesRead = samplesRead / _channels;
            for (int f = 0; f < framesRead; f++)
            {
                long frameIdx = _inFrame + f;
                float gain = 1.0f;

                if (_cutIdx < _cuts.Count)
                {
                    long rem = _cuts[_cutIdx].StartFrame - frameIdx;
                    if (rem > 0 && rem <= _fadeFrames)
                    {
                        float t = (float)(_fadeFrames - rem + 1) / _fadeFrames;
                        gain *= 0.5f * (1.0f + MathF.Cos(MathF.PI * t));
                    }
                }

                if (_cutIdx > 0)
                {
                    long since = frameIdx - _cuts[_cutIdx - 1].EndFrame;
                    if (since >= 0 && since < _fadeFrames)
                    {
                        float t = (float)since / _fadeFrames;
                        gain *= 0.5f * (1.0f - MathF.Cos(MathF.PI * t));
                    }
                }

                int baseIdx = offset + written + f * _channels;
                for (int c = 0; c < _channels; c++)
                {
                    float v = buffer[baseIdx + c] * gain;
                    buffer[baseIdx + c] = v;
                    double a = Math.Abs(v);
                    if (a > PeakLinear) PeakLinear = a;
                }
            }

            _inFrame += framesRead;
            KeptFrames += framesRead;
            written += framesRead * _channels;

            if (_inFrame >= _nextProgressFrame)
            {
                _nextProgressFrame = _inFrame + _sampleRate / 4;
                ReportProgress(force: false);
            }
        }
        return written;
    }

    private void ReportProgress(bool force)
    {
        if (force || _onFrameProgress != null)
            _onFrameProgress?.Invoke(_inFrame);
    }
}

public static class DownloadTranscoder
{
    public const long MinKeptMs = 10_000;
    private static int _mfInitialized;

    private static void EnsureMfStarted()
    {
        if (Interlocked.Exchange(ref _mfInitialized, 1) == 0)
        {
            try { MediaFoundationApi.Startup(); }
            catch { }
        }
    }

    /// <summary>
    /// Normalizes, clamps, merges overlapping cuts, and ensures at least 10s of audio remain
    /// whenever the source duration allows it (matching ShadeTube's kMinKeptMs guard).
    /// </summary>
    public static List<CutRange> NormalizeCuts(
        IEnumerable<(double StartSec, double EndSec)> rawSegments,
        long durationMs)
    {
        var raw = new List<CutRange>();
        foreach (var (startSec, endSec) in rawSegments)
        {
            if (double.IsNaN(startSec) || double.IsNaN(endSec)) continue;
            long sMs = Math.Max(0, (long)Math.Round(startSec * 1000.0));
            long eMs = (long)Math.Round(endSec * 1000.0);
            if (durationMs > 0) eMs = Math.Min(durationMs, eMs);
            if (eMs > sMs) raw.Add(new CutRange(sMs, eMs));
        }
        if (raw.Count == 0) return [];

        raw.Sort((a, b) => a.StartMs.CompareTo(b.StartMs));
        var merged = new List<CutRange>();
        foreach (var c in raw)
        {
            if (merged.Count > 0 && c.StartMs <= merged[^1].EndMs)
            {
                var prev = merged[^1];
                merged[^1] = prev with { EndMs = Math.Max(prev.EndMs, c.EndMs) };
            }
            else
            {
                merged.Add(c);
            }
        }

        if (durationMs > 0)
        {
            if (durationMs <= MinKeptMs) return [];
            var accepted = new List<CutRange>();
            long cutTotal = 0;
            foreach (var c in merged)
            {
                long len = c.EndMs - c.StartMs;
                if (durationMs - (cutTotal + len) >= MinKeptMs)
                {
                    accepted.Add(c);
                    cutTotal += len;
                }
            }
            return accepted;
        }

        return merged;
    }

    /// <summary>
    /// Maps an original track timestamp into the spliced timeline. Returns null if the timestamp
    /// falls strictly inside a removed cut segment.
    /// </summary>
    public static long? ShiftTimestampMs(long originalMs, IReadOnlyList<CutRange> cuts)
    {
        if (cuts.Count == 0) return Math.Max(0, originalMs);
        long shift = 0;
        foreach (var c in cuts)
        {
            if (originalMs >= c.StartMs && originalMs < c.EndMs)
                return null;
            if (c.EndMs <= originalMs)
                shift += c.EndMs - c.StartMs;
            else if (originalMs >= c.StartMs)
                shift += originalMs - c.StartMs;
        }
        return Math.Max(0, originalMs - shift);
    }

    /// <summary>
    /// Decodes srcPath, splices out any SponsorBlock cuts with 8ms fades, and encodes CBR MP3
    /// via Windows Media Foundation SinkWriter at bitrateKbps.
    /// </summary>
    public static TranscodeResult TranscodeToMp3(
        string srcPath,
        string destMp3Path,
        int bitrateKbps,
        IEnumerable<(double StartSec, double EndSec)>? sponsorSegments,
        long trackDurationMs = 0,
        Action<double>? onProgress = null,
        CancellationToken ct = default)
    {
        EnsureMfStarted();
        ct.ThrowIfCancellationRequested();

        var segList = sponsorSegments?.ToList() ?? [];
        var (sp, disposables, detectedDurationMs) = LocalAudioDecoder.Open(srcPath, trackDurationMs);
        try
        {
            long refDurationMs = detectedDurationMs > 0 ? detectedDurationMs : trackDurationMs;
            var cuts = segList.Count > 0 ? NormalizeCuts(segList, refDurationMs) : [];
            var sr = sp.WaveFormat.SampleRate;
            var expectedFrames = refDurationMs > 0 ? (long)Math.Round(refDurationMs * sr / 1000.0) : 0;

            var splicer = new SponsorSplicerSampleProvider(
                sp,
                cuts,
                inFrame =>
                {
                    if (expectedFrames > 0 && onProgress != null)
                        onProgress(Math.Clamp((double)inFrame / expectedFrames, 0.0, 0.99));
                },
                ct);

            ISampleProvider encodeSource = splicer;
            if (sr is not (32000 or 44100 or 48000))
                encodeSource = new KaiserResamplerSampleProvider(encodeSource, 44100);

            var destDir = Path.GetDirectoryName(destMp3Path);
            if (!string.IsNullOrEmpty(destDir)) Directory.CreateDirectory(destDir);

            // File name MUST end with .mp3 so MediaFoundation SinkWriter selects MP3 container.
            string partPath = destMp3Path + ".part.mp3";
            try { if (File.Exists(partPath)) File.Delete(partPath); } catch { }

            try
            {
                int bps = Math.Clamp(bitrateKbps, 96, 320) * 1000;
                var wave16 = new SampleToWaveProvider16(encodeSource);
                MediaFoundationEncoder.EncodeToMp3(wave16, partPath, bps);

                // Safety guard: if aggressive cuts trimmed essentially the entire stream, retry uncut.
                if (cuts.Count > 0 && splicer.KeptFrames < Math.Min(sr * 5L, sr * 10L) && refDurationMs > MinKeptMs)
                {
                    try { File.Delete(partPath); } catch { }
                    foreach (var d in disposables) { try { d.Dispose(); } catch { } }
                    disposables.Clear();
                    return TranscodeToMp3(srcPath, destMp3Path, bitrateKbps, null, trackDurationMs, onProgress, ct);
                }

                ct.ThrowIfCancellationRequested();
                File.Move(partPath, destMp3Path, overwrite: true);
                onProgress?.Invoke(1.0);

                var applied = splicer.GetAppliedCuts();
                long cutMs = (long)Math.Round(splicer.DroppedFrames * 1000.0 / sr);
                long outMs = (long)Math.Round(splicer.KeptFrames * 1000.0 / sr);
                return new TranscodeResult(applied.Count, cutMs, splicer.PeakLinear, outMs, applied);
            }
            catch
            {
                try { if (File.Exists(partPath)) File.Delete(partPath); } catch { }
                throw;
            }
        }
        finally
        {
            foreach (var d in disposables)
            {
                try { d.Dispose(); } catch { }
            }
        }
    }
}
