using System;
using System.IO;

namespace OmniTune.Audio;

/// <summary>
/// Port of ShadeTube's Fmp4Index edit-list fix for Windows Media Foundation.
/// Fragmented MP4 streams from YouTube often carry a moov/trak/edts/elst box to trim ~21-74 ms of
/// AAC encoder priming; Media Foundation's MPEG-4 Source Reader fails to emit any samples when an
/// edit list sits on a fragmented track and immediately reports EndOfStream at 0:00.
/// Renaming the 4-byte "edts" box type to "free" in an in-memory view of the init header leaves all
/// file offsets untouched while allowing Media Foundation to decode every sample cleanly.
/// </summary>
internal sealed class Fmp4EditFixStream : Stream
{
    private readonly Stream _inner;
    private readonly byte[] _patchedInit;

    public long EditUs { get; }

    private Fmp4EditFixStream(Stream inner, byte[] patchedInit, long editUs)
    {
        _inner = inner;
        _patchedInit = patchedInit;
        EditUs = editUs;
    }

    public static Fmp4EditFixStream? TryCreate(string filePath)
    {
        FileStream? fs = null;
        try
        {
            fs = File.OpenRead(filePath);
            var fix = TryCreate(fs);
            if (fix == null) fs.Dispose();
            return fix;
        }
        catch
        {
            fs?.Dispose();
            return null;
        }
    }

    public static Fmp4EditFixStream? TryCreate(Stream stream)
    {
        try
        {
            if (!stream.CanRead || !stream.CanSeek) return null;
            int headLen = (int)Math.Min(65536, stream.Length);
            if (headLen < 32) return null;

            stream.Position = 0;
            var head = new byte[headLen];
            int totalRead = 0;
            while (totalRead < headLen)
            {
                int n = stream.Read(head, totalRead, headLen - totalRead);
                if (n <= 0) break;
                totalRead += n;
            }

            var patched = TryFreeFragmentedEditList(head.AsSpan(0, totalRead), out long editUs);
            if (patched == null)
            {
                stream.Position = 0;
                return null;
            }

            stream.Position = 0;
            return new Fmp4EditFixStream(stream, patched, editUs);
        }
        catch
        {
            try { stream.Position = 0; } catch { }
            return null;
        }
    }

    public static byte[]? TryFreeFragmentedEditList(ReadOnlySpan<byte> head, out long editUs)
    {
        editUs = 0;
        int pos = 0;
        while (pos + 8 <= head.Length)
        {
            ulong size = Be32(head, pos);
            if (size == 1)
            {
                if (pos + 16 > head.Length) return null;
                size = Be64(head, pos + 8);
            }
            if (size < 8 || pos + (long)size > head.Length) return null;
            if (IsBox(head, pos + 4, "moof") || IsBox(head, pos + 4, "mdat")) return null;
            if (!IsBox(head, pos + 4, "moov"))
            {
                pos += (int)size;
                continue;
            }

            int end = pos + (int)size;
            var init = head[..end].ToArray();
            bool fragmented = false;
            int mOff = pos + 8;
            while (mOff + 8 <= end)
            {
                uint ms = Be32(init, mOff);
                if (ms < 8 || mOff + ms > end) break;
                if (IsBox(init, mOff + 4, "mvex")) fragmented = true;
                mOff += (int)ms;
            }
            if (!fragmented) return null;

            mOff = pos + 8;
            while (mOff + 8 <= end)
            {
                uint ts = Be32(init, mOff);
                if (ts < 8 || mOff + ts > end) break;
                if (IsBox(init, mOff + 4, "trak"))
                {
                    uint timescale = 0;
                    long mediaTime = 0;
                    int tOff = mOff + 8;
                    int tEnd = mOff + (int)ts;
                    while (tOff + 8 <= tEnd)
                    {
                        uint bs = Be32(init, tOff);
                        if (bs < 8 || tOff + bs > tEnd) break;
                        if (IsBox(init, tOff + 4, "mdia"))
                        {
                            int dOff = tOff + 8;
                            int dEnd = tOff + (int)bs;
                            while (dOff + 8 <= dEnd)
                            {
                                uint ds = Be32(init, dOff);
                                if (ds < 8 || dOff + ds > dEnd) break;
                                if (IsBox(init, dOff + 4, "mdhd") && ds >= 32)
                                {
                                    int p = dOff + 8;
                                    timescale = init[p] == 1 ? (ds >= 44 ? Be32(init, p + 20) : 0) : Be32(init, p + 12);
                                }
                                dOff += (int)ds;
                            }
                        }
                        else if (IsBox(init, tOff + 4, "edts"))
                        {
                            int eOff = tOff + 8;
                            int eEnd = tOff + (int)bs;
                            while (eOff + 8 <= eEnd)
                            {
                                uint es = Be32(init, eOff);
                                if (es < 8 || eOff + es > eEnd) break;
                                if (IsBox(init, eOff + 4, "elst") && es >= 16)
                                {
                                    int p = eOff + 8;
                                    if (Be32(init, p + 4) > 0)
                                    {
                                        if (init[p] == 1 && es >= 16 + 20) mediaTime = (long)Be64(init, p + 16);
                                        else if (init[p] == 0 && es >= 16 + 12) mediaTime = (int)Be32(init, p + 12);
                                    }
                                }
                                eOff += (int)es;
                            }
                            init[tOff + 4] = (byte)'f';
                            init[tOff + 5] = (byte)'r';
                            init[tOff + 6] = (byte)'e';
                            init[tOff + 7] = (byte)'e';
                        }
                        tOff += (int)bs;
                    }
                    if (timescale > 0 && mediaTime > 0 && editUs == 0)
                        editUs = mediaTime * 1_000_000L / timescale;
                }
                mOff += (int)ts;
            }
            return editUs > 0 ? init : null;
        }
        return null;
    }

    private static uint Be32(ReadOnlySpan<byte> b, int o) =>
        (uint)(b[o] << 24 | b[o + 1] << 16 | b[o + 2] << 8 | b[o + 3]);

    private static ulong Be64(ReadOnlySpan<byte> b, int o) =>
        ((ulong)Be32(b, o) << 32) | Be32(b, o + 4);

    private static bool IsBox(ReadOnlySpan<byte> b, int o, string name) =>
        b[o] == name[0] && b[o + 1] == name[1] && b[o + 2] == name[2] && b[o + 3] == name[3];

    public override bool CanRead => true;
    public override bool CanSeek => _inner.CanSeek;
    public override bool CanWrite => false;
    public override long Length => _inner.Length;
    public override long Position { get => _inner.Position; set => _inner.Position = value; }
    public override void Flush() { }

    public override int Read(byte[] buffer, int offset, int count)
    {
        long pos = _inner.Position;
        int n = _inner.Read(buffer, offset, count);
        if (n > 0 && pos < _patchedInit.Length)
        {
            int copy = (int)Math.Min(n, _patchedInit.Length - pos);
            Buffer.BlockCopy(_patchedInit, (int)pos, buffer, offset, copy);
        }
        return n;
    }

    public override long Seek(long offset, SeekOrigin origin) => _inner.Seek(offset, origin);
    public override void SetLength(long value) => throw new NotSupportedException();
    public override void Write(byte[] buffer, int offset, int count) => throw new NotSupportedException();

    protected override void Dispose(bool disposing)
    {
        if (disposing) _inner.Dispose();
        base.Dispose(disposing);
    }
}
