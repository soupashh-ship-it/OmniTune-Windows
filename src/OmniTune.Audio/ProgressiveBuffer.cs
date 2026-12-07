using System;
using System.Collections.Generic;
using System.IO;
using System.Net;
using System.Net.Http;
using System.Text.RegularExpressions;
using System.Threading;
using System.Threading.Tasks;
using Microsoft.Win32.SafeHandles;
using OmniTune.Core;

namespace OmniTune.Audio;

/// <summary>
/// Random-access progressive HTTP media buffer (1:1 ShadeTube ProgressiveBuffer).
/// Downloads ~1 MB byte ranges sequentially with a parallel 64 KB tail request (for MP4 mfra / WebM cues)
/// and immediately aborts/restarts the active HTTP request when a seek jumps ahead past 128 KB.
/// Streams above 1 MB are backed by a DeleteOnClose temporary file with thread-safe RandomAccess I/O.
/// </summary>
public sealed class ProgressiveBuffer : IDisposable
{
    public const int ChunkSize = 1 << 20;            // 1 MB per range request
    public const int TailSize = 64 * 1024;           // 64 KB parallel tail fetch
    public const int PieceSize = 64 * 1024;          // publish granularity
    public const long RestartDistance = 128 * 1024;  // seek ahead threshold to restart active request
    public const long MapThreshold = 1L << 20;       // temp-file backing above 1 MB
    private const int MaxRetries = 3;
    private static readonly int[] BackoffMs = [400, 1200, 3000];
    private static int _tempCounter;

    private readonly string _url;
    private readonly string _mimeType;
    private readonly Action<string>? _onCompleteTempFile;
    private readonly object _sync = new();
    private readonly List<(long Begin, long End)> _ranges = new();

    private CancellationTokenSource? _masterCts;
    private CancellationTokenSource? _mainAttemptCts;
    private Task? _runTask;

    private byte[]? _ram;
    private FileStream? _tempFs;
    private SafeFileHandle? _tempHandle;
    private long _allocated;
    private long _downloaded;
    private long _priority;
    private long _reqPos = -1;
    private long _reservedBegin = -1;
    private long _reservedEnd = -1;
    private bool _restart;
    private bool _cancelled;
    private bool _failed;
    private bool _expired;
    private bool _finished;
    private string _error = "";

    public long Length => Volatile.Read(ref _allocated);
    public long DownloadedBytes => Volatile.Read(ref _downloaded);
    public bool Failed => Volatile.Read(ref _failed);
    public bool Expired => Volatile.Read(ref _expired);
    public bool Finished => Volatile.Read(ref _finished);
    public bool Cancelled => Volatile.Read(ref _cancelled);
    public string ErrorMessage { get { lock (_sync) return _error; } }

    public float Fraction
    {
        get
        {
            long len = Length;
            if (len <= 0) return 0f;
            return Math.Clamp((float)((double)DownloadedBytes / len), 0f, 1f);
        }
    }

    public ProgressiveBuffer(string url, string mimeType = "", long knownLength = 0, Action<string>? onCompleteTempFile = null)
    {
        _url = url;
        _mimeType = mimeType;
        _onCompleteTempFile = onCompleteTempFile;
        if (knownLength > 0) Allocate(knownLength);
    }

    public void Start()
    {
        lock (_sync)
        {
            if (_runTask != null || _cancelled) return;
            _masterCts = new CancellationTokenSource();
            _runTask = Task.Run(() => RunHttpAsync(_masterCts.Token));
        }
    }

    public async Task<long> WaitForLengthAsync(CancellationToken ct = default)
    {
        using var reg = ct.Register(() => { lock (_sync) Monitor.PulseAll(_sync); });
        return await Task.Run(() =>
        {
            lock (_sync)
            {
                while (_allocated <= 0 && !_failed && !_cancelled && !ct.IsCancellationRequested)
                    Monitor.Wait(_sync, 100);
                if (ct.IsCancellationRequested || _cancelled) return -1L;
                return _allocated > 0 ? _allocated : -1L;
            }
        }, CancellationToken.None);
    }

    public Stream OpenView() => new ProgressiveStreamView(this);

    public int ReadAt(long offset, Span<byte> destination)
    {
        if (destination.IsEmpty) return 0;
        if (offset < 0) return 0;

        lock (_sync)
        {
            for (;;)
            {
                if (_cancelled) return 0;
                if (_allocated > 0 && offset >= _allocated) return 0;

                long targetEnd = _allocated > 0
                    ? Math.Min(_allocated, offset + destination.Length)
                    : offset + destination.Length;
                int count = (int)(targetEnd - offset);
                if (count <= 0) return 0;

                if (_allocated > 0 && AvailableLocked(offset, targetEnd))
                {
                    CopyFromStoreLocked(offset, destination[..count]);
                    return count;
                }

                if (_failed) return 0;

                if (_allocated > 0)
                {
                    long missing = FirstMissingLocked(offset);
                    if (missing >= 0 && missing < targetEnd)
                    {
                        _priority = missing;
                        if (_reqPos < 0 || missing < _reqPos || missing - _reqPos > RestartDistance)
                        {
                            if (_reqPos >= 0) _restart = true;
                            CancelMainAttemptLocked();
                            Monitor.PulseAll(_sync);
                        }
                    }
                }

                Monitor.Wait(_sync, 250);
            }
        }
    }

    public void Cancel()
    {
        CancellationTokenSource? master;
        CancellationTokenSource? attempt;
        lock (_sync)
        {
            if (_cancelled) return;
            _cancelled = true;
            master = _masterCts;
            attempt = _mainAttemptCts;
            Monitor.PulseAll(_sync);
        }
        try { attempt?.Cancel(); } catch { }
        try { master?.Cancel(); } catch { }
    }

    public void Dispose()
    {
        Cancel();
        try { _runTask?.Wait(1500); } catch { }
        lock (_sync)
        {
            _ram = null;
            _tempHandle = null;
            _tempFs?.Dispose();
            _tempFs = null;
            _mainAttemptCts?.Dispose();
            _masterCts?.Dispose();
        }
    }

    private void CancelMainAttemptLocked()
    {
        try { _mainAttemptCts?.Cancel(); } catch { }
    }

    private void CopyFromStoreLocked(long offset, Span<byte> dst)
    {
        if (_ram != null)
        {
            _ram.AsSpan((int)offset, dst.Length).CopyTo(dst);
            return;
        }
        if (_tempHandle != null)
        {
            int readTotal = 0;
            while (readTotal < dst.Length)
            {
                int n = RandomAccess.Read(_tempHandle, dst[readTotal..], offset + readTotal);
                if (n <= 0) break;
                readTotal += n;
            }
        }
    }

    private void WriteToStore(long offset, ReadOnlySpan<byte> data)
    {
        byte[]? ram;
        SafeFileHandle? handle;
        lock (_sync)
        {
            if (_cancelled) return;
            ram = _ram;
            handle = _tempHandle;
        }

        if (ram != null)
        {
            data.CopyTo(ram.AsSpan((int)offset, data.Length));
        }
        else if (handle != null)
        {
            RandomAccess.Write(handle, data, offset);
        }
    }

    private bool Allocate(long length)
    {
        if (length <= 0 || length > (1L << 32))
        {
            Fail($"Invalid content length {length}", expired: false);
            return false;
        }

        lock (_sync)
        {
            if (_allocated > 0) return true;

            if (length > MapThreshold)
            {
                try
                {
                    var tmpPath = Path.Combine(
                        Path.GetTempPath(),
                        $"OmniTune-stream-{Environment.ProcessId}-{Interlocked.Increment(ref _tempCounter)}.tmp");
                    var fs = new FileStream(
                        tmpPath,
                        FileMode.CreateNew,
                        FileAccess.ReadWrite,
                        FileShare.ReadWrite | FileShare.Delete,
                        bufferSize: 4096,
                        FileOptions.DeleteOnClose | FileOptions.RandomAccess);
                    fs.SetLength(length);
                    _tempFs = fs;
                    _tempHandle = fs.SafeFileHandle;
                    Volatile.Write(ref _allocated, length);
                    Monitor.PulseAll(_sync);
                    return true;
                }
                catch (Exception ex)
                {
                    AppLogger.Warn("ProgressiveBuffer", $"Temp mapping fallback to RAM: {ex.Message}");
                }
            }

            if (length > (1L << 30))
            {
                Fail($"Content too large for RAM ({length} bytes)", expired: false);
                return false;
            }

            _ram = new byte[(int)length];
            Volatile.Write(ref _allocated, length);
            Monitor.PulseAll(_sync);
            return true;
        }
    }

    private void Fail(string message, bool expired)
    {
        AppLogger.Warn("ProgressiveBuffer", $"Buffer failed: {message}");
        lock (_sync)
        {
            _error = message;
            Volatile.Write(ref _expired, expired);
            Volatile.Write(ref _failed, true);
            Monitor.PulseAll(_sync);
        }
    }

    private void AddRangeLocked(long begin, long end)
    {
        if (end <= begin) return;
        int idx = 0;
        while (idx < _ranges.Count && _ranges[idx].End < begin) idx++;

        int first = idx;
        while (idx < _ranges.Count && _ranges[idx].Begin <= end)
        {
            begin = Math.Min(begin, _ranges[idx].Begin);
            end = Math.Max(end, _ranges[idx].End);
            idx++;
        }

        if (idx > first) _ranges.RemoveRange(first, idx - first);
        _ranges.Insert(first, (begin, end));
    }

    private bool AvailableLocked(long begin, long end)
    {
        for (int i = 0; i < _ranges.Count; i++)
        {
            var r = _ranges[i];
            if (r.Begin > begin) return false;
            if (r.End >= end) return true;
        }
        return false;
    }

    private long FirstMissingLocked(long from)
    {
        long len = _allocated;
        for (;;)
        {
            if (from >= len) return -1;
            foreach (var r in _ranges)
            {
                if (r.End <= from) continue;
                if (r.Begin > from) break;
                from = r.End;
            }
            if (from >= len) return -1;
            if (_reservedBegin >= 0 && from >= _reservedBegin && from < _reservedEnd)
            {
                from = _reservedEnd;
                continue;
            }
            return from;
        }
    }

    private long NextRangeStartLocked(long pos)
    {
        long next = _allocated;
        foreach (var r in _ranges)
        {
            if (r.Begin > pos)
            {
                next = r.Begin;
                break;
            }
        }
        if (_reservedBegin > pos) next = Math.Min(next, _reservedBegin);
        return next;
    }

    private static long ParseContentLengthFromUrl(string url)
    {
        var m = Regex.Match(url, @"[?&]clen=(\d+)");
        return m.Success && long.TryParse(m.Groups[1].Value, out long v) && v > 0 ? v : -1;
    }

    private static string ResolveUserAgent(string url) =>
        url.Contains("c=IOS", StringComparison.OrdinalIgnoreCase)
            ? "com.google.ios.youtube/20.10.4 (iPhone16,2; U; CPU iOS 18_3_2 like Mac OS X;)"
            : url.Contains("c=ANDROID_VR", StringComparison.OrdinalIgnoreCase)
                ? "com.google.android.apps.youtube.vr.oculus/1.61.48 (Linux; U; Android 12L; eureka-user Build/SQ3A.220605.009.A1) gzip"
                : url.Contains("c=ANDROID", StringComparison.OrdinalIgnoreCase)
                    ? "com.google.android.youtube/21.26.364 (Linux; U; Android 11) gzip"
                    : "Mozilla/5.0 (Macintosh; Intel Mac OS X 15_7_3) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/26.0 Safari/605.1.15";

    private async Task RunHttpAsync(CancellationToken masterCt)
    {
        try
        {
            bool isGoogleVideo = _url.Contains("googlevideo.com", StringComparison.OrdinalIgnoreCase);
            string ua = ResolveUserAgent(_url);
            long known = Length > 0 ? Length : ParseContentLengthFromUrl(_url);
            if (known > 0 && !Allocate(known)) return;

            Task? sideTask = null;
            lock (_sync)
            {
                if (_allocated > 4 * TailSize)
                {
                    _reservedBegin = _allocated - TailSize;
                    _reservedEnd = _allocated;
                }
            }

            if (_reservedBegin >= 0)
            {
                long rBeg = _reservedBegin, rEnd = _reservedEnd;
                sideTask = Task.Run(async () =>
                {
                    try
                    {
                        for (int a = 0; a < 2 && !masterCt.IsCancellationRequested; a++)
                        {
                            var (res, _, _) = await FetchRangeAsync(_url, ua, isGoogleVideo, rBeg, rEnd, side: true, masterCt);
                            if (res != FetchResult.Retry) break;
                        }
                    }
                    finally
                    {
                        lock (_sync)
                        {
                            _reservedBegin = _reservedEnd = -1;
                            Monitor.PulseAll(_sync);
                        }
                    }
                }, masterCt);
            }

            int attempt = 0;
            bool complete = false;

            while (!masterCt.IsCancellationRequested && !Volatile.Read(ref _cancelled))
            {
                long start = 0, end = -1;
                bool waitForSide = false;
                CancellationTokenSource? attemptCts = null;

                lock (_sync)
                {
                    if (_allocated > 0)
                    {
                        start = FirstMissingLocked(_priority);
                        if (start < 0) start = FirstMissingLocked(0);
                        if (start < 0)
                        {
                            if (_reservedBegin < 0)
                            {
                                complete = true;
                                break;
                            }
                            waitForSide = true;
                        }
                        else
                        {
                            end = Math.Min(start + ChunkSize, NextRangeStartLocked(start));
                        }
                    }
                    _restart = false;
                    _reqPos = waitForSide ? -1 : start;
                    if (!waitForSide)
                    {
                        _mainAttemptCts?.Dispose();
                        attemptCts = CancellationTokenSource.CreateLinkedTokenSource(masterCt);
                        _mainAttemptCts = attemptCts;
                    }
                }

                if (waitForSide)
                {
                    lock (_sync) Monitor.Wait(_sync, 100);
                    continue;
                }

                var (result, got, error) = await FetchRangeAsync(_url, ua, isGoogleVideo, start, end, side: false, attemptCts!.Token);

                lock (_sync)
                {
                    _reqPos = -1;
                    _mainAttemptCts = null;
                }
                attemptCts.Dispose();

                switch (result)
                {
                    case FetchResult.Ok:
                    case FetchResult.Restart:
                        attempt = 0;
                        break;
                    case FetchResult.Cancelled:
                        return;
                    case FetchResult.Fatal:
                        Fail(error, Expired);
                        return;
                    case FetchResult.Retry:
                        if (got > 0) attempt = 0;
                        if (++attempt > MaxRetries)
                        {
                            Fail(error, expired: false);
                            return;
                        }
                        AppLogger.Warn("ProgressiveBuffer", $"Range {start}-{end} failed ({error}), retry {attempt}/{MaxRetries}");
                        try { await Task.Delay(BackoffMs[Math.Clamp(attempt - 1, 0, BackoffMs.Length - 1)], masterCt); }
                        catch (OperationCanceledException) { return; }
                        break;
                }
            }

            if (sideTask != null)
            {
                try { await sideTask; } catch { }
            }

            if (complete && _onCompleteTempFile != null && !masterCt.IsCancellationRequested && !Volatile.Read(ref _cancelled))
            {
                PublishCompletedToCallback();
            }
        }
        catch (OperationCanceledException) { }
        catch (Exception ex)
        {
            Fail(ex.Message, expired: false);
        }
        finally
        {
            Volatile.Write(ref _finished, true);
            lock (_sync) Monitor.PulseAll(_sync);
        }
    }

    private void PublishCompletedToCallback()
    {
        try
        {
            var ext = _mimeType.Contains("ogg", StringComparison.OrdinalIgnoreCase) ? ".ogg"
                : _mimeType.Contains("webm", StringComparison.OrdinalIgnoreCase) ? ".webm"
                : _mimeType.Contains("mpeg", StringComparison.OrdinalIgnoreCase) ? ".mp3"
                : ".m4a";
            var staging = Path.Combine(Path.GetTempPath(), $"OmniTune-cache-{Environment.ProcessId}-{Guid.NewGuid():N}{ext}");
            try
            {
                long len = Length;
                using (var dst = new FileStream(staging, FileMode.Create, FileAccess.Write, FileShare.None, 65536))
                {
                    lock (_sync)
                    {
                        if (_ram != null)
                        {
                            dst.Write(_ram, 0, (int)len);
                        }
                        else if (_tempHandle != null)
                        {
                            var buf = new byte[131072];
                            long off = 0;
                            while (off < len)
                            {
                                int want = (int)Math.Min(buf.Length, len - off);
                                int n = RandomAccess.Read(_tempHandle, buf.AsSpan(0, want), off);
                                if (n <= 0) break;
                                dst.Write(buf, 0, n);
                                off += n;
                            }
                        }
                    }
                }
                _onCompleteTempFile?.Invoke(staging);
            }
            finally
            {
                try { if (File.Exists(staging)) File.Delete(staging); } catch { }
            }
        }
        catch (Exception ex)
        {
            AppLogger.Warn("ProgressiveBuffer", $"Completed-stream cache write skipped: {ex.Message}");
        }
    }

    private enum FetchResult { Ok, Restart, Cancelled, Retry, Fatal }

    private async Task<(FetchResult Result, long Got, string Error)> FetchRangeAsync(
        string url, string ua, bool isGoogleVideo, long start, long end, bool side, CancellationToken ct)
    {
        long got = 0;
        bool probe = end < 0;
        bool useParam = isGoogleVideo && !probe;
        long reqEnd = probe ? start + ChunkSize - 1 : end - 1;

        string reqUrl = useParam ? WithRangeParam(url, start, reqEnd) : url;
        using var req = new HttpRequestMessage(HttpMethod.Get, reqUrl);
        req.Headers.TryAddWithoutValidation("User-Agent", ua);
        if (!useParam)
            req.Headers.TryAddWithoutValidation("Range", $"bytes={start}-{reqEnd}");

        HttpResponseMessage resp;
        try
        {
            resp = await HttpHelper.NeutralClient.SendAsync(req, HttpCompletionOption.ResponseHeadersRead, ct);
        }
        catch (OperationCanceledException)
        {
            if (Volatile.Read(ref _cancelled)) return (FetchResult.Cancelled, got, "");
            lock (_sync) { if (!side && _restart) return (FetchResult.Restart, got, ""); }
            return (FetchResult.Cancelled, got, "");
        }
        catch (Exception ex)
        {
            return (FetchResult.Retry, got, ex.Message);
        }

        using (resp)
        {
            int status = (int)resp.StatusCode;
            if (status is 403 or 404 or 410)
            {
                Volatile.Write(ref _expired, true);
                return (FetchResult.Fatal, got, $"HTTP {status} (stream URL expired)");
            }
            if (status is not 200 and not 206)
            {
                return (status == 416 ? FetchResult.Fatal : FetchResult.Retry, got, $"HTTP {status}");
            }

            bool wholeBody = status == 200 && !useParam;
            if (wholeBody && start > 0)
                return (FetchResult.Fatal, got, "Server does not support range requests");

            if (Length <= 0)
            {
                long total = -1;
                if (resp.Content.Headers.ContentRange?.Length is long crLen && crLen > 0)
                    total = crLen;
                else if (resp.Content.Headers.ContentLength is long cl && cl > 0)
                    total = cl;

                if (total <= 0)
                    return (FetchResult.Fatal, got, "Unknown content length");
                if (!Allocate(total))
                    return (FetchResult.Cancelled, got, ErrorMessage);
            }

            long limit = wholeBody ? Length : Math.Min(probe ? start + ChunkSize : end, Length);
            await using var net = await resp.Content.ReadAsStreamAsync(ct);
            var buf = new byte[PieceSize];
            long pos = start;

            while (true)
            {
                long stop;
                lock (_sync)
                {
                    if (_cancelled) return (FetchResult.Cancelled, got, "");
                    if (!side && _restart) return (FetchResult.Restart, got, "");
                    stop = Math.Min(limit, NextRangeStartLocked(pos));
                }
                if (pos >= stop) break;

                int want = (int)Math.Min(PieceSize, stop - pos);
                int n;
                try
                {
                    n = await net.ReadAsync(buf.AsMemory(0, want), ct);
                }
                catch (OperationCanceledException)
                {
                    if (Volatile.Read(ref _cancelled)) return (FetchResult.Cancelled, got, "");
                    lock (_sync) { if (!side && _restart) return (FetchResult.Restart, got, ""); }
                    return (FetchResult.Cancelled, got, "");
                }
                catch (Exception ex)
                {
                    return (FetchResult.Retry, got, ex.Message);
                }

                if (n <= 0)
                {
                    if (pos < stop) return (FetchResult.Retry, got, "Connection closed early");
                    break;
                }

                WriteToStore(pos, buf.AsSpan(0, n));
                lock (_sync)
                {
                    AddRangeLocked(pos, pos + n);
                    if (!side) _reqPos = pos + n;
                    Monitor.PulseAll(_sync);
                }
                pos += n;
                got += n;
                Interlocked.Add(ref _downloaded, n);
            }

            return (FetchResult.Ok, got, "");
        }
    }

    private static string WithRangeParam(string url, long first, long last)
    {
        var cleaned = Regex.Replace(url, @"([?&])range=[^&]*&?", "$1");
        if (cleaned.EndsWith('?') || cleaned.EndsWith('&')) cleaned = cleaned[..^1];
        string sep = cleaned.Contains('?') ? "&" : "?";
        return $"{cleaned}{sep}range={first}-{last}";
    }

    private sealed class ProgressiveStreamView(ProgressiveBuffer owner) : Stream
    {
        private long _pos;

        public override bool CanRead => true;
        public override bool CanSeek => true;
        public override bool CanWrite => false;
        public override long Length => owner.Length;
        public override long Position
        {
            get => _pos;
            set => _pos = Math.Max(0, value);
        }

        public override void Flush() { }

        public override int Read(byte[] buffer, int offset, int count)
        {
            if (count <= 0) return 0;
            int n = owner.ReadAt(_pos, buffer.AsSpan(offset, count));
            _pos += n;
            return n;
        }

        public override long Seek(long offset, SeekOrigin origin)
        {
            long next = origin switch
            {
                SeekOrigin.Begin => offset,
                SeekOrigin.Current => _pos + offset,
                SeekOrigin.End => owner.Length + offset,
                _ => _pos
            };
            _pos = Math.Max(0, next);
            return _pos;
        }

        public override void SetLength(long value) => throw new NotSupportedException();
        public override void Write(byte[] buffer, int offset, int count) => throw new NotSupportedException();
    }
}
