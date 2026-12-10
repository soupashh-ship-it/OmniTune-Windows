using System;
using System.Buffers.Binary;
using System.Collections.Generic;
using System.IO;
using System.Numerics;
using System.Text;
using System.Threading;
using System.Threading.Tasks;
using Concentus;
using NAudio.MediaFoundation;
using NAudio.Wave;
using OmniTune.Core;

namespace OmniTune.Audio.Video;

/// <summary>
/// Decodes soundtrack audio (Ogg Opus, WebM/Matroska Opus, fragmented/standard MP4/M4A)
/// into 12 kHz mono float PCM for <see cref="AudioAlign"/>.
/// </summary>
public static class SoundtrackDecoder
{
    public const int SoundtrackRate = 12000;

    private static int _mfStarted;

    private static void EnsureMfStarted()
    {
        if (Interlocked.Exchange(ref _mfStarted, 1) == 0)
        {
            try { MediaFoundationApi.Startup(); }
            catch { }
        }
    }

    public static async Task<float[]?> DecodeStreamAsync(
        string url,
        string mimeType,
        string tempPath,
        Func<string, string, CancellationToken, Task<bool>> downloadFunc,
        CancellationToken ct = default)
    {
        if (string.IsNullOrWhiteSpace(url)) return null;
        ct.ThrowIfCancellationRequested();

        string ext = mimeType.Contains("ogg", StringComparison.OrdinalIgnoreCase) ? ".ogg"
            : mimeType.Contains("webm", StringComparison.OrdinalIgnoreCase) ? ".webm"
            : ".m4a";
        string actualPath = string.IsNullOrWhiteSpace(tempPath)
            ? Path.Combine(Path.GetTempPath(), $"omnitune-soundtrack-{Guid.NewGuid():N}{ext}")
            : tempPath;

        try
        {
            var dir = Path.GetDirectoryName(actualPath);
            if (!string.IsNullOrEmpty(dir)) Directory.CreateDirectory(dir);

            bool ok;
            if (downloadFunc != null)
            {
                ok = await downloadFunc(url, actualPath, ct).ConfigureAwait(false);
            }
            else
            {
                await AudioEngine.DownloadStreamAsync(url, actualPath, null, ct).ConfigureAwait(false);
                ok = true;
            }

            if (!ok || !File.Exists(actualPath)) return null;
            return await Task.Run(() => DecodeFileTo12kMono(actualPath, ct), ct).ConfigureAwait(false);
        }
        catch (OperationCanceledException)
        {
            throw;
        }
        catch (Exception ex)
        {
            AppLogger.Warn("SoundtrackDecoder", $"Failed to decode soundtrack stream: {ex.Message}");
            return null;
        }
        finally
        {
            try
            {
                if (File.Exists(actualPath)) File.Delete(actualPath);
            }
            catch { }
        }
    }

    public static float[]? DecodeFileTo12kMono(string filePath, CancellationToken ct = default)
    {
        if (string.IsNullOrWhiteSpace(filePath) || !File.Exists(filePath)) return null;
        ct.ThrowIfCancellationRequested();

        try
        {
            Span<byte> magic = stackalloc byte[12];
            int headRead;
            using (var probe = new FileStream(filePath, FileMode.Open, FileAccess.Read, FileShare.Read))
                headRead = probe.Read(magic);

            if (headRead >= 4 && magic[0] == (byte)'O' && magic[1] == (byte)'g' && magic[2] == (byte)'g' && magic[3] == (byte)'S')
            {
                if (TryDecodeOggOpus(filePath, ct, out float[]? oggMono))
                    return oggMono;
            }
            else if (headRead >= 4 && magic[0] == 0x1A && magic[1] == 0x45 && magic[2] == 0xDF && magic[3] == 0xA3)
            {
                if (TryDecodeWebmOpus(filePath, ct, out float[]? webmMono))
                    return webmMono;
            }

            return DecodeWithMediaFoundation(filePath, ct);
        }
        catch (OperationCanceledException)
        {
            throw;
        }
        catch (Exception ex)
        {
            AppLogger.Warn("SoundtrackDecoder", $"DecodeFileTo12kMono failed ({Path.GetFileName(filePath)}): {ex.Message}");
            return null;
        }
    }

    private static bool TryDecodeOggOpus(string filePath, CancellationToken ct, out float[]? result)
    {
        result = null;
        try
        {
            using var fs = File.OpenRead(filePath);
            using var provider = Containers.XiphSampleProvider.TryOpenOgg(fs)
                                 ?? Containers.XiphSampleProvider.TryOpenMatroska(fs, out _);
            if (provider == null) return false;
            int ch = Math.Max(1, provider.WaveFormat.Channels);
            int rate = provider.WaveFormat.SampleRate;
            var mono = ReadAllToMono(provider, ch, ct);
            if (mono.Count == 0) return false;
            result = DecimateTo12k(mono, rate);
            return result.Length > 0;
        }
        catch (OperationCanceledException)
        {
            throw;
        }
        catch
        {
            return false;
        }
    }

    private static float[]? DecodeWithMediaFoundation(string filePath, CancellationToken ct)
    {
        EnsureMfStarted();

        Fmp4EditFixStream? editFix = Fmp4EditFixStream.TryCreate(filePath);
        WaveStream? reader = null;
        try
        {
            if (editFix != null)
            {
                reader = new StreamMediaFoundationReader(editFix);
            }
            else
            {
                reader = new MediaFoundationReader(filePath);
            }

            var sp = reader.ToSampleProvider();
            int ch = Math.Max(1, sp.WaveFormat.Channels);
            int rate = sp.WaveFormat.SampleRate;
            if (rate <= 0) return null;

            var mono = ReadAllToMono(sp, ch, ct);
            if (editFix != null && editFix.EditUs > 0 && mono.Count > 0)
            {
                long dropFrames = (long)Math.Round(editFix.EditUs * (double)rate / 1_000_000.0);
                if (dropFrames > 0 && dropFrames < mono.Count)
                    mono.RemoveRange(0, (int)dropFrames);
                else if (dropFrames >= mono.Count)
                    mono.Clear();
            }

            if (mono.Count == 0) return null;
            var out12k = DecimateTo12k(mono, rate);
            return out12k.Length > 0 ? out12k : null;
        }
        finally
        {
            reader?.Dispose();
            editFix?.Dispose();
        }
    }

    private static List<float> ReadAllToMono(ISampleProvider sp, int ch, CancellationToken ct)
    {
        var mono = new List<float>(48000 * 60);
        int bufLen = 4096 * ch;
        var scratch = new float[bufLen];
        while (true)
        {
            ct.ThrowIfCancellationRequested();
            int read = sp.Read(scratch, 0, bufLen);
            if (read <= 0) break;

            int frames = read / ch;
            for (int f = 0; f < frames; f++)
            {
                float sum = 0f;
                int baseIdx = f * ch;
                for (int c = 0; c < ch; c++)
                    sum += scratch[baseIdx + c];
                mono.Add(sum / ch);
            }
        }
        return mono;
    }

    /// <summary>
    /// Box low-pass decimation to <see cref="SoundtrackRate"/> (12 kHz).
    /// </summary>
    private static float[] DecimateTo12k(List<float> input, int inRate)
    {
        if (input.Count == 0 || inRate <= 0) return Array.Empty<float>();
        if (inRate == SoundtrackRate) return input.ToArray();

        double ratio = (double)inRate / SoundtrackRate;
        int outLen = (int)(input.Count / ratio);
        if (outLen <= 0) return Array.Empty<float>();

        var output = new float[outLen];
        double half = Math.Max(0.5, ratio * 0.5);
        int maxIdx = input.Count - 1;

        for (int k = 0; k < outLen; k++)
        {
            double c = k * ratio;
            int lo = Math.Max(0, (int)Math.Ceiling(c - half));
            int hi = Math.Min(maxIdx, (int)Math.Floor(c + half));
            if (hi >= lo)
            {
                double sum = 0;
                for (int i = lo; i <= hi; i++)
                    sum += input[i];
                output[k] = (float)(sum / (hi - lo + 1));
            }
        }

        return output;
    }

    // ---- WebM / Matroska EBML Opus demuxer + Concentus decoder ----

    private static bool TryDecodeWebmOpus(string filePath, CancellationToken ct, out float[]? result)
    {
        result = null;
        try
        {
            using var fs = new FileStream(filePath, FileMode.Open, FileAccess.Read, FileShare.Read, 65536);
            var demux = new WebmAudioDemuxer(fs);
            if (!demux.Open()) return false;
            if (!string.Equals(demux.CodecId, "A_OPUS", StringComparison.Ordinal)) return false;

            const int OpusRate = 48000;
            const int MaxOpusFrames = 5760;

            byte[] head = demux.CodecPrivate;
            if (head.Length == 0 && demux.Channels is >= 1 and <= 2)
            {
                ushort preSkipSynth = (ushort)(demux.CodecDelayNs * OpusRate / 1_000_000_000L);
                head = new byte[19];
                Encoding.ASCII.GetBytes("OpusHead", head.AsSpan(0, 8));
                head[8] = 1;
                head[9] = (byte)demux.Channels;
                BinaryPrimitives.WriteUInt16LittleEndian(head.AsSpan(10, 2), preSkipSynth);
                BinaryPrimitives.WriteUInt32LittleEndian(head.AsSpan(12, 4), 48000);
            }

            if (!TryParseOpusHead(head, out int channels, out ushort preSkip, out short gainQ8,
                    out byte family, out byte streams, out byte coupled, out byte[]? mapping))
            {
                return false;
            }
            if (family == 3) return false;

            IOpusDecoder? singleDec = null;
            IOpusMultiStreamDecoder? multiDec = null;
            if (family == 0)
            {
                singleDec = OpusCodecFactory.CreateDecoder(OpusRate, channels);
                if (gainQ8 != 0) singleDec.Gain = gainQ8;
            }
            else
            {
                multiDec = OpusCodecFactory.CreateMultiStreamDecoder(OpusRate, channels, streams, coupled, mapping!);
                if (gainQ8 != 0) multiDec.Gain = gainQ8;
            }

            try
            {
                long delayNs = demux.CodecDelayNs > 0
                    ? demux.CodecDelayNs
                    : (long)preSkip * 1_000_000_000L / OpusRate;

                var mono = new List<float>(OpusRate * 60);
                var pcmScratch = new float[MaxOpusFrames * channels];
                const long NoTime = long.MinValue;
                long nextSrc = NoTime;
                bool emittedFirst = false;
                int badPackets = 0;

                while (demux.TryReadNextFrame(out var frame, ct))
                {
                    ct.ThrowIfCancellationRequested();
                    int n;
                    try
                    {
                        n = singleDec != null
                            ? singleDec.Decode(frame.Data.AsSpan(), pcmScratch.AsSpan(), MaxOpusFrames, false)
                            : multiDec!.DecodeMultistream(frame.Data.AsSpan(), pcmScratch.AsSpan(), MaxOpusFrames, false);
                    }
                    catch
                    {
                        n = -1;
                    }

                    if (n < 0)
                    {
                        if (++badPackets > 64) return false;
                        continue;
                    }
                    badPackets = 0;

                    long start = nextSrc;
                    if (!frame.Continued && nextSrc == NoTime)
                    {
                        start = (long)Math.Round((frame.TimeNs - delayNs) * OpusRate / 1e9);
                        if (n > 0)
                        {
                            long delaySamples = (long)Math.Round(delayNs * OpusRate / 1e9);
                            long off = ((start + delaySamples) % n + n) % n;
                            long snapped = off <= n / 2 ? start - off : start + (n - off);
                            if (Math.Abs(snapped - start) <= OpusRate / 1000)
                                start = snapped;
                        }
                    }
                    else if (start == NoTime)
                    {
                        start = 0;
                    }

                    nextSrc = start + n;
                    long first = 0;
                    long last = n;
                    if (frame.DiscardPaddingNs > 0)
                        last = Math.Max(0L, n - (long)Math.Round(frame.DiscardPaddingNs * OpusRate / 1e9));
                    if (start < 0)
                        first = Math.Min(last, -start);
                    if (last <= first) continue;

                    if (!emittedFirst)
                    {
                        emittedFirst = true;
                        long lead = start + first;
                        if (lead > 0 && lead < OpusRate * 5L)
                        {
                            for (long z = 0; z < lead; z++)
                                mono.Add(0f);
                        }
                    }

                    for (long f = first; f < last; f++)
                    {
                        float sum = 0f;
                        int baseIdx = (int)f * channels;
                        for (int c = 0; c < channels; c++)
                            sum += pcmScratch[baseIdx + c];
                        mono.Add(sum / channels);
                    }
                }

                if (mono.Count == 0) return false;
                result = DecimateTo12k(mono, OpusRate);
                return result.Length > 0;
            }
            finally
            {
                (singleDec as IDisposable)?.Dispose();
                (multiDec as IDisposable)?.Dispose();
            }
        }
        catch (OperationCanceledException)
        {
            throw;
        }
        catch
        {
            return false;
        }
    }

    private static bool TryParseOpusHead(
        byte[] p,
        out int channels,
        out ushort preSkip,
        out short gainQ8,
        out byte family,
        out byte streams,
        out byte coupled,
        out byte[]? mapping)
    {
        channels = 0;
        preSkip = 0;
        gainQ8 = 0;
        family = 0;
        streams = 1;
        coupled = 0;
        mapping = null;

        if (p.Length < 19 || Encoding.ASCII.GetString(p, 0, 8) != "OpusHead") return false;
        if ((p[8] & 0xF0) != 0) return false;

        channels = p[9];
        if (channels == 0) return false;
        preSkip = BinaryPrimitives.ReadUInt16LittleEndian(p.AsSpan(10, 2));
        gainQ8 = BinaryPrimitives.ReadInt16LittleEndian(p.AsSpan(16, 2));
        family = p[18];

        if (family == 0)
        {
            if (channels > 2) return false;
            streams = 1;
            coupled = (byte)(channels - 1);
            mapping = channels == 1 ? new byte[] { 0 } : new byte[] { 0, 1 };
            return true;
        }

        if (p.Length < 21 + channels) return false;
        streams = p[19];
        coupled = p[20];
        if (streams == 0 || coupled > streams || streams + coupled > 255) return false;

        mapping = p.AsSpan(21, channels).ToArray();
        for (int i = 0; i < mapping.Length; i++)
        {
            if (mapping[i] != 255 && mapping[i] >= streams + coupled)
                return false;
        }
        return true;
    }

    private sealed class WebmAudioDemuxer
    {
        private const uint IdEbml = 0x1A45DFA3, IdDocType = 0x4282;
        private const uint IdSegment = 0x18538067, IdSeekHead = 0x114D9B74;
        private const uint IdInfo = 0x1549A966, IdTimecodeScale = 0x2AD7B1;
        private const uint IdTracks = 0x1654AE6B, IdTrackEntry = 0xAE, IdTrackNumber = 0xD7, IdTrackType = 0x83;
        private const uint IdCodecId = 0x86, IdCodecPrivate = 0x63A2, IdCodecDelay = 0x56AA, IdAudio = 0xE1, IdChannels = 0x9F;
        private const uint IdCues = 0x1C53BB6B, IdTags = 0x1254C367, IdChapters = 0x1043A770, IdAttachments = 0x1941A469;
        private const uint IdCluster = 0x1F43B675, IdTimecode = 0xE7, IdSimpleBlock = 0xA3;
        private const uint IdBlockGroup = 0xA0, IdBlock = 0xA1, IdDiscardPadding = 0x75A2;
        private const long MaxBlockBytes = 16L << 20;
        private const long MaxPrivateBytes = 1L << 20;

        private readonly Stream _stream;
        private readonly long _fileSize;
        private readonly byte[] _hdrBuf = new byte[12];
        private readonly byte[] _u64Buf = new byte[8];
        private readonly Queue<DemuxFrame> _pending = new();

        private long _segEnd;
        private ulong _scale = 1_000_000;
        private ulong _trackNumber;
        private long _pos;
        private bool _inCluster;
        private long _clusterEnd;
        private long _clusterTime;

        public string CodecId { get; private set; } = "";
        public byte[] CodecPrivate { get; private set; } = Array.Empty<byte>();
        public long CodecDelayNs { get; private set; }
        public int Channels { get; private set; }

        public readonly record struct DemuxFrame(byte[] Data, long TimeNs, bool Continued, long DiscardPaddingNs);

        private readonly struct Element
        {
            public readonly uint Id;
            public readonly long Start;
            public readonly long Content;
            public readonly long Size; // -1 = unknown size
            public long End(long limit) => Size < 0 ? limit : Content + Size;

            public Element(uint id, long start, long content, long size)
            {
                Id = id;
                Start = start;
                Content = content;
                Size = size;
            }
        }

        public WebmAudioDemuxer(Stream stream)
        {
            _stream = stream;
            _fileSize = stream.Length;
        }

        public bool Open()
        {
            if (!TryReadHeader(0, _fileSize, out var ebml)) return false;
            if (ebml.Id != IdEbml || ebml.Size < 0 || ebml.Size > 4096) return false;

            string docType = "";
            long ebmlEnd = ebml.End(_fileSize);
            for (long p = ebml.Content; p < ebmlEnd;)
            {
                if (!TryReadHeader(p, ebmlEnd, out var e)) break;
                if (e.Size < 0) return false;
                if (e.Id == IdDocType && e.Size <= 64)
                {
                    var b = ReadExact(e.Content, (int)e.Size);
                    if (b == null) return false;
                    int nul = Array.IndexOf(b, (byte)0);
                    docType = Encoding.ASCII.GetString(b, 0, nul >= 0 ? nul : b.Length);
                }
                p = e.End(ebmlEnd);
            }

            if (docType != "webm" && docType != "matroska") return false;

            Element seg = default;
            long segProbe = ebmlEnd;
            for (int i = 0; i <= 16; i++)
            {
                if (!TryReadHeader(segProbe, _fileSize, out seg)) return false;
                if (seg.Id == IdSegment) break;
                if (seg.Size < 0 || i == 16) return false;
                segProbe = seg.End(_fileSize);
            }

            long segData = seg.Content;
            _segEnd = seg.Size < 0 ? _fileSize : Math.Min(seg.Content + seg.Size, _fileSize);

            long firstCluster = -1;
            long cur = segData;
            for (int i = 0; i < 4096 && cur < _segEnd; i++)
            {
                if (!TryReadHeader(cur, _segEnd, out var e)) break;
                if (e.Id == IdCluster)
                {
                    firstCluster = e.Start;
                    break;
                }
                if (e.Size < 0) return false;

                if (e.Id == IdInfo)
                {
                    if (!ParseInfo(e)) return false;
                }
                else if (e.Id == IdTracks)
                {
                    if (!ParseTracks(e)) return false;
                }

                cur = e.End(_segEnd);
            }

            if (_trackNumber == 0) return false;
            _pos = firstCluster >= 0 ? firstCluster : _segEnd;
            return true;
        }

        public bool TryReadNextFrame(out DemuxFrame frame, CancellationToken ct)
        {
            frame = default;
            for (int guard = 0; guard < 1_000_000; guard++)
            {
                ct.ThrowIfCancellationRequested();
                if (_pending.Count > 0)
                {
                    frame = _pending.Dequeue();
                    return true;
                }

                if (!_inCluster)
                {
                    if (!TryReadHeader(_pos, _segEnd, out var e)) return false;
                    if (e.Id == IdCluster)
                    {
                        _inCluster = true;
                        _clusterEnd = Math.Min(e.End(_segEnd), _segEnd);
                        _clusterTime = 0;
                        _pos = e.Content;
                        continue;
                    }
                    if (e.Size < 0) return false;
                    _pos = e.End(_segEnd);
                    continue;
                }

                if (_pos >= _clusterEnd)
                {
                    _inCluster = false;
                    continue;
                }

                if (!TryReadHeader(_pos, _clusterEnd, out var c))
                {
                    _inCluster = false;
                    _pos = _clusterEnd;
                    continue;
                }

                if (IsTopLevel(c.Id))
                {
                    _inCluster = false;
                    continue;
                }

                if (c.Size < 0) return false;
                long end = c.End(_clusterEnd);

                if (c.Id == IdTimecode)
                {
                    if (!TryReadUint(c, out ulong v)) return false;
                    _clusterTime = (long)Math.Min(v, (ulong)(long.MaxValue / (long)_scale / 2));
                }
                else if (c.Id == IdSimpleBlock)
                {
                    ParseBlock(c, 0);
                }
                else if (c.Id == IdBlockGroup)
                {
                    Element block = default;
                    bool haveBlock = false;
                    long discard = 0;
                    for (long q = c.Content; q < end;)
                    {
                        if (!TryReadHeader(q, end, out var child)) break;
                        if (child.Size < 0) break;
                        if (child.Id == IdBlock)
                        {
                            block = child;
                            haveBlock = true;
                        }
                        else if (child.Id == IdDiscardPadding && child.Size > 0 && child.Size <= 8)
                        {
                            if (TryReadUint(child, out ulong raw))
                            {
                                int shift = 64 - 8 * (int)child.Size;
                                discard = (long)(raw << shift) >> shift;
                            }
                        }
                        q = child.End(end);
                    }
                    if (haveBlock) ParseBlock(block, Math.Max(0L, discard));
                }

                _pos = end;
            }
            return false;
        }

        private bool ParseInfo(Element info)
        {
            long end = info.End(_segEnd);
            for (long p = info.Content; p < end;)
            {
                if (!TryReadHeader(p, end, out var e)) break;
                if (e.Size < 0) return false;
                if (e.Id == IdTimecodeScale && TryReadUint(e, out ulong v) && v > 0 && v <= 1_000_000_000UL)
                    _scale = v;
                p = e.End(end);
            }
            return true;
        }

        private bool ParseTracks(Element tracks)
        {
            long end = tracks.End(_segEnd);
            for (long p = tracks.Content; p < end && _trackNumber == 0;)
            {
                if (!TryReadHeader(p, end, out var entry)) break;
                if (entry.Size < 0) return false;
                p = entry.End(end);
                if (entry.Id != IdTrackEntry) continue;

                ulong number = 0;
                ulong type = 0;
                string codecId = "";
                byte[] codecPrivate = Array.Empty<byte>();
                long codecDelayNs = 0;
                int channels = 0;

                long eEnd = entry.End(end);
                for (long q = entry.Content; q < eEnd;)
                {
                    if (!TryReadHeader(q, eEnd, out var e)) break;
                    if (e.Size < 0) return false;
                    switch (e.Id)
                    {
                        case IdTrackNumber:
                            if (TryReadUint(e, out ulong tn)) number = tn;
                            break;
                        case IdTrackType:
                            if (TryReadUint(e, out ulong tt)) type = tt;
                            break;
                        case IdCodecId:
                            if (e.Size <= 64)
                            {
                                var b = ReadExact(e.Content, (int)e.Size);
                                if (b != null)
                                {
                                    int nul = Array.IndexOf(b, (byte)0);
                                    codecId = Encoding.ASCII.GetString(b, 0, nul >= 0 ? nul : b.Length);
                                }
                            }
                            break;
                        case IdCodecPrivate:
                            if (e.Size > MaxPrivateBytes) return false;
                            codecPrivate = ReadExact(e.Content, (int)e.Size) ?? Array.Empty<byte>();
                            break;
                        case IdCodecDelay:
                            if (TryReadUint(e, out ulong cd))
                                codecDelayNs = (long)Math.Min(cd, 10_000_000_000UL);
                            break;
                        case IdAudio:
                            long aEnd = e.End(eEnd);
                            for (long s = e.Content; s < aEnd;)
                            {
                                if (!TryReadHeader(s, aEnd, out var a)) break;
                                if (a.Size < 0) return false;
                                if (a.Id == IdChannels && TryReadUint(a, out ulong ch))
                                    channels = (int)Math.Min(ch, 255UL);
                                s = a.End(aEnd);
                            }
                            break;
                    }
                    q = e.End(eEnd);
                }

                if (type == 2 && number != 0)
                {
                    _trackNumber = number;
                    CodecId = codecId;
                    CodecPrivate = codecPrivate;
                    CodecDelayNs = codecDelayNs;
                    Channels = channels;
                }
            }
            return true;
        }

        private void ParseBlock(Element e, long discardPaddingNs)
        {
            if (e.Size < 4 || e.Size > MaxBlockBytes) return;
            var b = ReadExact(e.Content, (int)e.Size);
            if (b == null || b.Length < 4 || b[0] == 0) return;

            int tl = BitOperations.LeadingZeroCount((uint)b[0]) - 24 + 1;
            if (tl > 8 || tl + 3 > b.Length) return;

            ulong trackNo = (ulong)(b[0] & (0xFF >> tl));
            for (int i = 1; i < tl; i++)
                trackNo = (trackNo << 8) | b[i];
            if (trackNo != _trackNumber) return;

            short rel = BinaryPrimitives.ReadInt16BigEndian(b.AsSpan(tl, 2));
            byte flags = b[tl + 2];
            long timeNs = (_clusterTime + rel) * (long)_scale;

            int p = tl + 3;
            int lacing = (flags >> 1) & 3;
            var sizes = new List<int>();

            if (lacing == 0)
            {
                sizes.Add(b.Length - p);
            }
            else
            {
                if (p >= b.Length) return;
                int count = b[p++] + 1;
                int total = 0;

                if (lacing == 1) // Xiph
                {
                    for (int i = 0; i + 1 < count; i++)
                    {
                        int s = 0;
                        while (true)
                        {
                            if (p >= b.Length) return;
                            byte v = b[p++];
                            s += v;
                            if (v != 255) break;
                        }
                        sizes.Add(s);
                        total += s;
                    }
                }
                else if (lacing == 3) // EBML
                {
                    long prev = 0;
                    for (int i = 0; i + 1 < count; i++)
                    {
                        if (p >= b.Length || b[p] == 0) return;
                        int len = BitOperations.LeadingZeroCount((uint)b[p]) - 24 + 1;
                        if (len > 8 || p + len > b.Length) return;
                        ulong v = (ulong)(b[p] & (0xFF >> len));
                        for (int k = 1; k < len; k++)
                            v = (v << 8) | b[p + k];
                        p += len;

                        long s = i == 0
                            ? (long)v
                            : prev + (long)v - ((1L << (7 * len - 1)) - 1);
                        if (s < 0 || s > b.Length) return;
                        sizes.Add((int)s);
                        total += (int)s;
                        prev = s;
                    }
                }
                else // Fixed-size
                {
                    int rem = b.Length - p;
                    if (rem % count != 0) return;
                    int sz = rem / count;
                    for (int i = 0; i + 1 < count; i++)
                    {
                        sizes.Add(sz);
                        total += sz;
                    }
                }

                if (total > b.Length - p) return;
                sizes.Add(b.Length - p - total);
            }

            for (int i = 0; i < sizes.Count; i++)
            {
                int sz = sizes[i];
                var data = new byte[sz];
                Buffer.BlockCopy(b, p, data, 0, sz);
                p += sz;
                _pending.Enqueue(new DemuxFrame(
                    data,
                    i == 0 ? timeNs : 0,
                    Continued: i != 0,
                    DiscardPaddingNs: i + 1 == sizes.Count ? discardPaddingNs : 0));
            }
        }

        private static bool IsTopLevel(uint id) =>
            id is IdCluster or IdCues or IdTags or IdChapters or IdAttachments or IdSeekHead or IdInfo or IdTracks or IdSegment or IdEbml;

        private bool TryReadHeader(long pos, long limit, out Element e)
        {
            e = default;
            long end = Math.Min(limit, _fileSize);
            if (pos < 0 || pos >= end) return false;
            int avail = (int)Math.Min(12, end - pos);
            if (avail < 2) return false;

            if (_stream.Position != pos) _stream.Position = pos;
            int read = ReadAtLeast(_hdrBuf, avail);
            if (read < avail) return false;

            if (_hdrBuf[0] == 0) return false;
            int idLen = BitOperations.LeadingZeroCount((uint)_hdrBuf[0]) - 24 + 1;
            if (idLen > 4 || idLen >= avail) return false;

            uint id = 0;
            for (int i = 0; i < idLen; i++)
                id = (id << 8) | _hdrBuf[i];

            byte s0 = _hdrBuf[idLen];
            if (s0 == 0) return false;
            int sizeLen = BitOperations.LeadingZeroCount((uint)s0) - 24 + 1;
            if (idLen + sizeLen > avail) return false;

            ulong value = (ulong)(s0 & (0xFF >> sizeLen));
            bool allOnes = value == (ulong)(0xFF >> sizeLen);
            for (int i = 1; i < sizeLen; i++)
            {
                value = (value << 8) | _hdrBuf[idLen + i];
                allOnes = allOnes && _hdrBuf[idLen + i] == 0xFF;
            }

            long size;
            if (allOnes)
                size = -1;
            else if (value > (ulong)(long.MaxValue / 2))
                return false;
            else
                size = (long)value;

            e = new Element(id, pos, pos + idLen + sizeLen, size);
            return true;
        }

        private bool TryReadUint(Element e, out ulong value)
        {
            value = 0;
            if (e.Size < 0 || e.Size > 8) return false;
            if (e.Size == 0) return true;
            if (_stream.Position != e.Content) _stream.Position = e.Content;
            int len = (int)e.Size;
            if (ReadAtLeast(_u64Buf, len) < len) return false;
            for (int i = 0; i < len; i++)
                value = (value << 8) | _u64Buf[i];
            return true;
        }

        private byte[]? ReadExact(long offset, int count)
        {
            if (count == 0) return Array.Empty<byte>();
            if (offset < 0 || offset + count > _fileSize) return null;
            if (_stream.Position != offset) _stream.Position = offset;
            var buf = new byte[count];
            return ReadAtLeast(buf, count) == count ? buf : null;
        }

        private int ReadAtLeast(byte[] dst, int count)
        {
            int total = 0;
            while (total < count)
            {
                int n = _stream.Read(dst, total, count - total);
                if (n <= 0) break;
                total += n;
            }
            return total;
        }
    }
}
