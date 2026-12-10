using System;
using System.Buffers;
using System.Collections.Generic;
using System.IO;
using System.Runtime.InteropServices;
using System.Runtime.Versioning;
using System.Threading;
using Microsoft.Win32;
using NAudio.MediaFoundation;
using OmniTune.Core;

namespace OmniTune.Audio.Video;

public sealed class VideoFrameData
{
    public int Width { get; init; }
    public int Height { get; init; }
    public long PtsUs { get; init; }
    public long DurUs { get; init; }
    public byte[] BgraPixels { get; init; } = [];
}

public enum VideoDecoderState
{
    Idle,
    Opening,
    Ready,
    EndOfStream,
    Expired,
    Error
}

/// <summary>
/// Native Windows Media Foundation H.264 / VP9 / AV1 video decoder (with optional DXVA2/D3D11 hardware decode
/// and automatic software RGB32 fallback), 6-slot preallocated BGRA ring pool, aperture cropping, and fast fMP4 sidx seeking.
/// </summary>
[SupportedOSPlatform("windows")]
public sealed class VideoDecoder : IDisposable
{
    public const int SlotCount = 6;
    private const long ForwardDecodeWindowUs = 2_000_000;
    private const uint MF_VERSION = 0x00020070;
    private const int MF_SOURCE_READER_FIRST_VIDEO_STREAM = unchecked((int)0xFFFFFFFC);
    private const int MF_E_END_OF_STREAM = unchecked((int)0xC00D3E5B);
    private const int MF_E_HW_MFT_FAILED_START_STREAMING = unchecked((int)0xC00D6D60);
    private const int MF_SOURCE_READERF_ENDOFSTREAM = 0x00000002;
    private const int MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED = 0x00000020;

    private static readonly Guid MFMediaType_Video = new("73646976-0000-0010-8000-00AA00389B71");
    private static readonly Guid MFVideoFormat_RGB32 = new("00000016-0000-0010-8000-00AA00389B71");
    private static readonly Guid MFVideoFormat_VP90 = new("30395056-0000-0010-8000-00AA00389B71");
    private static readonly Guid MFVideoFormat_AV1 = new("31305641-0000-0010-8000-00AA00389B71");
    private static readonly Guid MFT_CATEGORY_VIDEO_DECODER = new("d6c02d4b-6833-45b4-971a-05a4b04bab91");

    private static readonly Guid MF_MT_MAJOR_TYPE = new("48eba18e-f8c9-4687-bf11-0a74c9f96a8f");
    private static readonly Guid MF_MT_SUBTYPE = new("f7e34c9a-42e8-4714-b74b-cb29d72c35e5");
    private static readonly Guid MF_MT_FRAME_SIZE = new("1652c33d-d6b2-4012-b834-72030849a37d");
    private static readonly Guid MF_MT_DEFAULT_STRIDE = new("644b4e48-1e02-4516-b0eb-c01ca9d49ac6");
    private static readonly Guid MF_MT_MINIMUM_DISPLAY_APERTURE = new("66758743-7e5f-400d-980a-aa8596c85696");
    private static readonly Guid MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS = new("a634a91c-822b-41b9-a494-4de4643612b0");
    private static readonly Guid MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING = new("fb394f3d-ccf1-42ee-bbb3-f9b845d56e1d");
    private static readonly Guid MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING = new("0f9da5ec-fc5c-414b-a10d-770e0131e39f");
    private static readonly Guid MF_SOURCE_READER_D3D_MANAGER = new("ec822da2-e1e9-4b29-a0d8-563c719f5269");

    private sealed class Slot
    {
        public byte[] Buffer = [];
        public int Width;
        public int Height;
        public long PtsUs;
        public long DurUs;
        public bool Occupied;
    }

    private readonly Slot[] _slots = new Slot[SlotCount];
    private readonly Queue<int> _ready = new(SlotCount);
    private readonly Queue<int> _free = new(SlotCount);
    private readonly object _sync = new();

    private ProgressiveBuffer? _progressive;
    private Fmp4Index? _fmp4Index;
    private bool _ownsProgressive = true;
    private Thread? _thread;
    private volatile bool _stopRequested;
    private volatile bool _closed;

    // Pending seek / restart state guarded by _sync
    private bool _hasSeek;
    private long _pendingSeekUs;
    private long _lastPtsUs = -1;
    private long _ptsOffsetUs;
    private int _currentSegmentIdx = -1;

    private int _width;
    private int _height;
    private long _seekSerial;
    private long _completedSeekSerial;
    private VideoDecoderState _state = VideoDecoderState.Idle;
    private string _error = "";

    public VideoDecoderState State { get { lock (_sync) return _state; } }
    public int Width { get { lock (_sync) return _width; } }
    public int Height { get { lock (_sync) return _height; } }
    public string ErrorMessage { get { lock (_sync) return _error; } }
    public bool Expired => State == VideoDecoderState.Expired || (_progressive?.Expired == true);
    public long CompletedSeekSerial { get { lock (_sync) return _completedSeekSerial; } }

    public VideoDecoder()
    {
        for (int i = 0; i < SlotCount; i++)
        {
            _slots[i] = new Slot();
            _free.Enqueue(i);
        }
    }

    public static (bool HasVp9, bool HasAv1) DetectOptionalDecoders()
    {
        try
        {
            MFStartup(MF_VERSION, 0);
            bool hasWebmHandler = false;
            try
            {
                using var k = Registry.ClassesRoot.OpenSubKey(@"MediaFoundation\ByteStreamHandlers\video/webm");
                if (k != null && k.GetValueNames().Length > 0) hasWebmHandler = true;
                else
                {
                    using var kExt = Registry.ClassesRoot.OpenSubKey(@"MediaFoundation\ByteStreamHandlers\.webm");
                    if (kExt != null && kExt.GetValueNames().Length > 0) hasWebmHandler = true;
                }
            }
            catch { }

            bool vp9 = hasWebmHandler && HasVideoDecoderMft(MFVideoFormat_VP90);
            bool av1 = HasVideoDecoderMft(MFVideoFormat_AV1);
            return (vp9, av1);
        }
        catch
        {
            return (false, false);
        }
    }

    private static bool HasVideoDecoderMft(Guid subtype)
    {
        var inputType = new MftRegisterTypeInfo { GuidMajorType = MFMediaType_Video, GuidSubtype = subtype };
        int hr = MFTEnumEx(MFT_CATEGORY_VIDEO_DECODER, 0x00000037 /* SYNC|ASYNC|HARDWARE|LOCAL */, ref inputType, IntPtr.Zero, out IntPtr ppActivate, out uint count);
        if (hr < 0 || ppActivate == IntPtr.Zero) return false;
        try
        {
            for (int i = 0; i < count; i++)
            {
                var p = Marshal.ReadIntPtr(ppActivate, i * IntPtr.Size);
                if (p != IntPtr.Zero) Marshal.Release(p);
            }
            return count > 0;
        }
        finally
        {
            Marshal.FreeCoTaskMem(ppActivate);
        }
    }

    public void Open(ProgressiveBuffer buffer, long startUs = 0, bool ownsBuffer = true)
    {
        Close();
        lock (_sync)
        {
            _stopRequested = false;
            _closed = false;
            _progressive = buffer;
            _ownsProgressive = ownsBuffer;
            _state = VideoDecoderState.Opening;
            _hasSeek = startUs > 0;
            _pendingSeekUs = Math.Max(0, startUs);
            _lastPtsUs = -1;
            _ptsOffsetUs = 0;
            _currentSegmentIdx = -1;
            _ready.Clear();
            _free.Clear();
            for (int i = 0; i < SlotCount; i++)
            {
                _slots[i].Occupied = false;
                _free.Enqueue(i);
            }
        }
        _progressive.Start();

        _thread = new Thread(DecodeThreadMain)
        {
            IsBackground = true,
            Name = "OmniTune-VideoDecode"
        };
        _thread.SetApartmentState(ApartmentState.MTA);
        _thread.Start();
    }

    public long Seek(long targetUs)
    {
        lock (_sync)
        {
            if (_closed) return _seekSerial;
            _pendingSeekUs = Math.Max(0, targetUs);
            _hasSeek = true;
            long serial = ++_seekSerial;
            while (_ready.Count > 0)
            {
                int slotIdx = _ready.Dequeue();
                _slots[slotIdx].Occupied = false;
                _free.Enqueue(slotIdx);
            }
            if (_state == VideoDecoderState.EndOfStream)
                _state = VideoDecoderState.Ready;
            _progressive?.InterruptWaiters();
            Monitor.PulseAll(_sync);
            return serial;
        }
    }

    public void SkipUntil(long targetPtsUs)
    {
        lock (_sync)
        {
            while (_ready.Count > 1)
            {
                int first = _ready.Peek();
                if (_slots[first].PtsUs + Math.Max(0, _slots[first].DurUs) > targetPtsUs)
                    break;
                _ready.Dequeue();
                _slots[first].Occupied = false;
                _free.Enqueue(first);
            }
            Monitor.PulseAll(_sync);
        }
    }

    public int PeekQueue(List<(long PtsUs, long DurUs)> dst)
    {
        dst.Clear();
        lock (_sync)
        {
            foreach (int slotIdx in _ready)
            {
                var s = _slots[slotIdx];
                dst.Add((s.PtsUs, s.DurUs));
            }
            return dst.Count;
        }
    }

    public VideoFrameData? TakeFrame(int showQueueIndex, int consumeCount)
    {
        VideoFrameData? result = null;
        lock (_sync)
        {
            int idx = 0;
            if (showQueueIndex >= 0 && showQueueIndex < _ready.Count)
            {
                foreach (int slotIdx in _ready)
                {
                    if (idx == showQueueIndex)
                    {
                        var s = _slots[slotIdx];
                        int bytes = s.Width * s.Height * 4;
                        var copy = GC.AllocateUninitializedArray<byte>(bytes);
                        Buffer.BlockCopy(s.Buffer, 0, copy, 0, bytes);
                        result = new VideoFrameData
                        {
                            Width = s.Width,
                            Height = s.Height,
                            PtsUs = s.PtsUs,
                            DurUs = s.DurUs,
                            BgraPixels = copy
                        };
                        break;
                    }
                    idx++;
                }
            }

            int toDrop = Math.Min(consumeCount, _ready.Count);
            for (int i = 0; i < toDrop; i++)
            {
                int slotIdx = _ready.Dequeue();
                _slots[slotIdx].Occupied = false;
                _free.Enqueue(slotIdx);
            }
            if (toDrop > 0) Monitor.PulseAll(_sync);
        }
        return result;
    }

    private void DecodeThreadMain()
    {
        IMFSourceReader? reader = null;
        Stream? activeStream = null;
        ManagedMfByteStream? comByteStream = null;
        IntPtr d3dDevicePtr = IntPtr.Zero;
        IMFDXGIDeviceManager? dxgiMgr = null;
        bool useHardware = true;

        try
        {
            MFStartup(MF_VERSION, 0);
            var pb = _progressive;
            if (pb == null) { SetError("No stream buffer"); return; }

            pb.SetReadAhead(2 * 1024 * 1024);
            long totalLen = pb.WaitForLengthAsync().GetAwaiter().GetResult();
            if (_stopRequested || totalLen <= 0)
            {
                if (pb.Expired) SetExpired();
                else if (!_stopRequested) SetError(pb.ErrorMessage);
                return;
            }

            // Probe first up-to-64KB header to parse fMP4 moov/sidx & free edit-list
            int headLen = (int)Math.Min(65536, totalLen);
            var head = new byte[headLen];
            using (var probeView = pb.OpenView())
            {
                int readTotal = 0;
                while (readTotal < headLen)
                {
                    int n = probeView.Read(head, readTotal, headLen - readTotal);
                    if (n <= 0) break;
                    readTotal += n;
                }
                _fmp4Index = Fmp4Index.Parse(head.AsSpan(0, readTotal), totalLen);
            }

            TryInitDxgi(out d3dDevicePtr, out dxgiMgr);

            long initialSeekUs = 0;
            lock (_sync)
            {
                if (_hasSeek) initialSeekUs = _pendingSeekUs;
                _hasSeek = false;
            }

            bool OpenReaderAt(long targetUs, bool preferHw)
            {
                CloseReader();
                Stream? strm = null;
                if (_fmp4Index is { IsValid: true } idx)
                {
                    int segIdx = idx.SegmentAt(targetUs);
                    var seg = idx.Segments[segIdx];
                    _currentSegmentIdx = segIdx;
                    _ptsOffsetUs = seg.StartUs;
                    strm = new ByteStreamView(idx.InitHeader, pb.OpenView(), seg.Offset);
                }
                else
                {
                    _currentSegmentIdx = -1;
                    _ptsOffsetUs = 0;
                    var rawView = pb.OpenView();
                    var edtsFix = Fmp4EditFixStream.TryCreate(rawView);
                    if (edtsFix != null)
                    {
                        _ptsOffsetUs = -edtsFix.EditUs;
                        strm = edtsFix;
                    }
                    else strm = rawView;
                }

                activeStream = strm;
                comByteStream = new ManagedMfByteStream(strm, isRemotePartial: pb != null && !pb.Finished);
                if (!TryCreateSourceReader(comByteStream, preferHw ? dxgiMgr : null, out reader))
                {
                    CloseReader();
                    return false;
                }

                if (_fmp4Index is not { IsValid: true } && targetUs > 0)
                    SeekReaderDirect(reader!, targetUs);
                return true;
            }

            void CloseReader()
            {
                if (reader != null) { try { Marshal.ReleaseComObject(reader); } catch { } reader = null; }
                comByteStream = null;
                if (activeStream != null) { try { activeStream.Dispose(); } catch { } activeStream = null; }
            }

            if (!OpenReaderAt(initialSeekUs, useHardware))
            {
                useHardware = false;
                if (!OpenReaderAt(initialSeekUs, false))
                {
                    if (pb.Expired) SetExpired();
                    else SetError("Failed to initialize Media Foundation video reader");
                    return;
                }
            }

            ConfigureVideoOutput(reader!, out int outW, out int outH, out int stride, out int apX, out int apY, out int apW, out int apH);
            lock (_sync)
            {
                _width = apW;
                _height = apH;
                if (_state == VideoDecoderState.Opening) _state = VideoDecoderState.Ready;
                Monitor.PulseAll(_sync);
            }

            bool needAdjustSegmentPts = _fmp4Index is { IsValid: true };
            long skipDiscardUntilUs = initialSeekUs;

            while (!_stopRequested)
            {
                long pendingSeekTarget = -1;
                long activeSeekSerial = 0;
                lock (_sync)
                {
                    if (_hasSeek)
                    {
                        pendingSeekTarget = _pendingSeekUs;
                        activeSeekSerial = _seekSerial;
                        _hasSeek = false;
                    }
                }

                if (pendingSeekTarget >= 0)
                {
                    bool canForwardDecode = pendingSeekTarget >= _lastPtsUs &&
                        (pendingSeekTarget - _lastPtsUs < ForwardDecodeWindowUs ||
                         (_fmp4Index is { IsValid: true } fidx && fidx.SegmentAt(pendingSeekTarget) == _currentSegmentIdx));

                    if (!canForwardDecode)
                    {
                        if (_fmp4Index is { IsValid: true })
                        {
                            if (!OpenReaderAt(pendingSeekTarget, useHardware))
                            {
                                SetError("Video seek reopen failed");
                                break;
                            }
                            ConfigureVideoOutput(reader!, out outW, out outH, out stride, out apX, out apY, out apW, out apH);
                            needAdjustSegmentPts = true;
                        }
                        else
                        {
                            SeekReaderDirect(reader!, pendingSeekTarget);
                        }
                    }
                    skipDiscardUntilUs = pendingSeekTarget;
                    lock (_sync) { _completedSeekSerial = activeSeekSerial; }
                }

                // Wait for a free slot before decoding the next frame
                int slotIdx;
                lock (_sync)
                {
                    while (_free.Count == 0 && !_stopRequested && !_hasSeek)
                        Monitor.Wait(_sync, 25);
                    if (_stopRequested) break;
                    if (_hasSeek) continue;
                    slotIdx = _free.Peek();
                }

                int hr = reader!.ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, out _, out int flags, out long timestampHns, out IMFSample? sample);
                if (hr == MF_E_HW_MFT_FAILED_START_STREAMING && useHardware)
                {
                    useHardware = false;
                    long curPos = Math.Max(0, _lastPtsUs);
                    if (OpenReaderAt(curPos, false))
                    {
                        ConfigureVideoOutput(reader!, out outW, out outH, out stride, out apX, out apY, out apW, out apH);
                        continue;
                    }
                }

                if (hr < 0)
                {
                    if (pb.Expired) SetExpired();
                    else if (!_stopRequested) SetError($"Decode HRESULT 0x{hr:X8}");
                    break;
                }

                if ((flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) != 0)
                {
                    ConfigureVideoOutput(reader, out outW, out outH, out stride, out apX, out apY, out apW, out apH);
                    lock (_sync) { _width = apW; _height = apH; }
                }

                if ((flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0 || sample == null)
                {
                    if (sample != null) Marshal.ReleaseComObject(sample);
                    lock (_sync)
                    {
                        _state = VideoDecoderState.EndOfStream;
                        Monitor.PulseAll(_sync);
                        while (!_stopRequested && !_hasSeek)
                            Monitor.Wait(_sync, 50);
                    }
                    continue;
                }

                try
                {
                    long rawUs = timestampHns / 10;
                    if (needAdjustSegmentPts && _fmp4Index is { IsValid: true } idx2)
                    {
                        var seg = idx2.Segments[Math.Clamp(_currentSegmentIdx, 0, idx2.Segments.Count - 1)];
                        long rel = rawUs - idx2.EditUs;
                        _ptsOffsetUs = Math.Abs(rel - seg.StartUs) >= 1_000_000 ? seg.StartUs - rawUs : -idx2.EditUs;
                        needAdjustSegmentPts = false;
                    }

                    long ptsUs = Math.Max(0, rawUs + _ptsOffsetUs);
                    long durUs = 33_333;
                    try
                    {
                        sample.GetSampleDuration(out long durHns);
                        if (durHns > 0) durUs = durHns / 10;
                    }
                    catch { }

                    _lastPtsUs = ptsUs;
                    if (skipDiscardUntilUs > 0 && ptsUs + durUs <= skipDiscardUntilUs)
                        continue;
                    skipDiscardUntilUs = 0;

                    var slot = _slots[slotIdx];
                    CopySampleToSlot(sample, slot, outW, outH, stride, apX, apY, apW, apH);
                    slot.PtsUs = ptsUs;
                    slot.DurUs = durUs;
                    slot.Occupied = true;

                    lock (_sync)
                    {
                        if (_hasSeek || _stopRequested) continue;
                        if (_free.Count > 0 && _free.Peek() == slotIdx)
                            _free.Dequeue();
                        _ready.Enqueue(slotIdx);
                        if (_state != VideoDecoderState.Ready) _state = VideoDecoderState.Ready;
                        Monitor.PulseAll(_sync);
                    }
                }
                finally
                {
                    Marshal.ReleaseComObject(sample);
                }
            }

            CloseReader();
        }
        catch (Exception ex)
        {
            if (!_stopRequested)
            {
                AppLogger.Warn("VideoDecoder", $"Decode loop stopped: {ex.Message}");
                SetError(ex.Message);
            }
        }
        finally
        {
            if (dxgiMgr != null) try { Marshal.ReleaseComObject(dxgiMgr); } catch { }
            if (d3dDevicePtr != IntPtr.Zero) try { Marshal.Release(d3dDevicePtr); } catch { }
        }
    }

    private static void SeekReaderDirect(IMFSourceReader reader, long targetUs)
    {
        var pv = PropVariant.FromInt64(targetUs * 10);
        try
        {
            reader.SetCurrentPosition(Guid.Empty, ref pv);
        }
        catch { }
    }

    private static bool TryCreateSourceReader(ManagedMfByteStream byteStream, IMFDXGIDeviceManager? dxgiMgr, out IMFSourceReader? reader)
    {
        reader = null;
        if (MFCreateAttributes(out var attrs, 4) < 0 || attrs == null) return false;
        try
        {
            if (dxgiMgr != null)
            {
                attrs.SetUnknown(MF_SOURCE_READER_D3D_MANAGER, dxgiMgr);
                attrs.SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, 1);
                attrs.SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, 1);
            }
            else
            {
                attrs.SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, 1);
            }

            int hr = MFCreateSourceReaderFromByteStream(byteStream, attrs, out reader);
            if (hr < 0 || reader == null) return false;

            if (MFCreateMediaType(out var targetType) < 0) return false;
            try
            {
                targetType.SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
                targetType.SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
                hr = reader.SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, IntPtr.Zero, targetType);
                if (hr < 0) return false;
            }
            finally
            {
                Marshal.ReleaseComObject(targetType);
            }
            reader.SetStreamSelection(MF_SOURCE_READER_FIRST_VIDEO_STREAM, true);
            return true;
        }
        catch
        {
            if (reader != null) { Marshal.ReleaseComObject(reader); reader = null; }
            return false;
        }
        finally
        {
            Marshal.ReleaseComObject(attrs);
        }
    }

    private static void ConfigureVideoOutput(
        IMFSourceReader reader, out int w, out int h, out int defaultStride, out int apX, out int apY, out int apW, out int apH)
    {
        w = 640; h = 360; defaultStride = 640 * 4;
        apX = 0; apY = 0; apW = w; apH = h;
        if (reader.GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, out var mt) < 0 || mt == null) return;
        try
        {
            if (mt.GetUINT64(MF_MT_FRAME_SIZE, out ulong frameSize) >= 0)
            {
                w = (int)(frameSize >> 32);
                h = (int)(frameSize & 0xFFFFFFFF);
            }
            defaultStride = w * 4;
            if (mt.GetUINT32(MF_MT_DEFAULT_STRIDE, out uint uStride) >= 0)
                defaultStride = unchecked((int)uStride);

            apX = 0; apY = 0; apW = Math.Max(2, w); apH = Math.Max(2, h);
            var apBuf = new byte[16];
            if (mt.GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, apBuf, 16, out uint cb) >= 0 && cb >= 16)
            {
                int x = BitConverter.ToInt32(apBuf, 0);
                int y = BitConverter.ToInt32(apBuf, 4);
                int aw = BitConverter.ToInt32(apBuf, 8);
                int ah = BitConverter.ToInt32(apBuf, 12);
                if (aw > 0 && ah > 0 && x + aw <= w && y + ah <= h)
                {
                    apX = x; apY = y; apW = aw; apH = ah;
                }
            }
        }
        finally
        {
            Marshal.ReleaseComObject(mt);
        }
    }

    private static unsafe void CopySampleToSlot(
        IMFSample sample, Slot slot, int w, int h, int defaultStride, int apX, int apY, int apW, int apH)
    {
        int dstBytes = apW * apH * 4;
        if (slot.Buffer.Length < dstBytes)
            slot.Buffer = new byte[dstBytes];
        slot.Width = apW;
        slot.Height = apH;

        if (sample.ConvertToContiguousBuffer(out var buf) < 0 || buf == null) return;
        try
        {
            IntPtr scan0 = IntPtr.Zero;
            int pitch = defaultStride;
            bool locked2D = false;
            if (buf is IMF2DBuffer b2d)
            {
                try
                {
                    if (b2d.Lock2D(out scan0, out pitch) >= 0)
                        locked2D = true;
                }
                catch { locked2D = false; }
            }

            if (locked2D && scan0 != IntPtr.Zero)
            {
                try { CopyBgraRows((byte*)scan0, pitch, w, h, apX, apY, apW, apH, slot.Buffer); }
                finally { ((IMF2DBuffer)buf).Unlock2D(); }
            }
            else if (buf.Lock(out IntPtr ptr, out _, out int curLen) >= 0)
            {
                try
                {
                    int srcPitch = defaultStride;
                    byte* basePtr = (byte*)ptr;
                    if (srcPitch < 0)
                    {
                        srcPitch = -srcPitch;
                        basePtr += (h - 1) * srcPitch;
                        CopyBgraRowsBottomUp((byte*)ptr, srcPitch, h, apX, apY, apW, apH, slot.Buffer);
                    }
                    else
                    {
                        if (srcPitch == 0 && h > 0) srcPitch = curLen / h;
                        CopyBgraRows(basePtr, srcPitch, w, h, apX, apY, apW, apH, slot.Buffer);
                    }
                }
                finally { buf.Unlock(); }
            }
        }
        finally
        {
            Marshal.ReleaseComObject(buf);
        }
    }

    private static unsafe void CopyBgraRows(byte* scan0, int pitch, int w, int h, int apX, int apY, int apW, int apH, byte[] dst)
    {
        fixed (byte* dstPtr = dst)
        {
            int dstRowBytes = apW * 4;
            for (int y = 0; y < apH; y++)
            {
                byte* srcRow = scan0 + (long)(apY + y) * pitch + apX * 4L;
                uint* sPx = (uint*)srcRow;
                uint* dPx = (uint*)(dstPtr + (long)y * dstRowBytes);
                for (int x = 0; x < apW; x++)
                    dPx[x] = sPx[x] | 0xFF000000u;
            }
        }
    }

    private static unsafe void CopyBgraRowsBottomUp(byte* rawStart, int absPitch, int h, int apX, int apY, int apW, int apH, byte[] dst)
    {
        fixed (byte* dstPtr = dst)
        {
            int dstRowBytes = apW * 4;
            for (int y = 0; y < apH; y++)
            {
                int srcY = h - 1 - (apY + y);
                byte* srcRow = rawStart + (long)srcY * absPitch + apX * 4L;
                uint* sPx = (uint*)srcRow;
                uint* dPx = (uint*)(dstPtr + (long)y * dstRowBytes);
                for (int x = 0; x < apW; x++)
                    dPx[x] = sPx[x] | 0xFF000000u;
            }
        }
    }

    private static void TryInitDxgi(out IntPtr d3dDevicePtr, out IMFDXGIDeviceManager? mgr)
    {
        d3dDevicePtr = IntPtr.Zero;
        mgr = null;
        try
        {
            const uint D3D11_CREATE_DEVICE_VIDEO_SUPPORT = 0x0800;
            const uint D3D11_CREATE_DEVICE_BGRA_SUPPORT = 0x0020;
            int[] fl = [0xB100, 0xB000, 0xA100]; // 11.1, 11.0, 10.1
            int hr = D3D11CreateDevice(
                IntPtr.Zero, 1 /* HARDWARE */, IntPtr.Zero,
                D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                fl, fl.Length, 7 /* D3D11_SDK_VERSION */,
                out d3dDevicePtr, out _, out IntPtr ctxPtr);
            if (ctxPtr != IntPtr.Zero) Marshal.Release(ctxPtr);
            if (hr < 0 || d3dDevicePtr == IntPtr.Zero) return;

            var mtIid = typeof(ID3D10Multithread).GUID;
            if (Marshal.QueryInterface(d3dDevicePtr, in mtIid, out IntPtr mtPtr) == 0 && mtPtr != IntPtr.Zero)
            {
                try
                {
                    var mt = (ID3D10Multithread)Marshal.GetObjectForIUnknown(mtPtr);
                    mt.SetMultithreadProtected(true);
                }
                finally { Marshal.Release(mtPtr); }
            }

            if (MFCreateDXGIDeviceManager(out uint resetToken, out mgr) >= 0 && mgr != null)
            {
                if (mgr.ResetDevice(d3dDevicePtr, resetToken) < 0)
                {
                    Marshal.ReleaseComObject(mgr);
                    mgr = null;
                }
            }
        }
        catch
        {
            if (mgr != null) { try { Marshal.ReleaseComObject(mgr); } catch { } mgr = null; }
            if (d3dDevicePtr != IntPtr.Zero) { try { Marshal.Release(d3dDevicePtr); } catch { } d3dDevicePtr = IntPtr.Zero; }
        }
    }

    private void SetError(string msg)
    {
        lock (_sync)
        {
            _error = msg;
            _state = VideoDecoderState.Error;
            Monitor.PulseAll(_sync);
        }
    }

    private void SetExpired()
    {
        lock (_sync)
        {
            _error = "Stream expired";
            _state = VideoDecoderState.Expired;
            Monitor.PulseAll(_sync);
        }
    }

    public void Close()
    {
        Thread? t;
        lock (_sync)
        {
            _stopRequested = true;
            _closed = true;
            t = _thread;
            _thread = null;
            _progressive?.InterruptWaiters();
            Monitor.PulseAll(_sync);
        }
        if (t != null && t.IsAlive && Thread.CurrentThread != t)
            t.Join(1200);
        if (_ownsProgressive) _progressive?.Dispose();
        _progressive = null;
        _fmp4Index = null;
    }

    public void Dispose() => Close();

    // ---- Media Foundation & DXGI COM Interop ----

    [StructLayout(LayoutKind.Sequential)]
    private struct MftRegisterTypeInfo
    {
        public Guid GuidMajorType;
        public Guid GuidSubtype;
    }

    [StructLayout(LayoutKind.Explicit, Size = 24)]
    private struct PropVariant
    {
        [FieldOffset(0)] public ushort vt;
        [FieldOffset(8)] public long hVal;
        public static PropVariant FromInt64(long v) => new() { vt = 20 /* VT_I8 */, hVal = v };
    }

    [DllImport("mfplat.dll")] private static extern int MFStartup(uint version, uint dwFlags);
    [DllImport("mfplat.dll")] private static extern int MFCreateAttributes(out IMFAttributes ppMFAttributes, uint cInitialSize);
    [DllImport("mfplat.dll")] private static extern int MFCreateMediaType(out IMFMediaType ppMFType);
    [DllImport("mfplat.dll")] private static extern int MFCreateDXGIDeviceManager(out uint resetToken, out IMFDXGIDeviceManager ppDeviceManager);
    [DllImport("mfplat.dll")] private static extern int MFTEnumEx(Guid guidCategory, uint flags, ref MftRegisterTypeInfo pInputType, IntPtr pOutputType, out IntPtr pppMFTActivate, out uint pcMFTActivate);
    [DllImport("mfplat.dll")] private static extern int MFCreateAsyncResult([MarshalAs(UnmanagedType.IUnknown)] object? punkObject, IMFAsyncCallback? pCallback, [MarshalAs(UnmanagedType.IUnknown)] object? punkState, out IMFAsyncResult ppAsyncResult);
    [DllImport("mfplat.dll")] private static extern int MFInvokeCallback(IMFAsyncResult pAsyncResult);
    [DllImport("mfreadwrite.dll")] private static extern int MFCreateSourceReaderFromByteStream(IMFByteStream pByteStream, IMFAttributes pAttributes, out IMFSourceReader ppSourceReader);
    [DllImport("d3d11.dll")] private static extern int D3D11CreateDevice(IntPtr pAdapter, int driverType, IntPtr software, uint flags, [In] int[] pFeatureLevels, int featureLevels, uint sdkVersion, out IntPtr ppDevice, out int pFeatureLevel, out IntPtr ppImmediateContext);

    [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("9B7E4E00-342C-4106-A19F-4F2704F689F0")]
    private interface ID3D10Multithread
    {
        void Enter();
        void Leave();
        [PreserveSig] bool SetMultithreadProtected([MarshalAs(UnmanagedType.Bool)] bool bMTProtect);
        [PreserveSig] bool GetMultithreadProtected();
    }

    [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("eb533d5d-2db6-40f8-97a9-494692014f07")]
    private interface IMFDXGIDeviceManager
    {
        [PreserveSig] int CloseDeviceHandle(IntPtr hDevice);
        [PreserveSig] int GetVideoService(IntPtr hDevice, in Guid riid, out IntPtr ppService);
        [PreserveSig] int LockDevice(IntPtr hDevice, in Guid riid, out IntPtr ppUnkDevice, [MarshalAs(UnmanagedType.Bool)] bool fBlock);
        [PreserveSig] int OpenDeviceHandle(out IntPtr phDevice);
        [PreserveSig] int ResetDevice(IntPtr pUnkDevice, uint resetToken);
        [PreserveSig] int TestDevice(IntPtr hDevice);
        [PreserveSig] int UnlockDevice(IntPtr hDevice, [MarshalAs(UnmanagedType.Bool)] bool fSaveState);
    }

    [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("2cd2d921-c447-44a7-a13c-4adabfc247e3")]
    private interface IMFAttributes
    {
        [PreserveSig] int GetItem(in Guid guidKey, IntPtr pValue);
        [PreserveSig] int GetItemType(in Guid guidKey, out int pType);
        [PreserveSig] int CompareItem(in Guid guidKey, IntPtr Value, out bool pbResult);
        [PreserveSig] int Compare(IMFAttributes pTheirs, int MatchType, out bool pbResult);
        [PreserveSig] int GetUINT32(in Guid guidKey, out uint punValue);
        [PreserveSig] int GetUINT64(in Guid guidKey, out ulong punValue);
        [PreserveSig] int GetDouble(in Guid guidKey, out double pfValue);
        [PreserveSig] int GetGUID(in Guid guidKey, out Guid pguidValue);
        [PreserveSig] int GetStringLength(in Guid guidKey, out uint pcchLength);
        [PreserveSig] int GetString(in Guid guidKey, IntPtr pwszValue, uint cchBufSize, out uint pcchLength);
        [PreserveSig] int GetAllocatedString(in Guid guidKey, out IntPtr ppwszValue, out uint pcchLength);
        [PreserveSig] int GetBlobSize(in Guid guidKey, out uint pcbBlobSize);
        [PreserveSig] int GetBlob(in Guid guidKey, [Out, MarshalAs(UnmanagedType.LPArray)] byte[] pBuf, uint cbBufSize, out uint pcbBlobSize);
        [PreserveSig] int GetAllocatedBlob(in Guid guidKey, out IntPtr ppBuf, out uint pcbSize);
        [PreserveSig] int GetUnknown(in Guid guidKey, in Guid riid, out IntPtr ppv);
        [PreserveSig] int SetItem(in Guid guidKey, IntPtr Value);
        [PreserveSig] int DeleteItem(in Guid guidKey);
        [PreserveSig] int DeleteAllItems();
        [PreserveSig] int SetUINT32(in Guid guidKey, uint unValue);
        [PreserveSig] int SetUINT64(in Guid guidKey, ulong unValue);
        [PreserveSig] int SetDouble(in Guid guidKey, double fValue);
        [PreserveSig] int SetGUID(in Guid guidKey, in Guid guidValue);
        [PreserveSig] int SetString(in Guid guidKey, [MarshalAs(UnmanagedType.LPWStr)] string wszValue);
        [PreserveSig] int SetBlob(in Guid guidKey, [In] byte[] pBuf, uint cbBufSize);
        [PreserveSig] int SetUnknown(in Guid guidKey, [MarshalAs(UnmanagedType.IUnknown)] object pUnknown);
        [PreserveSig] int LockStore();
        [PreserveSig] int UnlockStore();
        [PreserveSig] int GetCount(out uint pcItems);
        [PreserveSig] int GetItemByIndex(uint unIndex, out Guid pguidKey, IntPtr pValue);
        [PreserveSig] int CopyAllItems(IMFAttributes pDest);
    }

    [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("44ae0fa8-ea31-4109-8d2e-4cae4997c555")]
    private interface IMFMediaType : IMFAttributes
    {
        // Inherited IMFAttributes methods then IMFMediaType methods
        [PreserveSig] new int GetItem(in Guid guidKey, IntPtr pValue);
        [PreserveSig] new int GetItemType(in Guid guidKey, out int pType);
        [PreserveSig] new int CompareItem(in Guid guidKey, IntPtr Value, out bool pbResult);
        [PreserveSig] new int Compare(IMFAttributes pTheirs, int MatchType, out bool pbResult);
        [PreserveSig] new int GetUINT32(in Guid guidKey, out uint punValue);
        [PreserveSig] new int GetUINT64(in Guid guidKey, out ulong punValue);
        [PreserveSig] new int GetDouble(in Guid guidKey, out double pfValue);
        [PreserveSig] new int GetGUID(in Guid guidKey, out Guid pguidValue);
        [PreserveSig] new int GetStringLength(in Guid guidKey, out uint pcchLength);
        [PreserveSig] new int GetString(in Guid guidKey, IntPtr pwszValue, uint cchBufSize, out uint pcchLength);
        [PreserveSig] new int GetAllocatedString(in Guid guidKey, out IntPtr ppwszValue, out uint pcchLength);
        [PreserveSig] new int GetBlobSize(in Guid guidKey, out uint pcbBlobSize);
        [PreserveSig] new int GetBlob(in Guid guidKey, [Out, MarshalAs(UnmanagedType.LPArray)] byte[] pBuf, uint cbBufSize, out uint pcbBlobSize);
        [PreserveSig] new int GetAllocatedBlob(in Guid guidKey, out IntPtr ppBuf, out uint pcbSize);
        [PreserveSig] new int GetUnknown(in Guid guidKey, in Guid riid, out IntPtr ppv);
        [PreserveSig] new int SetItem(in Guid guidKey, IntPtr Value);
        [PreserveSig] new int DeleteItem(in Guid guidKey);
        [PreserveSig] new int DeleteAllItems();
        [PreserveSig] new int SetUINT32(in Guid guidKey, uint unValue);
        [PreserveSig] new int SetUINT64(in Guid guidKey, ulong unValue);
        [PreserveSig] new int SetDouble(in Guid guidKey, double fValue);
        [PreserveSig] new int SetGUID(in Guid guidKey, in Guid guidValue);
        [PreserveSig] new int SetString(in Guid guidKey, [MarshalAs(UnmanagedType.LPWStr)] string wszValue);
        [PreserveSig] new int SetBlob(in Guid guidKey, [In] byte[] pBuf, uint cbBufSize);
        [PreserveSig] new int SetUnknown(in Guid guidKey, [MarshalAs(UnmanagedType.IUnknown)] object pUnknown);
        [PreserveSig] new int LockStore();
        [PreserveSig] new int UnlockStore();
        [PreserveSig] new int GetCount(out uint pcItems);
        [PreserveSig] new int GetItemByIndex(uint unIndex, out Guid pguidKey, IntPtr pValue);
        [PreserveSig] new int CopyAllItems(IMFAttributes pDest);
        [PreserveSig] int GetMajorType(out Guid pguidMajorType);
        [PreserveSig] int IsCompressedFormat([MarshalAs(UnmanagedType.Bool)] out bool pfCompressed);
        [PreserveSig] int IsEqual(IMFMediaType pIMediaType, out uint pdwFlags);
        [PreserveSig] int GetRepresentation(in Guid guidRepresentation, out IntPtr ppvRepresentation);
        [PreserveSig] int FreeRepresentation(in Guid guidRepresentation, IntPtr pvRepresentation);
    }

    [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("70ae66f2-c809-4e4f-8915-bdcb406b7993")]
    private interface IMFSourceReader
    {
        [PreserveSig] int GetStreamSelection(int dwStreamIndex, [MarshalAs(UnmanagedType.Bool)] out bool pfSelected);
        [PreserveSig] int SetStreamSelection(int dwStreamIndex, [MarshalAs(UnmanagedType.Bool)] bool fSelected);
        [PreserveSig] int GetNativeMediaType(int dwStreamIndex, uint dwMediaTypeIndex, out IMFMediaType ppMediaType);
        [PreserveSig] int GetCurrentMediaType(int dwStreamIndex, out IMFMediaType ppMediaType);
        [PreserveSig] int SetCurrentMediaType(int dwStreamIndex, IntPtr pdwReserved, IMFMediaType pMediaType);
        [PreserveSig] int SetCurrentPosition(in Guid guidTimeFormat, ref PropVariant varPosition);
        [PreserveSig] int ReadSample(int dwStreamIndex, uint dwControlFlags, out int pdwActualStreamIndex, out int pdwStreamFlags, out long pllTimestamp, out IMFSample ppSample);
        [PreserveSig] int Flush(int dwStreamIndex);
        [PreserveSig] int GetServiceForStream(int dwStreamIndex, in Guid guidService, in Guid riid, out IntPtr ppvObject);
        [PreserveSig] int GetPresentationAttribute(int dwStreamIndex, in Guid guidAttribute, IntPtr pvarAttribute);
    }

    [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("c40a00f2-b93a-4d80-ae8c-5a1c634f58e4")]
    private interface IMFSample : IMFAttributes
    {
        [PreserveSig] new int GetItem(in Guid guidKey, IntPtr pValue);
        [PreserveSig] new int GetItemType(in Guid guidKey, out int pType);
        [PreserveSig] new int CompareItem(in Guid guidKey, IntPtr Value, out bool pbResult);
        [PreserveSig] new int Compare(IMFAttributes pTheirs, int MatchType, out bool pbResult);
        [PreserveSig] new int GetUINT32(in Guid guidKey, out uint punValue);
        [PreserveSig] new int GetUINT64(in Guid guidKey, out ulong punValue);
        [PreserveSig] new int GetDouble(in Guid guidKey, out double pfValue);
        [PreserveSig] new int GetGUID(in Guid guidKey, out Guid pguidValue);
        [PreserveSig] new int GetStringLength(in Guid guidKey, out uint pcchLength);
        [PreserveSig] new int GetString(in Guid guidKey, IntPtr pwszValue, uint cchBufSize, out uint pcchLength);
        [PreserveSig] new int GetAllocatedString(in Guid guidKey, out IntPtr ppwszValue, out uint pcchLength);
        [PreserveSig] new int GetBlobSize(in Guid guidKey, out uint pcbBlobSize);
        [PreserveSig] new int GetBlob(in Guid guidKey, [Out, MarshalAs(UnmanagedType.LPArray)] byte[] pBuf, uint cbBufSize, out uint pcbBlobSize);
        [PreserveSig] new int GetAllocatedBlob(in Guid guidKey, out IntPtr ppBuf, out uint pcbSize);
        [PreserveSig] new int GetUnknown(in Guid guidKey, in Guid riid, out IntPtr ppv);
        [PreserveSig] new int SetItem(in Guid guidKey, IntPtr Value);
        [PreserveSig] new int DeleteItem(in Guid guidKey);
        [PreserveSig] new int DeleteAllItems();
        [PreserveSig] new int SetUINT32(in Guid guidKey, uint unValue);
        [PreserveSig] new int SetUINT64(in Guid guidKey, ulong unValue);
        [PreserveSig] new int SetDouble(in Guid guidKey, double fValue);
        [PreserveSig] new int SetGUID(in Guid guidKey, in Guid guidValue);
        [PreserveSig] new int SetString(in Guid guidKey, [MarshalAs(UnmanagedType.LPWStr)] string wszValue);
        [PreserveSig] new int SetBlob(in Guid guidKey, [In] byte[] pBuf, uint cbBufSize);
        [PreserveSig] new int SetUnknown(in Guid guidKey, [MarshalAs(UnmanagedType.IUnknown)] object pUnknown);
        [PreserveSig] new int LockStore();
        [PreserveSig] new int UnlockStore();
        [PreserveSig] new int GetCount(out uint pcItems);
        [PreserveSig] new int GetItemByIndex(uint unIndex, out Guid pguidKey, IntPtr pValue);
        [PreserveSig] new int CopyAllItems(IMFAttributes pDest);
        [PreserveSig] int GetSampleFlags(out uint pdwSampleFlags);
        [PreserveSig] int SetSampleFlags(uint dwSampleFlags);
        [PreserveSig] int GetSampleTime(out long phnsSampleTime);
        [PreserveSig] int SetSampleTime(long hnsSampleTime);
        [PreserveSig] int GetSampleDuration(out long phnsSampleDuration);
        [PreserveSig] int SetSampleDuration(long hnsSampleDuration);
        [PreserveSig] int GetBufferCount(out uint pdwBufferCount);
        [PreserveSig] int GetBufferByIndex(uint dwIndex, out IMFMediaBuffer ppBuffer);
        [PreserveSig] int ConvertToContiguousBuffer(out IMFMediaBuffer ppBuffer);
        [PreserveSig] int AddBuffer(IMFMediaBuffer pBuffer);
        [PreserveSig] int RemoveBufferByIndex(uint dwIndex);
        [PreserveSig] int RemoveAllBuffers();
        [PreserveSig] int GetTotalLength(out uint pcbTotalLength);
        [PreserveSig] int CopyToBuffer(IMFMediaBuffer pBuffer);
    }

    [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("045FA593-8799-42b8-BC8D-8968C6453507")]
    private interface IMFMediaBuffer
    {
        [PreserveSig] int Lock(out IntPtr ppbBuffer, out int pcbMaxLength, out int pcbCurrentLength);
        [PreserveSig] int Unlock();
        [PreserveSig] int GetCurrentLength(out int pcbCurrentLength);
        [PreserveSig] int SetCurrentLength(int cbCurrentLength);
        [PreserveSig] int GetMaxLength(out int pcbMaxLength);
    }

    [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("7DC9D5F9-9ED9-44ec-9BBF-0600BB589FBB")]
    private interface IMF2DBuffer
    {
        [PreserveSig] int Lock2D(out IntPtr pbScanline0, out int plPitch);
        [PreserveSig] int Unlock2D();
        [PreserveSig] int GetScanline0AndPitch(out IntPtr pbScanline0, out int plPitch);
        [PreserveSig] int IsContiguousFormat([MarshalAs(UnmanagedType.Bool)] out bool pfIsContiguous);
        [PreserveSig] int GetContiguousLength(out uint pcbLength);
        [PreserveSig] int ContiguousCopyTo(IntPtr pbDestBuffer, uint cbDestBuffer);
        [PreserveSig] int ContiguousCopyFrom(IntPtr pbSrcBuffer, uint cbSrcBuffer);
    }

    [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("ac6b7889-0740-4d51-8619-905994a55cc6")]
    private interface IMFAsyncResult
    {
        [PreserveSig] int GetState(out IntPtr ppunkState);
        [PreserveSig] int GetStatus();
        [PreserveSig] int SetStatus(int hrStatus);
        [PreserveSig] int GetObject(out IntPtr ppObject);
        [PreserveSig] IntPtr GetStateNoAddRef();
    }

    [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("a27003cf-2354-4f2a-8d6a-ab7cff15437e")]
    private interface IMFAsyncCallback
    {
        [PreserveSig] int GetParameters(out uint pdwFlags, out uint pdwQueue);
        [PreserveSig] int Invoke(IMFAsyncResult pAsyncResult);
    }

    [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("ad4c1b00-4bf7-422f-9175-756693d9130d")]
    private interface IMFByteStream
    {
        [PreserveSig] int GetCapabilities(out uint pdwCapabilities);
        [PreserveSig] int GetLength(out ulong pqwLength);
        [PreserveSig] int SetLength(ulong qwLength);
        [PreserveSig] int GetCurrentPosition(out ulong pqwPosition);
        [PreserveSig] int SetCurrentPosition(ulong qwPosition);
        [PreserveSig] int IsEndOfStream([MarshalAs(UnmanagedType.Bool)] out bool pfEndOfStream);
        [PreserveSig] int Read(IntPtr pb, uint cb, out uint pcbRead);
        [PreserveSig] int BeginRead(IntPtr pb, uint cb, IMFAsyncCallback pCallback, [MarshalAs(UnmanagedType.IUnknown)] object? punkState);
        [PreserveSig] int EndRead(IMFAsyncResult pResult, out uint pcbRead);
        [PreserveSig] int Write(IntPtr pb, uint cb, out uint pcbWritten);
        [PreserveSig] int BeginWrite(IntPtr pb, uint cb, IMFAsyncCallback pCallback, [MarshalAs(UnmanagedType.IUnknown)] object? punkState);
        [PreserveSig] int EndWrite(IMFAsyncResult pResult, out uint pcbWritten);
        [PreserveSig] int Seek(int SeekOrigin, long llSeekOffset, uint dwSeekFlags, out ulong pqwCurrentPosition);
        [PreserveSig] int Flush();
        [PreserveSig] int Close();
    }

    [ClassInterface(ClassInterfaceType.None)]
    private sealed class ManagedMfByteStream(Stream stream, bool isRemotePartial = false) : IMFByteStream
    {
        private readonly object _ioLock = new();
        private volatile bool _closed;
        private sealed class PendingReadOp(uint bytesRead)
        {
            public readonly uint BytesRead = bytesRead;
        }

        public int GetCapabilities(out uint pdwCapabilities)
        {
            pdwCapabilities = 0x01 /* READABLE */
                | (stream.CanSeek ? 0x04u /* SEEKABLE */ : 0u)
                | (isRemotePartial ? 0x10u /* MFBYTESTREAM_IS_REMOTE */ | 0x400u /* MFBYTESTREAM_IS_PARTIALLY_DOWNLOADED */ : 0u);
            return 0;
        }

        public int GetLength(out ulong pqwLength)
        {
            lock (_ioLock) pqwLength = (ulong)Math.Max(0, stream.Length);
            return 0;
        }

        public int SetLength(ulong qwLength) => unchecked((int)0x80004001); // E_NOTIMPL

        public int GetCurrentPosition(out ulong pqwPosition)
        {
            lock (_ioLock) pqwPosition = (ulong)Math.Max(0, stream.Position);
            return 0;
        }

        public int SetCurrentPosition(ulong qwPosition)
        {
            lock (_ioLock) stream.Position = (long)qwPosition;
            return 0;
        }

        public int IsEndOfStream(out bool pfEndOfStream)
        {
            lock (_ioLock) pfEndOfStream = stream.Position >= stream.Length;
            return 0;
        }

        public int Read(IntPtr pb, uint cb, out uint pcbRead)
        {
            pcbRead = 0;
            if (cb == 0 || pb == IntPtr.Zero) return 0;
            int count = (int)Math.Min(cb, int.MaxValue);
            var tmp = ArrayPool<byte>.Shared.Rent(count);
            try
            {
                int n;
                lock (_ioLock) n = stream.Read(tmp, 0, count);
                if (n > 0) Marshal.Copy(tmp, 0, pb, n);
                pcbRead = (uint)Math.Max(0, n);
                return 0;
            }
            catch { return unchecked((int)0x80004005); }
            finally { ArrayPool<byte>.Shared.Return(tmp); }
        }

        public int BeginRead(IntPtr pb, uint cb, IMFAsyncCallback pCallback, object? punkState)
        {
            if (_closed) return unchecked((int)0xC00D36B4); // MF_E_SHUTDOWN
            ThreadPool.QueueUserWorkItem(_ => DoInvoke(pb, cb, pCallback, punkState));
            return 0;
        }

        private void DoInvoke(IntPtr pb, uint cb, IMFAsyncCallback pCallback, object? punkState)
        {
            uint got = 0;
            int hr = _closed ? unchecked((int)0xC00D36B4) : Read(pb, cb, out got);
            if (MFCreateAsyncResult(new PendingReadOp(got), pCallback, punkState, out var asyncResult) < 0)
                return;
            try
            {
                asyncResult.SetStatus(hr);
                MFInvokeCallback(asyncResult);
            }
            catch { }
            finally
            {
                try { Marshal.ReleaseComObject(asyncResult); } catch { }
            }
        }

        public int EndRead(IMFAsyncResult pResult, out uint pcbRead)
        {
            pcbRead = 0;
            if (pResult == null) return unchecked((int)0x80070057);
            int hr = pResult.GetStatus();
            if (pResult.GetObject(out IntPtr unk) >= 0 && unk != IntPtr.Zero)
            {
                try
                {
                    if (Marshal.GetObjectForIUnknown(unk) is PendingReadOp op)
                        pcbRead = op.BytesRead;
                }
                finally { Marshal.Release(unk); }
            }
            return hr;
        }

        public int Write(IntPtr pb, uint cb, out uint pcbWritten) { pcbWritten = 0; return unchecked((int)0x80004001); }
        public int BeginWrite(IntPtr pb, uint cb, IMFAsyncCallback pCallback, object? punkState) => unchecked((int)0x80004001);
        public int EndWrite(IMFAsyncResult pResult, out uint pcbWritten) { pcbWritten = 0; return unchecked((int)0x80004001); }

        public int Seek(int seekOrigin, long llSeekOffset, uint dwSeekFlags, out ulong pqwCurrentPosition)
        {
            lock (_ioLock)
            {
                var origin = seekOrigin == 1 ? SeekOrigin.Current : SeekOrigin.Begin;
                pqwCurrentPosition = (ulong)Math.Max(0, stream.Seek(llSeekOffset, origin));
            }
            return 0;
        }

        public int Flush() => 0;
        public int Close() { _closed = true; try { stream.Dispose(); } catch { } return 0; }
    }
}
