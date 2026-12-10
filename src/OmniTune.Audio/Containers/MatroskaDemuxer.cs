using System;
using System.Buffers.Binary;
using System.Collections.Generic;
using System.IO;
using System.Text;

namespace OmniTune.Audio.Containers;

/// <summary>
/// Full EBML / Matroska / WebM demuxer (1:1 ShadeTube MatroskaDemuxer parity).
/// Supports SeekHead, Info (TimecodeScale, Duration), Tracks (A_OPUS, A_VORBIS, A_AAC, CodecPrivate,
/// Channels, SampleRate, CodecDelay, SeekPreRoll), Cues (fast keyframe seeking), and Cluster
/// SimpleBlock / BlockGroup / DiscardPadding with Xiph, EBML, and Fixed lacing.
/// </summary>
public sealed class MatroskaDemuxer : IDisposable
{
    public enum AudioCodec { Unknown, Opus, Vorbis, Aac }

    public sealed record Packet(byte[] Data, long PtsNs, long DiscardPaddingNs, int TrackNumber);
    private sealed record CuePoint(long TimeNs, long ClusterOffset);

    private readonly Stream _stream;
    private readonly bool _leaveOpen;
    private readonly long _streamLength;
    private readonly List<CuePoint> _cues = [];
    private readonly Queue<Packet> _pendingLaced = new();

    private long _segmentDataStart;
    private long _segmentEnd;
    private long _firstClusterOffset = -1;
    private long _curClusterOffset = -1;
    private long _curClusterTimecode;
    private long _clusterEnd = -1;

    public bool IsValid { get; private set; }
    public AudioCodec Codec { get; private set; } = AudioCodec.Unknown;
    public string CodecId { get; private set; } = "";
    public int TrackNumber { get; private set; } = 1;
    public int Channels { get; private set; } = 2;
    public int SampleRate { get; private set; } = 48000;
    public long TimecodeScaleNs { get; private set; } = 1_000_000L; // 1 ms default
    public double DurationNs { get; private set; }
    public long DurationMs => DurationNs > 0 ? (long)Math.Round(DurationNs / 1_000_000.0) : 0;
    public long CodecDelayNs { get; private set; }
    public long SeekPreRollNs { get; private set; } = 80_000_000L; // 80 ms Opus default
    public byte[] CodecPrivate { get; private set; } = [];
    public int CueCount => _cues.Count;

    public static bool IsEbmlMagic(ReadOnlySpan<byte> head) =>
        head.Length >= 4 && head[0] == 0x1A && head[1] == 0x45 && head[2] == 0xDF && head[3] == 0xA3;

    public MatroskaDemuxer(Stream stream, bool leaveOpen = false)
    {
        _stream = stream ?? throw new ArgumentNullException(nameof(stream));
        _leaveOpen = leaveOpen;
        _streamLength = stream.CanSeek ? stream.Length : long.MaxValue;
        IsValid = ParseHeaders();
    }

    public bool Seek(long targetNs)
    {
        if (!IsValid || !_stream.CanSeek) return false;
        _pendingLaced.Clear();

        long seekPos = _firstClusterOffset;
        if (_cues.Count > 0)
        {
            int lo = 0, hi = _cues.Count;
            while (lo < hi)
            {
                int mid = lo + ((hi - lo) >> 1);
                if (_cues[mid].TimeNs <= targetNs) lo = mid + 1;
                else hi = mid;
            }
            int idx = Math.Max(0, lo - 1);
            seekPos = _cues[idx].ClusterOffset;
        }
        else if (targetNs <= 0 && _firstClusterOffset >= 0)
        {
            seekPos = _firstClusterOffset;
        }

        if (seekPos < _segmentDataStart) seekPos = _firstClusterOffset;
        if (seekPos < 0 || seekPos >= _segmentEnd) return false;

        _stream.Position = seekPos;
        _curClusterOffset = -1;
        _clusterEnd = -1;
        return true;
    }

    public Packet? ReadNextPacket()
    {
        if (!IsValid) return null;
        if (_pendingLaced.Count > 0) return _pendingLaced.Dequeue();

        while (_stream.Position < _segmentEnd)
        {
            long elemPos = _stream.Position;
            if (!TryReadElementHeader(out uint id, out long size, out bool unknownSize))
                return null;

            long payloadStart = _stream.Position;
            long elemEnd = unknownSize ? _segmentEnd : Math.Min(_segmentEnd, payloadStart + size);

            if (id == 0x1F43B675) // Cluster
            {
                _curClusterOffset = elemPos;
                _curClusterTimecode = 0;
                _clusterEnd = elemEnd;
                continue; // descend into Cluster children
            }

            if (_clusterEnd > 0 && payloadStart <= _clusterEnd)
            {
                if (id == 0xE7) // Timecode (Cluster timestamp)
                {
                    _curClusterTimecode = ReadUInt(size);
                }
                else if (id == 0xA3) // SimpleBlock
                {
                    if (TryEnqueueBlock(elemEnd, discardPaddingNs: 0))
                        return _pendingLaced.Dequeue();
                }
                else if (id == 0xA0) // BlockGroup
                {
                    long blockStart = -1, blockEnd = -1;
                    long discardNs = 0;
                    while (_stream.Position < elemEnd)
                    {
                        if (!TryReadElementHeader(out uint cid, out long csize, out bool cUnk)) break;
                        long cp = _stream.Position;
                        long ce = cUnk ? elemEnd : Math.Min(elemEnd, cp + csize);
                        if (cid == 0xA1) { blockStart = cp; blockEnd = ce; } // Block
                        else if (cid == 0x75A2) { discardNs = ReadSInt(csize); } // DiscardPadding
                        _stream.Position = ce;
                    }
                    if (blockStart >= 0)
                    {
                        long saved = _stream.Position;
                        _stream.Position = blockStart;
                        TryEnqueueBlock(blockEnd, discardNs);
                        _stream.Position = saved;
                        if (_pendingLaced.Count > 0) return _pendingLaced.Dequeue();
                    }
                    _stream.Position = elemEnd;
                    continue;
                }
            }

            _stream.Position = elemEnd;
        }

        return null;
    }

    private bool ParseHeaders()
    {
        if (!_stream.CanSeek) return false;
        _stream.Position = 0;

        // 1. EBML header (0x1A45DFA3)
        if (!TryReadElementHeader(out uint ebmlId, out long ebmlSize, out bool ebmlUnk) || ebmlId != 0x1A45DFA3)
            return false;
        _stream.Position = ebmlUnk ? _stream.Position : Math.Min(_streamLength, _stream.Position + ebmlSize);

        // 2. Segment (0x18538067)
        if (!TryReadElementHeader(out uint segId, out long segSize, out bool segUnk) || segId != 0x18538067)
            return false;
        _segmentDataStart = _stream.Position;
        _segmentEnd = segUnk ? _streamLength : Math.Min(_streamLength, _segmentDataStart + segSize);

        bool gotInfo = false, gotTracks = false;
        long seekCuesRel = -1, seekInfoRel = -1, seekTracksRel = -1;

        // Scan top-level Segment elements until first Cluster (or all meta found)
        while (_stream.Position < _segmentEnd)
        {
            long elemPos = _stream.Position;
            if (!TryReadElementHeader(out uint id, out long size, out bool unk)) break;
            long payloadStart = _stream.Position;
            long elemEnd = unk ? _segmentEnd : Math.Min(_segmentEnd, payloadStart + size);

            if (id == 0x114D9B74) // SeekHead
            {
                ParseSeekHead(elemEnd, ref seekInfoRel, ref seekTracksRel, ref seekCuesRel);
            }
            else if (id == 0x1549A966) // Info
            {
                ParseInfo(elemEnd);
                gotInfo = true;
            }
            else if (id == 0x1654AE6B) // Tracks
            {
                ParseTracks(elemEnd);
                gotTracks = TrackNumber > 0 && Codec != AudioCodec.Unknown;
            }
            else if (id == 0x1C53BB6B) // Cues
            {
                ParseCues(elemEnd);
            }
            else if (id == 0x1F43B675) // First Cluster
            {
                _firstClusterOffset = elemPos;
                break;
            }

            if (unk) break;
            _stream.Position = elemEnd;
        }

        // If SeekHead points to Info/Tracks/Cues beyond first Cluster (common in muxers), fetch them
        if (!gotInfo && seekInfoRel >= 0 && _segmentDataStart + seekInfoRel < _segmentEnd)
        {
            _stream.Position = _segmentDataStart + seekInfoRel;
            if (TryReadElementHeader(out uint id, out long sz, out _) && id == 0x1549A966)
                ParseInfo(Math.Min(_segmentEnd, _stream.Position + sz));
        }
        if (!gotTracks && seekTracksRel >= 0 && _segmentDataStart + seekTracksRel < _segmentEnd)
        {
            _stream.Position = _segmentDataStart + seekTracksRel;
            if (TryReadElementHeader(out uint id, out long sz, out _) && id == 0x1654AE6B)
                ParseTracks(Math.Min(_segmentEnd, _stream.Position + sz));
        }
        if (_cues.Count == 0 && seekCuesRel >= 0 && _segmentDataStart + seekCuesRel < _segmentEnd)
        {
            _stream.Position = _segmentDataStart + seekCuesRel;
            if (TryReadElementHeader(out uint id, out long sz, out _) && id == 0x1C53BB6B)
                ParseCues(Math.Min(_segmentEnd, _stream.Position + sz));
        }

        if (_firstClusterOffset < 0 || Codec == AudioCodec.Unknown)
            return false;

        _cues.Sort((a, b) => a.TimeNs.CompareTo(b.TimeNs));
        _stream.Position = _firstClusterOffset;
        return true;
    }

    private void ParseSeekHead(long end, ref long infoRel, ref long tracksRel, ref long cuesRel)
    {
        while (_stream.Position < end)
        {
            if (!TryReadElementHeader(out uint id, out long sz, out bool unk)) break;
            long ce = unk ? end : Math.Min(end, _stream.Position + sz);
            if (id == 0x4DBB) // Seek
            {
                uint targetId = 0;
                long posRel = -1;
                while (_stream.Position < ce)
                {
                    if (!TryReadElementHeader(out uint sid, out long ssz, out bool sunk)) break;
                    long sce = sunk ? ce : Math.Min(ce, _stream.Position + ssz);
                    if (sid == 0x53AB && ssz <= 4) targetId = (uint)ReadUInt(ssz);
                    else if (sid == 0x53AC) posRel = (long)ReadUInt(ssz);
                    _stream.Position = sce;
                }
                if (targetId == 0x1549A966 && posRel >= 0) infoRel = posRel;
                else if (targetId == 0x1654AE6B && posRel >= 0) tracksRel = posRel;
                else if (targetId == 0x1C53BB6B && posRel >= 0) cuesRel = posRel;
            }
            _stream.Position = ce;
        }
    }

    private void ParseInfo(long end)
    {
        double rawDuration = 0;
        while (_stream.Position < end)
        {
            if (!TryReadElementHeader(out uint id, out long sz, out bool unk)) break;
            long ce = unk ? end : Math.Min(end, _stream.Position + sz);
            if (id == 0x2AD7B1) TimecodeScaleNs = Math.Max(1, ReadUInt(sz));
            else if (id == 0x4489) rawDuration = ReadFloat(sz);
            _stream.Position = ce;
        }
        if (rawDuration > 0) DurationNs = rawDuration * TimecodeScaleNs;
    }

    private void ParseTracks(long end)
    {
        while (_stream.Position < end)
        {
            if (!TryReadElementHeader(out uint id, out long sz, out bool unk)) break;
            long ce = unk ? end : Math.Min(end, _stream.Position + sz);
            if (id == 0xAE) // TrackEntry
            {
                int trackNo = 0, trackType = 0, ch = 2, sr = 48000;
                long delay = 0, preRoll = 80_000_000L;
                string codecId = "";
                byte[] priv = [];
                while (_stream.Position < ce)
                {
                    if (!TryReadElementHeader(out uint tid, out long tsz, out bool tunk)) break;
                    long tce = tunk ? ce : Math.Min(ce, _stream.Position + tsz);
                    if (tid == 0xD7) trackNo = (int)ReadUInt(tsz);
                    else if (tid == 0x83) trackType = (int)ReadUInt(tsz);
                    else if (tid == 0x86) codecId = ReadAscii(tsz);
                    else if (tid == 0x63A2 && tsz is > 0 and < 1_048_576) priv = ReadBytes((int)tsz);
                    else if (tid == 0x56AA) delay = ReadUInt(tsz);
                    else if (tid == 0x56BB) preRoll = ReadUInt(tsz);
                    else if (tid == 0xE1) // Audio sub-element
                    {
                        while (_stream.Position < tce)
                        {
                            if (!TryReadElementHeader(out uint aid, out long asz, out bool aunk)) break;
                            long ace = aunk ? tce : Math.Min(tce, _stream.Position + asz);
                            if (aid == 0xB5) sr = Math.Clamp((int)Math.Round(ReadFloat(asz)), 8000, 384000);
                            else if (aid == 0x9F) ch = Math.Clamp((int)ReadUInt(asz), 1, 8);
                            _stream.Position = ace;
                        }
                    }
                    _stream.Position = tce;
                }
                if (trackType == 2) // Audio track
                {
                    var mapped = codecId switch
                    {
                        "A_OPUS" => AudioCodec.Opus,
                        "A_VORBIS" => AudioCodec.Vorbis,
                        _ when codecId.StartsWith("A_AAC", StringComparison.OrdinalIgnoreCase) => AudioCodec.Aac,
                        _ => AudioCodec.Unknown
                    };
                    if (mapped != AudioCodec.Unknown && (Codec == AudioCodec.Unknown || mapped == AudioCodec.Opus))
                    {
                        TrackNumber = trackNo > 0 ? trackNo : 1;
                        CodecId = codecId;
                        Codec = mapped;
                        Channels = ch;
                        SampleRate = mapped == AudioCodec.Opus ? 48000 : sr;
                        CodecDelayNs = delay;
                        SeekPreRollNs = preRoll;
                        CodecPrivate = priv;
                    }
                }
            }
            _stream.Position = ce;
        }
    }

    private void ParseCues(long end)
    {
        while (_stream.Position < end)
        {
            if (!TryReadElementHeader(out uint id, out long sz, out bool unk)) break;
            long ce = unk ? end : Math.Min(end, _stream.Position + sz);
            if (id == 0xBB) // CuePoint
            {
                long cueTime = -1;
                long clusterPos = -1;
                while (_stream.Position < ce)
                {
                    if (!TryReadElementHeader(out uint cid, out long csz, out bool cunk)) break;
                    long cce = cunk ? ce : Math.Min(ce, _stream.Position + csz);
                    if (cid == 0xB3) cueTime = ReadUInt(csz);
                    else if (cid == 0xB7) // CueTrackPositions
                    {
                        while (_stream.Position < cce)
                        {
                            if (!TryReadElementHeader(out uint pid, out long psz, out bool punk)) break;
                            long pce = punk ? cce : Math.Min(cce, _stream.Position + psz);
                            if (pid == 0xF1 && clusterPos < 0) clusterPos = _segmentDataStart + ReadUInt(psz);
                            _stream.Position = pce;
                        }
                    }
                    _stream.Position = cce;
                }
                if (cueTime >= 0 && clusterPos >= _segmentDataStart)
                    _cues.Add(new CuePoint(cueTime * TimecodeScaleNs, clusterPos));
            }
            _stream.Position = ce;
        }
    }

    private bool TryEnqueueBlock(long blockEnd, long discardPaddingNs)
    {
        int avail = (int)(blockEnd - _stream.Position);
        if (avail < 4 || avail > 16 * 1024 * 1024)
        {
            _stream.Position = blockEnd;
            return false;
        }

        if (!TryReadVint(out ulong trackNo, out _)) { _stream.Position = blockEnd; return false; }
        if ((int)trackNo != TrackNumber) { _stream.Position = blockEnd; return false; }

        int hdrRemain = (int)(blockEnd - _stream.Position);
        if (hdrRemain < 3) { _stream.Position = blockEnd; return false; }

        Span<byte> hdr = stackalloc byte[3];
        if (!ReadExact(hdr)) { _stream.Position = blockEnd; return false; }
        short relTs = BinaryPrimitives.ReadInt16BigEndian(hdr);
        byte flags = hdr[2];
        int lacing = (flags >> 1) & 0x03;

        long ptsNs = (_curClusterTimecode + relTs) * TimecodeScaleNs;
        int payloadLen = (int)(blockEnd - _stream.Position);
        if (payloadLen <= 0) return false;
        var payload = ReadBytes(payloadLen);

        if (lacing == 0)
        {
            _pendingLaced.Enqueue(new Packet(payload, ptsNs, discardPaddingNs, (int)trackNo));
            return true;
        }

        int frameCount = payload[0] + 1;
        int pos = 1;
        var sizes = new int[frameCount];
        if (lacing == 1) // Xiph lacing
        {
            int used = 0;
            for (int i = 0; i < frameCount - 1; i++)
            {
                int sz = 0;
                while (pos < payload.Length)
                {
                    byte b = payload[pos++];
                    sz += b;
                    if (b != 255) break;
                }
                sizes[i] = sz;
                used += sz;
            }
            sizes[frameCount - 1] = Math.Max(0, payload.Length - pos - used);
        }
        else if (lacing == 2) // Fixed-size lacing
        {
            int each = (payload.Length - pos) / frameCount;
            Array.Fill(sizes, each);
        }
        else // EBML lacing (3)
        {
            int used = 0;
            if (!TryDecodeMemoryVint(payload, ref pos, out ulong firstSz, signed: false)) return false;
            int prevSz = (int)firstSz;
            sizes[0] = prevSz;
            used += prevSz;
            for (int i = 1; i < frameCount - 1; i++)
            {
                if (!TryDecodeMemoryVint(payload, ref pos, out ulong delta, signed: true)) return false;
                prevSz += unchecked((int)(long)delta);
                sizes[i] = Math.Max(0, prevSz);
                used += sizes[i];
            }
            sizes[frameCount - 1] = Math.Max(0, payload.Length - pos - used);
        }

        for (int i = 0; i < frameCount; i++)
        {
            int fsz = Math.Min(sizes[i], Math.Max(0, payload.Length - pos));
            if (fsz <= 0) break;
            var frame = new byte[fsz];
            Buffer.BlockCopy(payload, pos, frame, 0, fsz);
            pos += fsz;
            long pad = i == frameCount - 1 ? discardPaddingNs : 0;
            _pendingLaced.Enqueue(new Packet(frame, ptsNs, pad, (int)trackNo));
        }
        return _pendingLaced.Count > 0;
    }

    private bool TryReadElementHeader(out uint id, out long size, out bool unknownSize)
    {
        id = 0; size = 0; unknownSize = false;
        int b0 = _stream.ReadByte();
        if (b0 < 0) return false;

        int idLen = 1;
        uint mask = 0x80;
        while (idLen <= 4 && (b0 & mask) == 0) { mask >>= 1; idLen++; }
        if (idLen > 4) return false;

        uint rawId = (uint)b0;
        for (int i = 1; i < idLen; i++)
        {
            int bi = _stream.ReadByte();
            if (bi < 0) return false;
            rawId = (rawId << 8) | (uint)bi;
        }
        id = rawId;

        if (!TryReadVint(out ulong vSize, out bool allOnes)) return false;
        unknownSize = allOnes;
        size = (long)vSize;
        return true;
    }

    private bool TryReadVint(out ulong val, out bool allOnes)
    {
        val = 0; allOnes = false;
        int b0 = _stream.ReadByte();
        if (b0 < 0) return false;
        int len = 1;
        int mask = 0x80;
        while (len <= 8 && (b0 & mask) == 0) { mask >>= 1; len++; }
        if (len > 8) return false;

        ulong v = (ulong)(b0 & ~mask);
        ulong ones = (ulong)(0xFF & ~mask);
        for (int i = 1; i < len; i++)
        {
            int bi = _stream.ReadByte();
            if (bi < 0) return false;
            v = (v << 8) | (uint)bi;
            ones = (ones << 8) | 0xFFu;
        }
        val = v;
        allOnes = v == ones;
        return true;
    }

    private static bool TryDecodeMemoryVint(byte[] data, ref int pos, out ulong val, bool signed)
    {
        val = 0;
        if (pos >= data.Length) return false;
        byte b0 = data[pos++];
        int len = 1, mask = 0x80;
        while (len <= 8 && (b0 & mask) == 0) { mask >>= 1; len++; }
        if (len > 8 || pos + len - 1 > data.Length) return false;
        ulong v = (ulong)(b0 & ~mask);
        for (int i = 1; i < len; i++) v = (v << 8) | data[pos++];
        if (signed)
        {
            long bias = (1L << (7 * len - 1)) - 1;
            val = unchecked((ulong)((long)v - bias));
        }
        else val = v;
        return true;
    }

    private long ReadUInt(long size)
    {
        if (size <= 0 || size > 8) { _stream.Position += Math.Max(0, size); return 0; }
        Span<byte> b = stackalloc byte[(int)size];
        if (!ReadExact(b)) return 0;
        long v = 0;
        for (int i = 0; i < b.Length; i++) v = (v << 8) | b[i];
        return v;
    }

    private long ReadSInt(long size)
    {
        if (size <= 0 || size > 8) { _stream.Position += Math.Max(0, size); return 0; }
        Span<byte> b = stackalloc byte[(int)size];
        if (!ReadExact(b)) return 0;
        long v = (sbyte)b[0];
        for (int i = 1; i < b.Length; i++) v = (v << 8) | b[i];
        return v;
    }

    private double ReadFloat(long size)
    {
        if (size == 4)
        {
            Span<byte> b = stackalloc byte[4];
            return ReadExact(b) ? BinaryPrimitives.ReadSingleBigEndian(b) : 0;
        }
        if (size == 8)
        {
            Span<byte> b = stackalloc byte[8];
            return ReadExact(b) ? BinaryPrimitives.ReadDoubleBigEndian(b) : 0;
        }
        _stream.Position += Math.Max(0, size);
        return 0;
    }

    private string ReadAscii(long size)
    {
        if (size <= 0 || size > 4096) return "";
        return Encoding.UTF8.GetString(ReadBytes((int)size)).TrimEnd('\0');
    }

    private byte[] ReadBytes(int len)
    {
        var buf = new byte[len];
        ReadExact(buf);
        return buf;
    }

    private bool ReadExact(Span<byte> dst)
    {
        int got = 0;
        while (got < dst.Length)
        {
            int n = _stream.Read(dst[got..]);
            if (n <= 0) return false;
            got += n;
        }
        return true;
    }

    public void Dispose()
    {
        if (!_leaveOpen) _stream.Dispose();
    }
}
