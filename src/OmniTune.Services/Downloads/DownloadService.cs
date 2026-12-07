using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text.Json;
using System.Threading;
using System.Threading.Tasks;
using OmniTune.Audio;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Core.Storage;
using OmniTune.Services.Lyrics;

namespace OmniTune.Services.Downloads;

public sealed class DownloadItem
{
    public Track Track { get; set; } = new();
    public string Status { get; set; } = "Queued"; // Queued | Downloading | Completed | Failed
    public double Progress { get; set; }
    public string OutputPath { get; set; } = "";
    public string Error { get; set; } = "";
    public bool Synced { get; set; }
    public long SizeBytes { get; set; }
    public int CutSegments { get; set; }
    public long CutMs { get; set; }
}

public sealed class DownloadCollection
{
    public string Id { get; set; } = "dlcol:" + Guid.NewGuid().ToString("N")[..10];
    public string Name { get; set; } = "";
    public List<string> TrackIds { get; set; } = [];
}

public sealed class DownloadService
{
    private sealed class DownloadsStateDto
    {
        public int v { get; set; } = 2;
        public List<DownloadItem> items { get; set; } = [];
        public List<DownloadCollection> collections { get; set; } = [];
    }

    private readonly IStreamResolver _resolver;
    private readonly LyricsService _lyrics;
    private readonly string _indexFile = Path.Combine(AppPaths.BaseDir, "downloads.json");
    private readonly object _lock = new();
    private readonly ConcurrentDictionary<string, CancellationTokenSource> _activeCts = new(StringComparer.Ordinal);
    private readonly SemaphoreSlim _workerGate = new(1, 1);

    public List<DownloadItem> Items { get; } = [];
    public List<DownloadCollection> Collections { get; } = [];
    public event Action? OnChanged;

    public DownloadService(IStreamResolver resolver, LyricsService lyrics)
    {
        _resolver = resolver;
        _lyrics = lyrics;
        LoadState();
    }

    private void LoadState()
    {
        if (!File.Exists(_indexFile)) return;
        try
        {
            var raw = File.ReadAllText(_indexFile);
            using var doc = JsonDocument.Parse(raw);
            if (doc.RootElement.ValueKind == JsonValueKind.Object && doc.RootElement.TryGetProperty("v", out _))
            {
                var dto = JsonSerializer.Deserialize<DownloadsStateDto>(raw);
                if (dto != null)
                {
                    Collections.AddRange(dto.collections ?? []);
                    foreach (var it in dto.items ?? [])
                    {
                        if (it.Status == "Downloading") it.Status = "Queued";
                        if (it.Status == "Completed" && !File.Exists(it.OutputPath)) continue;
                        if (it.Status == "Completed" && it.SizeBytes == 0 && File.Exists(it.OutputPath))
                            it.SizeBytes = new FileInfo(it.OutputPath).Length;
                        Items.Add(it);
                    }
                }
            }
            else if (doc.RootElement.ValueKind == JsonValueKind.Object)
            {
                // Migrate legacy Dictionary<string, string> trackId -> path
                var legacy = JsonSerializer.Deserialize<Dictionary<string, string>>(raw) ?? [];
                foreach (var kv in legacy.Where(kv => File.Exists(kv.Value)))
                {
                    var t = LocalLibrary.LocalLibraryService.ReadTrackFromFile(kv.Value)
                        ?? new Track { Id = kv.Key, Name = Path.GetFileNameWithoutExtension(kv.Value), LocalPath = kv.Value };
                    t.Id = kv.Key;
                    Items.Add(new DownloadItem
                    {
                        Track = t,
                        Status = "Completed",
                        Progress = 1.0,
                        OutputPath = kv.Value,
                        SizeBytes = new FileInfo(kv.Value).Length
                    });
                }
            }
        }
        catch { }

        // Resume any previously queued downloads
        foreach (var q in Items.Where(i => i.Status == "Queued").ToList())
            _ = ProcessItemAsync(q);
    }

    private void SaveState()
    {
        DownloadsStateDto dto;
        lock (_lock)
        {
            dto = new DownloadsStateDto
            {
                v = 2,
                items = Items.ToList(),
                collections = Collections.ToList()
            };
        }
        SafeStorage.WriteJson(_indexFile, dto);
    }

    public string? GetDownloadedPath(string trackId)
    {
        lock (_lock)
        {
            var it = Items.FirstOrDefault(i => i.Track.Id == trackId && i.Status == "Completed");
            return it != null && File.Exists(it.OutputPath) ? it.OutputPath : null;
        }
    }

    public string GetDownloadsRoot() =>
        string.IsNullOrWhiteSpace(AppSettings.Current.DownloadsDir)
            ? AppPaths.DefaultDownloadsDir
            : AppSettings.Current.DownloadsDir;

    public long TotalBytes()
    {
        lock (_lock)
            return Items.Where(i => i.Status == "Completed").Sum(i => i.SizeBytes);
    }

    public static string FormatBytes(long bytes)
    {
        if (bytes <= 0) return "0 MB";
        double mb = bytes / 1048576.0;
        return mb >= 1024 ? $"{mb / 1024.0:0.1} GB" : $"{mb:0} MB";
    }

    public void QueueDownload(Track track, string? collectionId = null, bool synced = false)
    {
        DownloadItem? toProcess = null;
        lock (_lock)
        {
            var existing = Items.FirstOrDefault(i => i.Track.Id == track.Id);
            if (existing != null && existing.Status is "Queued" or "Downloading" or "Completed")
            {
                if (!synced) existing.Synced = false;
                if (!string.IsNullOrEmpty(collectionId)) AddToCollectionLocked(collectionId, track.Id);
                SaveState();
                return;
            }
            Items.RemoveAll(i => i.Track.Id == track.Id && i.Status == "Failed");
            var item = new DownloadItem { Track = track.Clone(), Status = "Queued", Synced = synced };
            if (synced) Items.Add(item);
            else Items.Insert(0, item);
            if (!string.IsNullOrEmpty(collectionId)) AddToCollectionLocked(collectionId, track.Id);
            SaveState();
            toProcess = item;
        }
        OnChanged?.Invoke();
        if (toProcess != null) _ = ProcessItemAsync(toProcess);
    }

    public void QueueSyncedBatch(IEnumerable<Track> tracks)
    {
        var queued = new List<DownloadItem>();
        lock (_lock)
        {
            foreach (var tr in tracks)
            {
                if (Items.Any(i => i.Track.Id == tr.Id && i.Status is "Queued" or "Downloading" or "Completed"))
                    continue;
                Items.RemoveAll(i => i.Track.Id == tr.Id && i.Status == "Failed");
                var item = new DownloadItem { Track = tr.Clone(), Status = "Queued", Synced = true };
                Items.Add(item);
                queued.Add(item);
            }
            if (queued.Count > 0) SaveState();
        }
        if (queued.Count > 0)
        {
            OnChanged?.Invoke();
            foreach (var it in queued) _ = ProcessItemAsync(it);
        }
    }

    public void RetryDownload(string trackId)
    {
        DownloadItem? item = null;
        lock (_lock)
        {
            var ex = Items.FirstOrDefault(i => i.Track.Id == trackId);
            if (ex == null) return;
            ex.Status = "Queued";
            ex.Progress = 0;
            ex.Error = "";
            SaveState();
            item = ex;
        }
        OnChanged?.Invoke();
        if (item != null) _ = ProcessItemAsync(item);
    }

    public void CancelDownload(string trackId)
    {
        if (_activeCts.TryRemove(trackId, out var cts))
        {
            try { cts.Cancel(); } catch { }
        }
        lock (_lock)
        {
            Items.RemoveAll(i => i.Track.Id == trackId && i.Status != "Completed");
            SaveState();
        }
        OnChanged?.Invoke();
    }

    public void KeepAsManual(IEnumerable<string> trackIds)
    {
        var set = trackIds.ToHashSet(StringComparer.Ordinal);
        lock (_lock)
        {
            foreach (var it in Items)
                if (set.Contains(it.Track.Id)) it.Synced = false;
            SaveState();
        }
        OnChanged?.Invoke();
    }

    public void RemoveSyncOnlyIfUnused(string trackId)
    {
        DownloadItem? it;
        lock (_lock) it = Items.FirstOrDefault(i => i.Track.Id == trackId);
        if (it == null || !it.Synced) return;
        RemoveDownload(trackId);
    }

    public void RemoveDownload(string trackId)
    {
        if (_activeCts.TryRemove(trackId, out var cts))
        {
            try { cts.Cancel(); } catch { }
        }
        string? fileToDelete = null;
        bool sharedElsewhere = false;
        lock (_lock)
        {
            var target = Items.FirstOrDefault(i => i.Track.Id == trackId);
            if (target != null && !string.IsNullOrEmpty(target.OutputPath))
            {
                fileToDelete = target.OutputPath;
                sharedElsewhere = Items.Any(i => i.Track.Id != trackId && string.Equals(i.OutputPath, fileToDelete, StringComparison.OrdinalIgnoreCase));
            }
            Items.RemoveAll(i => i.Track.Id == trackId);
            foreach (var col in Collections) col.TrackIds.Remove(trackId);
            SaveState();
        }
        if (!sharedElsewhere && !string.IsNullOrEmpty(fileToDelete) && File.Exists(fileToDelete))
        {
            try { File.Delete(fileToDelete); } catch { }
        }
        OnChanged?.Invoke();
    }

    // ---- Virtual Download Folders (Collections) -------------------------------------------------------------

    public DownloadCollection CreateCollection(string name)
    {
        var col = new DownloadCollection { Name = string.IsNullOrWhiteSpace(name) ? "Collection" : name.Trim() };
        lock (_lock)
        {
            Collections.Insert(0, col);
            SaveState();
        }
        OnChanged?.Invoke();
        return col;
    }

    public void RenameCollection(string id, string newName)
    {
        lock (_lock)
        {
            var col = Collections.FirstOrDefault(c => c.Id == id);
            if (col != null && !string.IsNullOrWhiteSpace(newName))
            {
                col.Name = newName.Trim();
                SaveState();
            }
        }
        OnChanged?.Invoke();
    }

    public void DeleteCollection(string id)
    {
        lock (_lock)
        {
            Collections.RemoveAll(c => c.Id == id);
            SaveState();
        }
        OnChanged?.Invoke();
    }

    public void AddToCollection(string id, IEnumerable<Track> tracks)
    {
        foreach (var t in tracks) QueueDownload(t, id);
    }

    private void AddToCollectionLocked(string id, string trackId)
    {
        var col = Collections.FirstOrDefault(c => c.Id == id);
        if (col != null && !col.TrackIds.Contains(trackId)) col.TrackIds.Add(trackId);
    }

    public void RemoveFromCollection(string id, string trackId)
    {
        lock (_lock)
        {
            var col = Collections.FirstOrDefault(c => c.Id == id);
            col?.TrackIds.Remove(trackId);
            SaveState();
        }
        OnChanged?.Invoke();
    }

    public List<Track> GetCollectionTracks(string id)
    {
        lock (_lock)
        {
            var col = Collections.FirstOrDefault(c => c.Id == id);
            if (col == null) return [];
            var map = Items.Where(i => i.Status == "Completed").ToDictionary(i => i.Track.Id, i => i.Track);
            return col.TrackIds.Where(map.ContainsKey).Select(tid => map[tid]).ToList();
        }
    }

    // ---- Background Sequential Worker -----------------------------------------------------------------------

    private async Task ProcessItemAsync(DownloadItem item)
    {
        var cts = new CancellationTokenSource();
        _activeCts[item.Track.Id] = cts;
        await _workerGate.WaitAsync();
        try
        {
            if (cts.IsCancellationRequested || !Items.Contains(item)) return;
            if (item.Synced && AppSettings.Current.SyncPaused) return;

            item.Status = "Downloading";
            OnChanged?.Invoke();

            var resolved = await _resolver.ResolveAudioStreamAsync(item.Track, AudioQuality.High, cts.Token);
            if (resolved == null) throw new Exception("Could not resolve audio stream.");

            var artistDir = Sanitize(item.Track.ArtistLine);
            var albumDir = Sanitize(string.IsNullOrWhiteSpace(item.Track.Album.Name) ? "Singles" : item.Track.Album.Name);
            var ext = resolved.Value.MimeType.Contains("webm", StringComparison.OrdinalIgnoreCase) ? ".webm" : ".m4a";
            var fileName = Sanitize(item.Track.Name) + ext;
            var destDir = Path.Combine(GetDownloadsRoot(), artistDir, albumDir);
            Directory.CreateDirectory(destDir);
            var destPath = Path.Combine(destDir, fileName);

            // Deduplicate: reuse already downloaded identical destination file if present
            if (!File.Exists(destPath))
            {
                await AudioEngine.DownloadStreamAsync(resolved.Value.Url, destPath, (readTotal, total) =>
                {
                    if (total > 0)
                    {
                        item.Progress = Math.Clamp((double)readTotal / total, 0, 0.95);
                        OnChanged?.Invoke();
                    }
                }, cts.Token);
            }

            if (AppSettings.Current.SponsorBlockEnabled && !string.IsNullOrEmpty(resolved.Value.Match.VideoId))
            {
                try
                {
                    var segs = await YouTube.YouTubeStreamService.GetSponsorSegmentsAsync(resolved.Value.Match.VideoId, item.Track.DurationMs, cts.Token);
                    if (segs.Count > 0)
                    {
                        item.CutSegments = segs.Count;
                        item.CutMs = (long)segs.Sum(s => Math.Max(0, s.EndSec - s.StartSec) * 1000.0);
                    }
                }
                catch { }
            }

            // Embed tags, cover art & lyrics
            try
            {
                using var tf = TagLib.File.Create(destPath);
                tf.Tag.Title = item.Track.Name;
                tf.Tag.Performers = [item.Track.ArtistLine];
                tf.Tag.Album = item.Track.Album.Name;
                tf.Tag.Track = (uint)Math.Max(0, item.Track.TrackNumber);
                var cover = MediaImage.Pick(item.Track.Album.Images, 500);
                if (cover != null && !string.IsNullOrEmpty(cover.Url))
                {
                    var imgBytes = File.Exists(cover.Url)
                        ? await File.ReadAllBytesAsync(cover.Url, cts.Token)
                        : await HttpHelper.Client.GetByteArrayAsync(cover.Url, cts.Token);
                    tf.Tag.Pictures = [new TagLib.Picture(new TagLib.ByteVector(imgBytes))];
                }
                if (AppSettings.Current.LyricsInDownloads)
                {
                    var lrcs = await _lyrics.FetchCandidatesAsync(item.Track, cts.Token);
                    var best = lrcs.FirstOrDefault();
                    if (best != null)
                    {
                        tf.Tag.Lyrics = best.PlainText;
                        if (best.Synced)
                            await File.WriteAllTextAsync(Path.ChangeExtension(destPath, ".lrc"), LyricsService.ExportToLrc(best, item.Track.Name, item.Track.ArtistLine, item.Track.Album.Name), cts.Token);
                    }
                }
                tf.Save();
            }
            catch { }

            item.Track.LocalPath = destPath;
            item.OutputPath = destPath;
            item.SizeBytes = File.Exists(destPath) ? new FileInfo(destPath).Length : 0;
            item.Progress = 1.0;
            item.Status = "Completed";
            SaveState();
        }
        catch (OperationCanceledException)
        {
            lock (_lock) Items.RemoveAll(i => i.Track.Id == item.Track.Id && i.Status != "Completed");
            SaveState();
        }
        catch (Exception ex)
        {
            item.Status = "Failed";
            item.Error = ex.Message;
            SaveState();
        }
        finally
        {
            _activeCts.TryRemove(item.Track.Id, out _);
            _workerGate.Release();
            OnChanged?.Invoke();
        }
    }

    private static string Sanitize(string name)
    {
        foreach (var c in Path.GetInvalidFileNameChars())
            name = name.Replace(c, '_');
        var s = string.IsNullOrWhiteSpace(name) ? "Unknown" : name.Trim().TrimEnd('.');
        return s.Length > 80 ? s[..80] : s;
    }
}
