using System;
using System.Buffers.Binary;
using System.Collections.Generic;
using System.IO;

namespace OmniTune.Audio;

public sealed record Fmp4Segment(long Offset, long Size, long StartUs, long DurationUs);

/// <summary>
/// Fragmented MP4 segment index (ftyp / moov / sidx) parser for fast segment-level seeking
/// and Media Foundation edit-list workaround.
/// </summary>
public sealed class Fmp4Index
{
    public byte[] InitHeader { get; }
    public long EditUs { get; }
    public IReadOnlyList<Fmp4Segment> Segments { get; }
    public bool IsValid => InitHeader.Length > 0 && Segments.Count >= 2;

    public Fmp4Index(byte[] initHeader, long editUs, IReadOnlyList<Fmp4Segment> segments)
    {
        InitHeader = initHeader;
        EditUs = editUs;
        Segments = segments;
    }

    /// <summary>
    /// Returns the index of the segment holding <paramref name="us"/> (the last segment
    /// starting at or before it), or 0 if <paramref name="us"/> precedes the first segment.
    /// </summary>
    public int SegmentAt(long us)
    {
        if (Segments.Count == 0) return 0;
        int lo = 0;
        int hi = Segments.Count;
        while (lo < hi)
        {
            int mid = lo + ((hi - lo) >> 1);
            if (Segments[mid].StartUs <= us)
                lo = mid + 1;
            else
                hi = mid;
        }
        return lo == 0 ? 0 : lo - 1;
    }

    public static Fmp4Index? Parse(ReadOnlySpan<byte> head, long fileLength)
    {
        if (fileLength <= 0 || head.Length < 16) return null;

        int pos = 0;
        int initEnd = 0;
        bool sawMoov = false;
        int n = head.Length;

        while (pos + 8 <= n)
        {
            ulong size = BinaryPrimitives.ReadUInt32BigEndian(head.Slice(pos, 4));
            ReadOnlySpan<byte> type = head.Slice(pos + 4, 4);
            int header = 8;
            if (size == 1)
            {
                if (pos + 16 > n) break;
                size = BinaryPrimitives.ReadUInt64BigEndian(head.Slice(pos + 8, 8));
                header = 16;
            }
            else if (size == 0)
            {
                size = (ulong)(fileLength - pos);
            }

            if (size < (ulong)header) return null;

            if (IsBox(type, "moov")) sawMoov = true;
            if (IsBox(type, "moof")) break;

            if (!IsBox(type, "sidx"))
            {
                if ((ulong)pos + size > (ulong)n) return null;
                initEnd = pos + (int)size;
                pos = initEnd;
                continue;
            }

            if (!sawMoov || (ulong)pos + size > (ulong)n) return null;

            int p = pos + header;
            int boxEnd = pos + (int)size;
            if (boxEnd - p < 12) return null;

            byte version = head[p];
            p += 4; // version + flags
            p += 4; // reference_ID
            uint timescale = BinaryPrimitives.ReadUInt32BigEndian(head.Slice(p, 4));
            p += 4;
            if (timescale == 0) return null;

            ulong earliest;
            ulong firstOffset;
            if (version == 0)
            {
                if (boxEnd - p < 8) return null;
                earliest = BinaryPrimitives.ReadUInt32BigEndian(head.Slice(p, 4));
                firstOffset = BinaryPrimitives.ReadUInt32BigEndian(head.Slice(p + 4, 4));
                p += 8;
            }
            else
            {
                if (boxEnd - p < 16) return null;
                earliest = BinaryPrimitives.ReadUInt64BigEndian(head.Slice(p, 8));
                firstOffset = BinaryPrimitives.ReadUInt64BigEndian(head.Slice(p + 8, 8));
                p += 16;
            }

            if (boxEnd - p < 4) return null;
            ushort count = BinaryPrimitives.ReadUInt16BigEndian(head.Slice(p + 2, 2));
            p += 4;
            if (boxEnd - p < count * 12) return null;

            long offset = (long)((ulong)pos + size + firstOffset);
            ulong t = earliest;
            var segments = new List<Fmp4Segment>(count);

            for (int i = 0; i < count; i++, p += 12)
            {
                uint refWord = BinaryPrimitives.ReadUInt32BigEndian(head.Slice(p, 4));
                if ((refWord & 0x8000_0000u) != 0) return null;

                long segSize = refWord & 0x7FFF_FFFFu;
                uint dur = BinaryPrimitives.ReadUInt32BigEndian(head.Slice(p + 4, 4));
                long startUs = (long)((UInt128)t * 1_000_000 / timescale);
                long durUs = (long)((UInt128)dur * 1_000_000 / timescale);

                if (offset < 0 || offset + segSize > fileLength) return null;
                segments.Add(new Fmp4Segment(offset, segSize, startUs, durUs));
                offset += segSize;
                t += dur;
            }

            if (segments.Count == 0 || initEnd <= 0) return null;

            bool needSort = false;
            for (int i = 1; i < segments.Count; i++)
            {
                if (segments[i].StartUs < segments[i - 1].StartUs)
                {
                    needSort = true;
                    break;
                }
            }
            if (needSort)
                segments.Sort((a, b) => a.StartUs.CompareTo(b.StartUs));

            byte[] initHeader = head[..initEnd].ToArray();
            long editUs = TakeEditList(initHeader);
            return new Fmp4Index(initHeader, editUs, segments);
        }

        return null;
    }

    private static bool TryReadBox(ReadOnlySpan<byte> buf, int pos, int limit, out ulong size, out int header)
    {
        size = 0;
        header = 8;
        if (pos + 8 > limit) return false;
        size = BinaryPrimitives.ReadUInt32BigEndian(buf.Slice(pos, 4));
        if (size == 1)
        {
            if (pos + 16 > limit) return false;
            size = BinaryPrimitives.ReadUInt64BigEndian(buf.Slice(pos + 8, 8));
            header = 16;
        }
        else if (size == 0)
        {
            size = (ulong)(limit - pos);
        }
        return size >= (ulong)header && (ulong)pos + size <= (ulong)limit;
    }

    public static long TakeEditList(byte[] init)
    {
        if (init == null || init.Length < 16) return 0;

        long editUs = 0;
        int pos = 0;
        while (TryReadBox(init, pos, init.Length, out ulong moovSize, out int moovHdr))
        {
            if (IsBox(init.AsSpan(pos + 4, 4), "moov"))
            {
                int mOff = pos + moovHdr;
                int mEnd = pos + (int)moovSize;
                while (TryReadBox(init, mOff, mEnd, out ulong trakSize, out int trakHdr))
                {
                    if (IsBox(init.AsSpan(mOff + 4, 4), "trak"))
                    {
                        uint timescale = 0;
                        long mediaTime = 0;
                        int tOff = mOff + trakHdr;
                        int tEnd = mOff + (int)trakSize;

                        while (TryReadBox(init, tOff, tEnd, out ulong boxSize, out int boxHdr))
                        {
                            var boxType = init.AsSpan(tOff + 4, 4);
                            if (IsBox(boxType, "mdia"))
                            {
                                int dOff = tOff + boxHdr;
                                int dEnd = tOff + (int)boxSize;
                                while (TryReadBox(init, dOff, dEnd, out ulong ds, out int dsHdr))
                                {
                                    if (IsBox(init.AsSpan(dOff + 4, 4), "mdhd") && ds >= (ulong)(dsHdr + 20))
                                    {
                                        int p = dOff + dsHdr;
                                        timescale = init[p] == 1
                                            ? (ds >= (ulong)(dsHdr + 24) ? BinaryPrimitives.ReadUInt32BigEndian(init.AsSpan(p + 20, 4)) : 0)
                                            : BinaryPrimitives.ReadUInt32BigEndian(init.AsSpan(p + 12, 4));
                                    }
                                    dOff += (int)ds;
                                }
                            }
                            else if (IsBox(boxType, "edts"))
                            {
                                int eOff = tOff + boxHdr;
                                int eEnd = tOff + (int)boxSize;
                                while (TryReadBox(init, eOff, eEnd, out ulong es, out int esHdr))
                                {
                                    if (IsBox(init.AsSpan(eOff + 4, 4), "elst") && es >= (ulong)(esHdr + 8))
                                    {
                                        int p = eOff + esHdr;
                                        if (BinaryPrimitives.ReadUInt32BigEndian(init.AsSpan(p + 4, 4)) > 0)
                                        {
                                            if (init[p] == 1 && es >= (ulong)(esHdr + 28))
                                                mediaTime = BinaryPrimitives.ReadInt64BigEndian(init.AsSpan(p + 16, 8));
                                            else if (init[p] == 0 && es >= (ulong)(esHdr + 20))
                                                mediaTime = BinaryPrimitives.ReadInt32BigEndian(init.AsSpan(p + 12, 4));
                                        }
                                    }
                                    eOff += (int)es;
                                }

                                init[tOff + 4] = (byte)'f';
                                init[tOff + 5] = (byte)'r';
                                init[tOff + 6] = (byte)'e';
                                init[tOff + 7] = (byte)'e';
                            }

                            tOff += (int)boxSize;
                        }

                        if (timescale > 0 && mediaTime > 0 && editUs == 0)
                            editUs = mediaTime * 1_000_000L / timescale;
                    }

                    mOff += (int)trakSize;
                }
            }

            pos += (int)moovSize;
        }
        return editUs;
    }

    private static bool IsBox(ReadOnlySpan<byte> type, string name) =>
        type.Length >= 4 &&
        type[0] == (byte)name[0] &&
        type[1] == (byte)name[1] &&
        type[2] == (byte)name[2] &&
        type[3] == (byte)name[3];
}

/// <summary>
/// Seekable, read-only virtual stream exposing <see cref="InitHeader"/> bytes [0..InitHeader.Length)
/// followed seamlessly by <c>innerStream</c> starting at <c>segmentOffset</c>.
/// </summary>
public sealed class ByteStreamView : Stream
{
    private readonly byte[] _initHeader;
    private readonly Stream _inner;
    private readonly long _segmentOffset;
    private readonly long _length;
    private readonly bool _leaveOpen;
    private long _pos;

    public ByteStreamView(byte[] initHeader, Stream innerStream, long segmentOffset, long segmentRangeLength = -1, bool leaveOpen = false)
    {
        _initHeader = initHeader ?? throw new ArgumentNullException(nameof(initHeader));
        _inner = innerStream ?? throw new ArgumentNullException(nameof(innerStream));
        if (!innerStream.CanRead || !innerStream.CanSeek)
            throw new ArgumentException("Inner stream must be readable and seekable.", nameof(innerStream));
        _segmentOffset = Math.Max(0, segmentOffset);
        _leaveOpen = leaveOpen;

        long availTail = Math.Max(0, _inner.Length - _segmentOffset);
        long tailLen = segmentRangeLength >= 0 ? Math.Min(segmentRangeLength, availTail) : availTail;
        _length = _initHeader.Length + tailLen;
    }

    public byte[] InitHeader => _initHeader;
    public long SegmentOffset => _segmentOffset;

    public override bool CanRead => true;
    public override bool CanSeek => true;
    public override bool CanWrite => false;
    public override long Length => _length;

    public override long Position
    {
        get => _pos;
        set
        {
            if (value < 0) throw new ArgumentOutOfRangeException(nameof(value));
            _pos = value;
        }
    }

    public override void Flush() { }

    public override int Read(byte[] buffer, int offset, int count)
    {
        ValidateBufferArguments(buffer, offset, count);
        return Read(buffer.AsSpan(offset, count));
    }

    public override int Read(Span<byte> buffer)
    {
        if (buffer.IsEmpty || _pos >= _length) return 0;

        int maxToRead = (int)Math.Min(buffer.Length, _length - _pos);
        int totalRead = 0;

        if (_pos < _initHeader.Length)
        {
            int fromInit = (int)Math.Min(maxToRead, _initHeader.Length - _pos);
            _initHeader.AsSpan((int)_pos, fromInit).CopyTo(buffer[..fromInit]);
            _pos += fromInit;
            totalRead += fromInit;
            if (totalRead == maxToRead) return totalRead;
        }

        long innerTarget = _pos - _initHeader.Length + _segmentOffset;
        if (_inner.Position != innerTarget)
            _inner.Position = innerTarget;

        int n = _inner.Read(buffer[totalRead..maxToRead]);
        if (n > 0)
        {
            _pos += n;
            totalRead += n;
        }
        return totalRead;
    }

    public override long Seek(long offset, SeekOrigin origin)
    {
        long target = origin switch
        {
            SeekOrigin.Begin => offset,
            SeekOrigin.Current => _pos + offset,
            SeekOrigin.End => _length + offset,
            _ => throw new ArgumentOutOfRangeException(nameof(origin))
        };
        if (target < 0) throw new IOException("Attempted to seek before the beginning of the stream.");
        _pos = target;
        return _pos;
    }

    public override void SetLength(long value) => throw new NotSupportedException();
    public override void Write(byte[] buffer, int offset, int count) => throw new NotSupportedException();

    protected override void Dispose(bool disposing)
    {
        if (disposing && !_leaveOpen)
            _inner.Dispose();
        base.Dispose(disposing);
    }
}
