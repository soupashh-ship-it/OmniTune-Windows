using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;
using System.Text.Json;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Core.Storage;
using OmniTune.Services.YouTube;

namespace OmniTune.Services.Lyrics;

public sealed class LyricsCacheEntry
{
    public bool Found { get; set; }
    public long CachedAtUnix { get; set; }
    public LyricsData? Lyrics { get; set; }
    public List<string> Tried { get; set; } = [];

    public bool TriedBy(string id) => Tried.Contains(id, StringComparer.OrdinalIgnoreCase);
}

public sealed class LyricsStore
{
    public static LyricsStore Instance { get; } = new();

    public const int MaxOffsetMs = 30000;
    private const int MaxStoredEntries = 5000;
    private const long NegativeTtlSec = 7L * 24 * 3600;
    private const int CacheVersion = 2;

    private sealed class OffsetsFileData
    {
        public int v { get; set; } = 1;
        public Dictionary<string, OffsetItem> offsets { get; set; } = new(StringComparer.Ordinal);
        public Dictionary<string, ChoiceItem> choices { get; set; } = new(StringComparer.Ordinal);
    }

    private sealed class OffsetItem
    {
        public int ms { get; set; }
        public long at { get; set; }
    }

    private sealed class ChoiceItem
    {
        public string k { get; set; } = "";
        public long id { get; set; }
        public string f { get; set; } = "";
        public string s { get; set; } = "";
        public long at { get; set; }
    }

    private readonly object _lock = new();
    private bool _loaded;
    private OffsetsFileData _data = new();

    private void LoadLocked()
    {
        if (_loaded) return;
        _loaded = true;
        var loaded = SafeStorage.ReadJson<OffsetsFileData>(AppPaths.LyricsOffsetsFile);
        if (loaded != null) _data = loaded;
        _data.offsets ??= new(StringComparer.Ordinal);
        _data.choices ??= new(StringComparer.Ordinal);
    }

    private void SaveLocked()
    {
        SafeStorage.WriteJson(AppPaths.LyricsOffsetsFile, _data);
    }

    public int GetOffsetMs(string trackId)
    {
        if (string.IsNullOrEmpty(trackId)) return 0;
        lock (_lock)
        {
            LoadLocked();
            return _data.offsets.TryGetValue(trackId, out var it) ? Math.Clamp(it.ms, -MaxOffsetMs, MaxOffsetMs) : 0;
        }
    }

    public int SetOffsetMs(string trackId, int ms)
    {
        if (string.IsNullOrEmpty(trackId)) return 0;
        ms = Math.Clamp(ms, -MaxOffsetMs, MaxOffsetMs);
        lock (_lock)
        {
            LoadLocked();
            if (ms == 0) _data.offsets.Remove(trackId);
            else _data.offsets[trackId] = new OffsetItem { ms = ms, at = DateTimeOffset.UtcNow.ToUnixTimeSeconds() };
            while (_data.offsets.Count > MaxStoredEntries)
            {
                var oldest = _data.offsets.OrderBy(kv => kv.Value.at).First().Key;
                _data.offsets.Remove(oldest);
            }
            SaveLocked();
        }
        return ms;
    }

    public LyricsChoice GetChoice(string trackId)
    {
        if (string.IsNullOrEmpty(trackId)) return new LyricsChoice();
        lock (_lock)
        {
            LoadLocked();
            if (!_data.choices.TryGetValue(trackId, out var c)) return new LyricsChoice();
            return c.k switch
            {
                "lrclib" when c.id > 0 => new LyricsChoice { Kind = LyricsChoiceKind.Lrclib, LrclibId = c.id },
                "spotify" => new LyricsChoice { Kind = LyricsChoiceKind.Spotify },
                "file" when IsSafeFileName(c.f) => new LyricsChoice { Kind = LyricsChoiceKind.File, File = c.f },
                "none" => new LyricsChoice { Kind = LyricsChoiceKind.None },
                "source" when !string.IsNullOrEmpty(c.s) => new LyricsChoice { Kind = LyricsChoiceKind.Source, Source = c.s },
                _ => new LyricsChoice()
            };
        }
    }

    public void SetChoice(string trackId, LyricsChoice choice)
    {
        if (string.IsNullOrEmpty(trackId)) return;
        string? dropFile = null;
        lock (_lock)
        {
            LoadLocked();
            if (_data.choices.TryGetValue(trackId, out var prev) && prev.k == "file" &&
                !(choice.Kind == LyricsChoiceKind.File && choice.File == prev.f))
                dropFile = prev.f;

            if (choice.Kind == LyricsChoiceKind.Auto)
            {
                _data.choices.Remove(trackId);
            }
            else
            {
                _data.choices[trackId] = new ChoiceItem
                {
                    k = choice.Kind switch
                    {
                        LyricsChoiceKind.Lrclib => "lrclib",
                        LyricsChoiceKind.Spotify => "spotify",
                        LyricsChoiceKind.File => "file",
                        LyricsChoiceKind.None => "none",
                        LyricsChoiceKind.Source => "source",
                        _ => "auto"
                    },
                    id = choice.LrclibId,
                    f = choice.File,
                    s = choice.Source,
                    at = DateTimeOffset.UtcNow.ToUnixTimeSeconds()
                };
            }

            while (_data.choices.Count > MaxStoredEntries)
            {
                var oldest = _data.choices.OrderBy(kv => kv.Value.at).First();
                if (oldest.Value.k == "file" && IsSafeFileName(oldest.Value.f))
                    TryDelete(Path.Combine(AppPaths.LyricsFilesDir, oldest.Value.f));
                _data.choices.Remove(oldest.Key);
            }
            SaveLocked();
        }
        if (!string.IsNullOrEmpty(dropFile) && IsSafeFileName(dropFile))
            TryDelete(Path.Combine(AppPaths.LyricsFilesDir, dropFile));
    }

    public string? ImportFile(string trackId, string sourcePath)
    {
        if (string.IsNullOrEmpty(trackId) || !File.Exists(sourcePath)) return null;
        var fi = new FileInfo(sourcePath);
        if (fi.Length == 0 || fi.Length > (1 << 20)) return null;
        var text = DecodeTextBytes(File.ReadAllBytes(sourcePath));
        return StoreText(trackId, text);
    }

    public string? StoreText(string trackId, string text)
    {
        if (string.IsNullOrEmpty(trackId) || string.IsNullOrWhiteSpace(text) || text.Length > (1 << 20)) return null;
        var parsed = LyricsService.ParseLrc(text, LyricsWordSources.SourceUserFile);
        if (!LyricsWordSources.IsPlausible(parsed)) return null;
        Directory.CreateDirectory(AppPaths.LyricsFilesDir);
        var fileName = SafeFileName(trackId) + ".lrc";
        var dest = Path.Combine(AppPaths.LyricsFilesDir, fileName);
        var tmp = dest + ".tmp";
        File.WriteAllText(tmp, text, Encoding.UTF8);
        File.Move(tmp, dest, overwrite: true);
        return fileName;
    }

    public string? ResolveChoiceFilePath(LyricsChoice choice)
    {
        if (choice.Kind != LyricsChoiceKind.File || !IsSafeFileName(choice.File)) return null;
        var p = Path.Combine(AppPaths.LyricsFilesDir, choice.File);
        return File.Exists(p) ? p : null;
    }

    // ---- Disk cache for online chain & picked sources ----

    public static string SafeFileName(string key)
    {
        if (string.IsNullOrEmpty(key)) return "unknown";
        var sb = new StringBuilder(key.Length);
        foreach (char c in key)
            sb.Append((char.IsAsciiLetterOrDigit(c) || c == '-' || c == '_') ? c : '_');
        return sb.ToString();
    }

    public static LyricsCacheEntry? ReadCache(string cacheKey)
    {
        if (string.IsNullOrEmpty(cacheKey)) return null;
        var path = Path.Combine(AppPaths.LyricsCacheDir, SafeFileName(cacheKey) + ".json");
        if (!File.Exists(path)) return null;
        try
        {
            var json = File.ReadAllText(path, Encoding.UTF8);
            var env = JsonSerializer.Deserialize<CacheDiskDto>(json);
            if (env == null || env.v != CacheVersion) return null;
            if (!env.found && DateTimeOffset.UtcNow.ToUnixTimeSeconds() - env.at > NegativeTtlSec)
                return null;
            return new LyricsCacheEntry
            {
                Found = env.found,
                CachedAtUnix = env.at,
                Tried = env.tried ?? [],
                Lyrics = env.found ? env.lyrics : null
            };
        }
        catch { return null; }
    }

    public static void WriteCache(string cacheKey, LyricsCacheEntry entry)
    {
        if (string.IsNullOrEmpty(cacheKey)) return;
        try
        {
            Directory.CreateDirectory(AppPaths.LyricsCacheDir);
            var path = Path.Combine(AppPaths.LyricsCacheDir, SafeFileName(cacheKey) + ".json");
            var dto = new CacheDiskDto
            {
                v = CacheVersion,
                found = entry.Found,
                at = DateTimeOffset.UtcNow.ToUnixTimeSeconds(),
                tried = entry.Tried,
                lyrics = entry.Found ? entry.Lyrics : null
            };
            SafeStorage.WriteJson(path, dto);
        }
        catch { }
    }

    public static void RememberRecord(LyricsSearchHit hit)
    {
        if (hit.Id <= 0) return;
        hit.Lyrics.LrclibId = hit.Id;
        if (string.IsNullOrEmpty(hit.Lyrics.Source)) hit.Lyrics.Source = LyricsWordSources.SourceLrclib;
        WriteCache($"lrclib-{hit.Id}", new LyricsCacheEntry
        {
            Found = true,
            Lyrics = hit.Lyrics,
            Tried = [LyricsWordSources.SourceLrclib]
        });
    }

    public static void RememberSourcePick(string cacheKey, LyricsSearchHit hit)
    {
        if (string.IsNullOrEmpty(cacheKey) || string.IsNullOrEmpty(hit.Lyrics.Source)) return;
        WriteCache($"{cacheKey}~{hit.Lyrics.Source}", new LyricsCacheEntry
        {
            Found = true,
            Lyrics = hit.Lyrics,
            Tried = [hit.Lyrics.Source]
        });
    }

    public static string DecodeTextBytes(byte[] bytes)
    {
        if (bytes.Length >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF)
            return Encoding.UTF8.GetString(bytes, 3, bytes.Length - 3);
        if (bytes.Length >= 2 && bytes[0] == 0xFF && bytes[1] == 0xFE)
            return Encoding.Unicode.GetString(bytes, 2, bytes.Length - 2);
        if (bytes.Length >= 2 && bytes[0] == 0xFE && bytes[1] == 0xFF)
            return Encoding.BigEndianUnicode.GetString(bytes, 2, bytes.Length - 2);
        try
        {
            return new UTF8Encoding(false, true).GetString(bytes);
        }
        catch
        {
            return Encoding.Default.GetString(bytes);
        }
    }

    // ---- SponsorBlock segment compensation (lyrics live in song time, player seeks media time) ----

    public static long SongTime(long mediaMs, IReadOnlyList<SponsorSegment>? segments)
    {
        if (segments == null || segments.Count == 0) return Math.Max(0, mediaMs);
        long removed = 0;
        foreach (var s in segments.OrderBy(x => x.StartSec))
        {
            long stMs = (long)Math.Round(s.StartSec * 1000.0);
            long enMs = (long)Math.Round(s.EndSec * 1000.0);
            if (mediaMs <= stMs) break;
            if (enMs > stMs)
                removed += Math.Min(mediaMs, enMs) - stMs;
        }
        return Math.Max(0, mediaMs - removed);
    }

    public static long MediaTime(long songMs, IReadOnlyList<SponsorSegment>? segments)
    {
        long t = Math.Max(0, songMs);
        if (segments == null || segments.Count == 0) return t;
        foreach (var s in segments.OrderBy(x => x.StartSec))
        {
            long stMs = (long)Math.Round(s.StartSec * 1000.0);
            long enMs = (long)Math.Round(s.EndSec * 1000.0);
            if (stMs > t) break;
            if (enMs > stMs)
                t += enMs - stMs;
        }
        return t;
    }

    private static bool IsSafeFileName(string name) =>
        !string.IsNullOrEmpty(name) && !name.Contains('/') && !name.Contains('\\') && !name.Contains(':') && !name.Contains("..");

    private static void TryDelete(string path)
    {
        try { if (File.Exists(path)) File.Delete(path); } catch { }
    }

    private sealed class CacheDiskDto
    {
        public int v { get; set; }
        public bool found { get; set; }
        public long at { get; set; }
        public List<string>? tried { get; set; }
        public LyricsData? lyrics { get; set; }
    }
}
