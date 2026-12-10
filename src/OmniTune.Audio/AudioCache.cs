using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Security.Cryptography;
using OmniTune.Core;
using OmniTune.Core.Storage;

namespace OmniTune.Audio;

public sealed class AudioCacheEntry
{
    public string VideoId { get; set; } = "";
    public int Itag { get; set; }
    public string FileName { get; set; } = "";
    public string QualityProfile { get; set; } = ""; // wh | wl | mh | ml
    public long Bytes { get; set; }
    public long DurationMs { get; set; }
    public float? LoudnessDb { get; set; }
    public float? PeakLinear { get; set; }
    public ulong Fnv1a64 { get; set; }
    public long CreatedMs { get; set; }
    public long UsedMs { get; set; }
}

/// <summary>
/// Thread-safe persistent audio stream cache (1:1 ShadeTube AudioCache parity).
/// Features:
/// - `{SafeVideoId}_{itag}.{ext}` + quality profile (`wh`/`wl`/`mh`/`ml`) isolation
/// - Sampled 64-bit FNV-1a integrity verification (head/mid/tail 4 KB blocks + byte length)
/// - Atomic `.part` staging before rename
/// - `1 GiB` minimum free disk space guard, `limit / 4` max entry size, and true `UsedMs` LRU eviction
/// </summary>
public static class AudioCache
{
    public const long MinFreeDiskBytes = 1024L * 1024 * 1024; // 1 GiB
    private static readonly object _sync = new();
    private static Dictionary<string, AudioCacheEntry>? _index;

    private static string IndexFilePath => Path.Combine(AppPaths.AudioCacheDir, "index.json");

    public static string BuildQualityProfile(string codec, AudioQuality quality)
    {
        bool high = quality == AudioQuality.High;
        bool webm = codec.Contains("opus", StringComparison.OrdinalIgnoreCase) ||
                    codec.Contains("vorbis", StringComparison.OrdinalIgnoreCase) ||
                    codec.Contains("webm", StringComparison.OrdinalIgnoreCase);
        return (webm ? "w" : "m") + (high ? "h" : "l");
    }

    public static ulong ComputeSampledFnv1a64(string filePath)
    {
        using var fs = new FileStream(filePath, FileMode.Open, FileAccess.Read, FileShare.ReadWrite);
        long len = fs.Length;
        const ulong offsetBasis = 14695981039346656037UL;
        const ulong prime = 1099511628211UL;
        ulong hash = offsetBasis;

        void MixSpan(ReadOnlySpan<byte> span)
        {
            for (int i = 0; i < span.Length; i++)
            {
                hash ^= span[i];
                hash *= prime;
            }
        }

        // Mix file length
        Span<byte> lenBytes = stackalloc byte[8];
        BitConverter.TryWriteBytes(lenBytes, len);
        MixSpan(lenBytes);

        var buf = new byte[4096];
        long[] offsets = len <= 12288 ? [0] : [0, (len - 4096) / 2, len - 4096];
        foreach (long off in offsets)
        {
            fs.Position = Math.Clamp(off, 0, len);
            int n = fs.Read(buf, 0, (int)Math.Min(buf.Length, len - fs.Position));
            if (n > 0) MixSpan(buf.AsSpan(0, n));
        }
        return hash;
    }

    public static string? TryGet(string videoId, int itag = 0, string qualityProfile = "")
    {
        if (AppSettings.Current.AudioCacheMb <= 0 || string.IsNullOrWhiteSpace(videoId)) return null;
        lock (_sync)
        {
            EnsureLoadedLocked();
            long now = DateTimeOffset.UtcNow.ToUnixTimeMilliseconds();

            // 1. Exact key ({videoId}_{itag}) or matching qualityProfile
            AudioCacheEntry? hit = null;
            if (itag > 0)
            {
                var key = MakeKey(videoId, itag);
                if (_index!.TryGetValue(key, out var exact)) hit = exact;
            }
            if (hit == null && !string.IsNullOrEmpty(qualityProfile))
            {
                hit = _index!.Values
                    .Where(e => string.Equals(e.VideoId, videoId, StringComparison.Ordinal) &&
                                string.Equals(e.QualityProfile, qualityProfile, StringComparison.OrdinalIgnoreCase))
                    .OrderByDescending(e => e.UsedMs)
                    .FirstOrDefault();
            }
            if (hit == null && itag <= 0 && string.IsNullOrEmpty(qualityProfile))
            {
                hit = _index!.Values
                    .Where(e => string.Equals(e.VideoId, videoId, StringComparison.Ordinal))
                    .OrderByDescending(e => e.UsedMs)
                    .FirstOrDefault();
            }

            if (hit != null)
            {
                var path = Path.Combine(AppPaths.AudioCacheDir, hit.FileName);
                if (File.Exists(path))
                {
                    var fi = new FileInfo(path);
                    if (fi.Length == hit.Bytes && (hit.Fnv1a64 == 0 || ComputeSampledFnv1a64(path) == hit.Fnv1a64))
                    {
                        hit.UsedMs = now;
                        SaveLocked();
                        return path;
                    }
                }
                _index!.Remove(MakeKey(hit.VideoId, hit.Itag));
                SaveLocked();
            }

            // 2. Legacy flat files ({videoId}.{ext}) if any
            if (itag <= 0)
            {
                var safe = SafeId(videoId);
                foreach (var ext in new[] { ".m4a", ".webm", ".ogg", ".opus", ".audio" })
                {
                    var p = Path.Combine(AppPaths.AudioCacheDir, $"{safe}{ext}");
                    if (File.Exists(p)) return p;
                }
            }

            return null;
        }
    }

    public static string? StoreFromFile(
        string videoId,
        string sourceFile,
        int itag = 0,
        string qualityProfile = "",
        long durationMs = 0,
        float? loudnessDb = null,
        float? peakLinear = null)
    {
        long limitMb = AppSettings.Current.AudioCacheMb;
        if (limitMb <= 0 || string.IsNullOrWhiteSpace(videoId) || !File.Exists(sourceFile)) return null;

        long limitBytes = limitMb * 1024L * 1024L;
        var srcInfo = new FileInfo(sourceFile);
        if (srcInfo.Length <= 0 || srcInfo.Length > limitBytes / 4)
            return null; // Reject entries above limit/4

        try
        {
            var di = new DriveInfo(Path.GetPathRoot(AppPaths.AudioCacheDir) ?? "C:\\");
            if (di.AvailableFreeSpace - srcInfo.Length < MinFreeDiskBytes)
                return null; // Preserve at least 1 GiB free disk space
        }
        catch { }

        lock (_sync)
        {
            EnsureLoadedLocked();
            Directory.CreateDirectory(AppPaths.AudioCacheDir);

            var ext = Path.GetExtension(sourceFile);
            if (string.IsNullOrEmpty(ext)) ext = ".m4a";

            var safe = SafeId(videoId);
            string fileName = itag > 0 ? $"{safe}-{itag}{ext}" : $"{safe}{ext}";
            string destPath = Path.Combine(AppPaths.AudioCacheDir, fileName);
            string partPath = destPath + $".{Environment.ProcessId}.part";

            try
            {
                File.Copy(sourceFile, partPath, overwrite: true);
                File.Move(partPath, destPath, overwrite: true);
            }
            catch
            {
                try { if (File.Exists(partPath)) File.Delete(partPath); } catch { }
                return null;
            }

            ulong fnv = ComputeSampledFnv1a64(destPath);
            long now = DateTimeOffset.UtcNow.ToUnixTimeMilliseconds();
            var entry = new AudioCacheEntry
            {
                VideoId = videoId,
                Itag = itag,
                FileName = fileName,
                QualityProfile = qualityProfile,
                Bytes = srcInfo.Length,
                DurationMs = durationMs,
                LoudnessDb = loudnessDb,
                PeakLinear = peakLinear,
                Fnv1a64 = fnv,
                CreatedMs = now,
                UsedMs = now
            };
            _index![MakeKey(videoId, itag)] = entry;
            TrimLocked(limitBytes);
            SaveLocked();
            return destPath;
        }
    }

    public static void TouchOrTrim()
    {
        long limitBytes = (long)AppSettings.Current.AudioCacheMb * 1024L * 1024L;
        lock (_sync)
        {
            EnsureLoadedLocked();
            TrimLocked(limitBytes);
            SaveLocked();
        }
    }

    private static void TrimLocked(long limitBytes)
    {
        if (limitBytes <= 0)
        {
            foreach (var e in _index!.Values.ToList())
            {
                TryDeleteFile(Path.Combine(AppPaths.AudioCacheDir, e.FileName));
            }
            _index.Clear();
            return;
        }

        // Prune missing entries first
        foreach (var k in _index!.Keys.ToList())
        {
            var path = Path.Combine(AppPaths.AudioCacheDir, _index[k].FileName);
            if (!File.Exists(path)) _index.Remove(k);
        }

        long total = _index.Values.Sum(e => e.Bytes);
        if (total <= limitBytes) return;

        foreach (var victim in _index.Values.OrderBy(e => e.UsedMs).ToList())
        {
            if (total <= limitBytes) break;
            TryDeleteFile(Path.Combine(AppPaths.AudioCacheDir, victim.FileName));
            total -= victim.Bytes;
            _index.Remove(MakeKey(victim.VideoId, victim.Itag));
        }
    }

    private static void EnsureLoadedLocked()
    {
        if (_index != null) return;
        Directory.CreateDirectory(AppPaths.AudioCacheDir);
        var list = SafeStorage.ReadJson<List<AudioCacheEntry>>(IndexFilePath);
        _index = new Dictionary<string, AudioCacheEntry>(StringComparer.Ordinal);
        foreach (var e in list)
            _index[MakeKey(e.VideoId, e.Itag)] = e;
    }

    private static void SaveLocked()
    {
        if (_index == null) return;
        SafeStorage.WriteJson(IndexFilePath, _index.Values.ToList());
    }

    private static string MakeKey(string videoId, int itag) => $"{videoId}:{itag}";
    private static string SafeId(string s) =>
        new(s.Select(c => char.IsLetterOrDigit(c) || c == '-' || c == '_' ? c : '_').ToArray());

    private static void TryDeleteFile(string p)
    {
        try { if (File.Exists(p)) File.Delete(p); } catch { }
    }
}
