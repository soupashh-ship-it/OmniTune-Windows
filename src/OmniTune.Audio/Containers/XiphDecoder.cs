using System;
using System.Buffers.Binary;
using System.Collections.Generic;
using System.IO;
using System.Text;
using Concentus;
using Concentus.Oggfile;
using NAudio.Wave;
using NVorbis;

namespace OmniTune.Audio.Containers;

/// <summary>
/// Unified seekable Ogg & Matroska/WebM Xiph audio decoder (Opus via Concentus, Vorbis via NVorbis).
/// Handles:
/// - Ogg Opus & Ogg Vorbis streams
/// - Matroska/WebM A_OPUS (CodecDelay + DiscardPadding + SeekPreRoll) & A_VORBIS (CodecPrivate Xiph header -> Ogg Vorbis synthesis)
/// </summary>
public sealed class XiphSampleProvider : ISampleProvider, IDisposable
{
    private readonly ISampleProvider _inner;
    private readonly IDisposable _owner;
    private readonly Action<long>? _seekImpl;
    private readonly Func<long>? _durationImpl;
    private readonly Action? _resetImpl;

    public WaveFormat WaveFormat => _inner.WaveFormat;
    public long DurationMs => _durationImpl?.Invoke() ?? 0;

    private XiphSampleProvider(ISampleProvider inner, IDisposable owner, Func<long>? durationImpl, Action<long>? seekImpl, Action? resetImpl = null)
    {
        _inner = inner;
        _owner = owner;
        _durationImpl = durationImpl;
        _seekImpl = seekImpl;
        _resetImpl = resetImpl;
    }

    public int Read(float[] buffer, int offset, int count) => _inner.Read(buffer, offset, count);

    public void SeekMs(long ms) => _seekImpl?.Invoke(Math.Max(0, ms));
    public void ResetDecoder() => _resetImpl?.Invoke();

    public void Dispose() => _owner.Dispose();

    public static XiphSampleProvider? TryOpenOgg(Stream stream, long durationMsHint = 0)
    {
        if (!stream.CanSeek) return null;
        stream.Position = 0;
        var head = new byte[Math.Min(128, (int)Math.Min(128, stream.Length))];
        int n = stream.Read(head, 0, head.Length);
        stream.Position = 0;
        if (n < 36 || head[0] != 'O' || head[1] != 'g' || head[2] != 'g' || head[3] != 'S')
            return null;

        bool isOpus = head.AsSpan(0, n).IndexOf("OpusHead"u8) >= 0;
        if (isOpus)
        {
            var opus = new OggOpusDecoderProvider(stream, durationMsHint);
            return new XiphSampleProvider(opus, opus, () => opus.DurationMs, opus.SeekMs);
        }

        bool isVorbis = head.AsSpan(0, n).IndexOf("vorbis"u8) >= 0;
        if (isVorbis)
        {
            var vorbis = new OggVorbisSampleProvider(stream, closeOnDispose: true);
            return new XiphSampleProvider(vorbis, vorbis, () => (long)Math.Round(vorbis.TotalTime.TotalMilliseconds), ms => vorbis.SeekMs(ms));
        }

        return null;
    }

    public static XiphSampleProvider? TryOpenMatroska(Stream stream, out MatroskaDemuxer.AudioCodec detectedCodec, long durationMsHint = 0)
    {
        detectedCodec = MatroskaDemuxer.AudioCodec.Unknown;
        var demux = new MatroskaDemuxer(stream, leaveOpen: false);
        if (!demux.IsValid)
        {
            demux.Dispose();
            return null;
        }
        detectedCodec = demux.Codec;

        if (demux.Codec == MatroskaDemuxer.AudioCodec.Opus)
        {
            var opus = new MatroskaOpusSampleProvider(demux, durationMsHint);
            return new XiphSampleProvider(opus, opus, () => opus.DurationMs, opus.SeekMs);
        }

        if (demux.Codec == MatroskaDemuxer.AudioCodec.Vorbis)
        {
            var vorbis = new MatroskaVorbisSampleProvider(demux, durationMsHint);
            return new XiphSampleProvider(vorbis, vorbis, () => vorbis.DurationMs, vorbis.SeekMs);
        }

        demux.Dispose();
        return null;
    }
}

internal sealed class OggOpusDecoderProvider : ISampleProvider, IDisposable
{
    private readonly Stream _stream;
    private readonly IOpusDecoder _decoder;
    private readonly OpusOggReadStream _ogg;
    private readonly float[] _pcmBuffer = new float[5760 * 2];
    private int _pcmPos;
    private int _pcmLen;

    public WaveFormat WaveFormat { get; } = WaveFormat.CreateIeeeFloatWaveFormat(48000, 2);
    public long DurationMs { get; }

    public OggOpusDecoderProvider(Stream stream, long durationMsHint = 0)
    {
        _stream = stream;
        _decoder = OpusCodecFactory.CreateDecoder(48000, 2);
        _ogg = new OpusOggReadStream(_decoder, _stream);
        DurationMs = durationMsHint > 0 ? durationMsHint : EstimateOggOpusDurationMs(stream);
    }

    public void SeekMs(long ms)
    {
        if (!_stream.CanSeek) return;
        _pcmPos = _pcmLen = 0;
        _ogg.SeekTo(TimeSpan.FromMilliseconds(Math.Max(0, ms)));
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

    private static long EstimateOggOpusDurationMs(Stream s)
    {
        if (!s.CanSeek || s.Length < 64) return 0;
        long saved = s.Position;
        try
        {
            int tailLen = (int)Math.Min(65536, s.Length);
            s.Position = s.Length - tailLen;
            var buf = new byte[tailLen];
            int got = s.Read(buf, 0, tailLen);
            for (int i = got - 27; i >= 0; i--)
            {
                if (buf[i] == 'O' && buf[i + 1] == 'g' && buf[i + 2] == 'g' && buf[i + 3] == 'S')
                {
                    long granule = BinaryPrimitives.ReadInt64LittleEndian(buf.AsSpan(i + 6, 8));
                    if (granule > 0) return granule * 1000L / 48000L;
                }
            }
        }
        catch { }
        finally { s.Position = saved; }
        return 0;
    }

    public void Dispose() => _stream.Dispose();
}

internal sealed class OggVorbisSampleProvider : ISampleProvider, IDisposable
{
    private readonly VorbisReader _reader;
    public WaveFormat WaveFormat { get; }
    public TimeSpan TotalTime => _reader.TotalTime;

    public OggVorbisSampleProvider(Stream stream, bool closeOnDispose = true)
    {
        _reader = new VorbisReader(stream, closeOnDispose);
        WaveFormat = WaveFormat.CreateIeeeFloatWaveFormat(_reader.SampleRate, Math.Min(2, _reader.Channels));
    }

    public void SeekMs(long ms)
    {
        try { _reader.TimePosition = TimeSpan.FromMilliseconds(Math.Clamp(ms, 0, Math.Max(0, _reader.TotalTime.TotalMilliseconds))); }
        catch { }
    }

    public int Read(float[] buffer, int offset, int count)
    {
        if (_reader.Channels == WaveFormat.Channels)
            return _reader.ReadSamples(buffer, offset, count);

        int inCh = _reader.Channels;
        int frames = count / 2;
        var tmp = new float[frames * inCh];
        int got = _reader.ReadSamples(tmp, 0, tmp.Length);
        int gotFrames = got / inCh;
        for (int i = 0; i < gotFrames; i++)
        {
            buffer[offset + i * 2] = tmp[i * inCh];
            buffer[offset + i * 2 + 1] = tmp[i * inCh + 1];
        }
        return gotFrames * 2;
    }

    public void Dispose() => _reader.Dispose();
}

internal sealed class MatroskaOpusSampleProvider : ISampleProvider, IDisposable
{
    private readonly MatroskaDemuxer _demux;
    private readonly IOpusDecoder _decoder;
    private readonly int _channels;
    private readonly float[] _pktBuf = new float[5760 * 2];
    private int _pktPos;
    private int _pktLen;
    private int _skipFrames;
    private long _lastSeekPreRollEndNs = -1;

    public WaveFormat WaveFormat { get; }
    public long DurationMs { get; }

    public MatroskaOpusSampleProvider(MatroskaDemuxer demux, long durationMsHint)
    {
        _demux = demux;
        _channels = Math.Clamp(demux.Channels, 1, 2);
        _decoder = OpusCodecFactory.CreateDecoder(48000, _channels);
        WaveFormat = WaveFormat.CreateIeeeFloatWaveFormat(48000, 2);
        DurationMs = demux.DurationMs > 0 ? demux.DurationMs : durationMsHint;
        _skipFrames = (int)Math.Max(0, demux.CodecDelayNs * 48000L / 1_000_000_000L);
    }

    public void SeekMs(long ms)
    {
        _pktPos = _pktLen = 0;
        _decoder.ResetState();
        long targetNs = ms * 1_000_000L;
        _demux.Seek(Math.Max(0, targetNs - _demux.SeekPreRollNs));
        _skipFrames = 0;
        _lastSeekPreRollEndNs = targetNs;
    }

    public int Read(float[] buffer, int offset, int count)
    {
        int written = 0;
        while (written < count)
        {
            if (_pktPos >= _pktLen)
            {
                var pkt = _demux.ReadNextPacket();
                if (pkt == null) break;

                int frames = _decoder.Decode(pkt.Data.AsSpan(), _pktBuf.AsSpan(), 5760, decode_fec: false);
                if (frames <= 0) continue;

                // Upmix mono Opus -> stereo in-place backwards
                if (_channels == 1)
                {
                    for (int i = frames - 1; i >= 0; i--)
                    {
                        float s = _pktBuf[i];
                        _pktBuf[i * 2] = s;
                        _pktBuf[i * 2 + 1] = s;
                    }
                }

                int startFrame = 0;
                int endFrame = frames;

                if (_lastSeekPreRollEndNs >= 0)
                {
                    long pktDurNs = frames * 1_000_000_000L / 48000L;
                    if (pkt.PtsNs + pktDurNs <= _lastSeekPreRollEndNs)
                        continue;
                    if (pkt.PtsNs < _lastSeekPreRollEndNs)
                        startFrame = Math.Clamp((int)((_lastSeekPreRollEndNs - pkt.PtsNs) * 48000L / 1_000_000_000L), 0, endFrame);
                    _lastSeekPreRollEndNs = -1;
                }

                if (_skipFrames > 0)
                {
                    int skip = Math.Min(_skipFrames, endFrame - startFrame);
                    startFrame += skip;
                    _skipFrames -= skip;
                }

                if (pkt.DiscardPaddingNs > 0)
                {
                    int discard = (int)(pkt.DiscardPaddingNs * 48000L / 1_000_000_000L);
                    endFrame = Math.Max(startFrame, endFrame - discard);
                }

                _pktPos = startFrame * 2;
                _pktLen = endFrame * 2;
                if (_pktPos >= _pktLen) continue;
            }

            int toCopy = Math.Min(count - written, _pktLen - _pktPos);
            Array.Copy(_pktBuf, _pktPos, buffer, offset + written, toCopy);
            _pktPos += toCopy;
            written += toCopy;
        }
        return written;
    }

    public void Dispose() => _demux.Dispose();
}

/// <summary>
/// Synthesizes valid single-stream Ogg Vorbis pages on demand from Matroska CodecPrivate + Vorbis blocks
/// so NVorbis decodes WebM/MKV A_VORBIS with zero quality loss.
/// </summary>
internal sealed class MatroskaVorbisSampleProvider : ISampleProvider, IDisposable
{
    private readonly MatroskaDemuxer _demux;
    private readonly byte[][] _headers;
    private VorbisReader? _reader;
    private SyntheticOggStream? _oggStream;

    public WaveFormat WaveFormat { get; }
    public long DurationMs { get; }

    public MatroskaVorbisSampleProvider(MatroskaDemuxer demux, long durationMsHint)
    {
        _demux = demux;
        _headers = ParseVorbisCodecPrivate(demux.CodecPrivate);
        DurationMs = demux.DurationMs > 0 ? demux.DurationMs : durationMsHint;
        WaveFormat = WaveFormat.CreateIeeeFloatWaveFormat(demux.SampleRate, 2);
        RebuildReader();
    }

    private void RebuildReader()
    {
        _reader?.Dispose();
        _oggStream = new SyntheticOggStream(_demux, _headers);
        _reader = new VorbisReader(_oggStream, closeOnDispose: false);
    }

    public void SeekMs(long ms)
    {
        _demux.Seek(ms * 1_000_000L);
        RebuildReader();
    }

    public int Read(float[] buffer, int offset, int count)
    {
        if (_reader == null) return 0;
        int inCh = _reader.Channels;
        if (inCh == 2) return _reader.ReadSamples(buffer, offset, count);

        int frames = count / 2;
        var tmp = new float[frames * inCh];
        int got = _reader.ReadSamples(tmp, 0, tmp.Length);
        int gotFrames = got / Math.Max(1, inCh);
        for (int i = 0; i < gotFrames; i++)
        {
            buffer[offset + i * 2] = tmp[i * inCh];
            buffer[offset + i * 2 + 1] = inCh > 1 ? tmp[i * inCh + 1] : tmp[i * inCh];
        }
        return gotFrames * 2;
    }

    private static byte[][] ParseVorbisCodecPrivate(byte[] priv)
    {
        var list = new List<byte[]>(3);
        if (priv.Length < 3 || priv[0] != 2) return [[], [], []];
        int pos = 1;
        int s1 = ReadXiphSize(priv, ref pos);
        int s2 = ReadXiphSize(priv, ref pos);
        int s3 = Math.Max(0, priv.Length - pos - s1 - s2);
        if (pos + s1 <= priv.Length) { list.Add(priv.AsSpan(pos, s1).ToArray()); pos += s1; } else list.Add([]);
        if (pos + s2 <= priv.Length) { list.Add(priv.AsSpan(pos, s2).ToArray()); pos += s2; } else list.Add([]);
        if (pos + s3 <= priv.Length) { list.Add(priv.AsSpan(pos, s3).ToArray()); } else list.Add([]);
        return [.. list];
    }

    private static int ReadXiphSize(byte[] data, ref int pos)
    {
        int sz = 0;
        while (pos < data.Length)
        {
            byte b = data[pos++];
            sz += b;
            if (b != 255) break;
        }
        return sz;
    }

    public void Dispose()
    {
        _reader?.Dispose();
        _demux.Dispose();
    }

    private sealed class SyntheticOggStream : Stream
    {
        private readonly MatroskaDemuxer _demux;
        private readonly Queue<byte[]> _pages = new();
        private byte[] _cur = [];
        private int _curPos;
        private int _pageSeq;
        private long _granule;
        private bool _eos;

        public SyntheticOggStream(MatroskaDemuxer demux, byte[][] headers)
        {
            _demux = demux;
            if (headers.Length >= 1 && headers[0].Length > 0)
                _pages.Enqueue(BuildPage(headers[0], headerType: 0x02, granule: 0, seq: _pageSeq++));
            if (headers.Length >= 2 && headers[1].Length > 0)
                _pages.Enqueue(BuildPage(headers[1], headerType: 0x00, granule: 0, seq: _pageSeq++));
            if (headers.Length >= 3 && headers[2].Length > 0)
                _pages.Enqueue(BuildPage(headers[2], headerType: 0x00, granule: 0, seq: _pageSeq++));
        }

        public override bool CanRead => true;
        public override bool CanSeek => false;
        public override bool CanWrite => false;
        public override long Length => throw new NotSupportedException();
        public override long Position { get => 0; set => throw new NotSupportedException(); }
        public override void Flush() { }
        public override long Seek(long offset, SeekOrigin origin) => throw new NotSupportedException();
        public override void SetLength(long value) => throw new NotSupportedException();
        public override void Write(byte[] buffer, int offset, int count) => throw new NotSupportedException();

        public override int Read(byte[] buffer, int offset, int count)
        {
            int total = 0;
            while (total < count)
            {
                if (_curPos >= _cur.Length)
                {
                    if (_pages.Count == 0 && !_eos)
                    {
                        var pkt = _demux.ReadNextPacket();
                        if (pkt == null) { _eos = true; break; }
                        _granule += 1024;
                        _pages.Enqueue(BuildPage(pkt.Data, headerType: 0x00, granule: _granule, seq: _pageSeq++));
                    }
                    if (_pages.Count == 0) break;
                    _cur = _pages.Dequeue();
                    _curPos = 0;
                }
                int n = Math.Min(count - total, _cur.Length - _curPos);
                Buffer.BlockCopy(_cur, _curPos, buffer, offset + total, n);
                _curPos += n;
                total += n;
            }
            return total;
        }

        private static byte[] BuildPage(byte[] payload, byte headerType, long granule, int seq)
        {
            int segCount = (payload.Length / 255) + 1;
            if (segCount > 255) segCount = 255;
            int bodyLen = Math.Min(payload.Length, 255 * 255);
            var page = new byte[27 + segCount + bodyLen];
            page[0] = (byte)'O'; page[1] = (byte)'g'; page[2] = (byte)'g'; page[3] = (byte)'S';
            page[4] = 0; // version
            page[5] = headerType;
            BinaryPrimitives.WriteInt64LittleEndian(page.AsSpan(6, 8), granule);
            BinaryPrimitives.WriteInt32LittleEndian(page.AsSpan(14, 4), 1); // serial
            BinaryPrimitives.WriteInt32LittleEndian(page.AsSpan(18, 4), seq);
            // checksum left 0 at [22..26]
            page[26] = (byte)segCount;
            int rem = bodyLen;
            for (int i = 0; i < segCount; i++)
            {
                int l = Math.Min(255, rem);
                page[27 + i] = (byte)l;
                rem -= l;
            }
            Buffer.BlockCopy(payload, 0, page, 27 + segCount, bodyLen);
            uint crc = ComputeOggCrc(page);
            BinaryPrimitives.WriteUInt32LittleEndian(page.AsSpan(22, 4), crc);
            return page;
        }

        private static uint ComputeOggCrc(ReadOnlySpan<byte> data)
        {
            uint crc = 0;
            for (int i = 0; i < data.Length; i++)
            {
                crc ^= (uint)data[i] << 24;
                for (int b = 0; b < 8; b++)
                    crc = (crc & 0x80000000u) != 0 ? (crc << 1) ^ 0x04C11DB7u : (crc << 1);
            }
            return crc;
        }
    }
}
