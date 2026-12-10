using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text.Json;
using System.Threading;
using System.Threading.Tasks;
using OmniTune.Audio;
using OmniTune.Audio.Dsp;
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

            string videoId = item.Track.VideoId;
            string? cachedPath = FindCachedAudioFile(videoId);
            string? rawUrl = null;
            string rawExt = cachedPath != null ? Path.GetExtension(cachedPath) : ".m4a";
            float? youtubeLoudnessDb = null;

            int matchedItag = 0;
            if (cachedPath == null || string.IsNullOrEmpty(videoId))
            {
                var resolved = await _resolver.ResolveAudioStreamAsync(item.Track, AudioQuality.High, cts.Token);
                if (resolved == null) throw new Exception("Could not resolve audio stream.");
                videoId = string.IsNullOrEmpty(resolved.Value.Match.VideoId) ? videoId : resolved.Value.Match.VideoId;
                matchedItag = resolved.Value.Match.Itag;
                youtubeLoudnessDb = resolved.Value.Match.LoudnessDb;
                cachedPath = FindCachedAudioFile(videoId, matchedItag);
                if (cachedPath == null)
                {
                    rawUrl = resolved.Value.Url;
                    rawExt = resolved.Value.MimeType.Contains("webm", StringComparison.OrdinalIgnoreCase) ? ".webm"
                        : resolved.Value.MimeType.Contains("ogg", StringComparison.OrdinalIgnoreCase) ? ".ogg"
                        : ".m4a";
                }
                else
                {
                    rawExt = Path.GetExtension(cachedPath);
                }
            }

            int mp3Kbps = AppSettings.Current.DownloadMp3Kbps;
            var artistDir = Sanitize(item.Track.ArtistLine);
            var albumDir = Sanitize(string.IsNullOrWhiteSpace(item.Track.Album.Name) ? "Singles" : item.Track.Album.Name);
            var targetExt = mp3Kbps > 0 ? ".mp3" : rawExt;
            var fileName = Sanitize(item.Track.Name) + targetExt;
            var destDir = Path.Combine(GetDownloadsRoot(), artistDir, albumDir);
            Directory.CreateDirectory(destDir);
            var destPath = Path.Combine(destDir, fileName);

            item.CutSegments = 0;
            item.CutMs = 0;
            IReadOnlyList<CutRange> appliedCuts = [];
            double measuredPeakLinear = 0;

            if (!File.Exists(destPath))
            {
                string srcPath = cachedPath ?? Path.Combine(Path.GetTempPath(), $"ot_dl_{Guid.NewGuid():N}{rawExt}");
                bool deleteTempSrc = cachedPath == null;
                try
                {
                    if (cachedPath == null && rawUrl != null)
                    {
                        await AudioEngine.DownloadStreamAsync(rawUrl, srcPath, (readTotal, total) =>
                        {
                            if (total > 0)
                            {
                                double span = mp3Kbps > 0 ? 0.55 : 0.90;
                                item.Progress = Math.Clamp((double)readTotal / total * span, 0, span);
                                OnChanged?.Invoke();
                            }
                        }, cts.Token);
                    }
                    else
                    {
                        item.Progress = mp3Kbps > 0 ? 0.55 : 0.75;
                        OnChanged?.Invoke();
                    }

                    if (mp3Kbps > 0)
                    {
                        List<(double StartSec, double EndSec)> sponsorSegs = [];
                        if (AppSettings.Current.SponsorBlockEnabled && !string.IsNullOrEmpty(videoId))
                        {
                            try
                            {
                                var segs = await YouTube.YouTubeStreamService.GetSponsorSegmentsAsync(videoId, item.Track.DurationMs, cts.Token);
                                sponsorSegs = segs.Select(s => (s.StartSec, s.EndSec)).ToList();
                            }
                            catch { }
                        }

                        var tx = await Task.Run(() => DownloadTranscoder.TranscodeToMp3(
                            srcPath,
                            destPath,
                            mp3Kbps,
                            sponsorSegs,
                            item.Track.DurationMs,
                            prog =>
                            {
                                item.Progress = Math.Clamp(0.55 + prog * 0.35, 0.55, 0.90);
                                OnChanged?.Invoke();
                            },
                            cts.Token), cts.Token);

                        item.CutSegments = tx.CutCount;
                        item.CutMs = tx.CutMs;
                        appliedCuts = tx.AppliedCuts;
                        measuredPeakLinear = tx.PeakLinear;
                        if (tx.OutputDurationMs > 0)
                            item.Track.DurationMs = (int)Math.Min(int.MaxValue, tx.OutputDurationMs);
                    }
                    else
                    {
                        var partDest = destPath + ".part";
                        File.Copy(srcPath, partDest, overwrite: true);
                        File.Move(partDest, destPath, overwrite: true);
                    }

                    DeleteCachedAudioFile(videoId);
                }
                finally
                {
                    if (deleteTempSrc)
                    {
                        try { if (File.Exists(srcPath)) File.Delete(srcPath); } catch { }
                    }
                }
            }

            item.Progress = 0.92;
            OnChanged?.Invoke();

            // Key / BPM detection (needed for TKEY tag if not already known)
            if (string.IsNullOrWhiteSpace(item.Track.MusicalKey) || !item.Track.Bpm.HasValue)
            {
                try
                {
                    var (bpm, key, camelot, energy) = await Task.Run(() => BpmKeyAnalyzer.AnalyzeFile(destPath), cts.Token);
                    if (bpm > 0 && !item.Track.Bpm.HasValue) item.Track.Bpm = bpm;
                    if (!string.IsNullOrWhiteSpace(key) && string.IsNullOrWhiteSpace(item.Track.MusicalKey)) item.Track.MusicalKey = key;
                    if (!string.IsNullOrWhiteSpace(camelot) && string.IsNullOrWhiteSpace(item.Track.CamelotKey)) item.Track.CamelotKey = camelot;
                    if (energy > 0 && !item.Track.Energy.HasValue) item.Track.Energy = energy;
                }
                catch { }
            }

            // Embed tags, cover art & shifted USLT/SYLT + .lrc lyrics
            await WriteTagsAndLyricsAsync(item, destPath, appliedCuts, youtubeLoudnessDb, measuredPeakLinear, cts.Token);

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

    private async Task WriteTagsAndLyricsAsync(
        DownloadItem item,
        string destPath,
        IReadOnlyList<CutRange> appliedCuts,
        float? youtubeLoudnessDb,
        double measuredPeakLinear,
        CancellationToken ct)
    {
        try
        {
            using var tf = TagLib.File.Create(destPath);
            tf.Tag.Title = item.Track.Name;
            var artists = item.Track.Artists
                .Select(a => a.Name)
                .Where(n => !string.IsNullOrWhiteSpace(n))
                .ToArray();
            tf.Tag.Performers = artists.Length > 0 ? artists : [item.Track.ArtistLine];
            tf.Tag.Album = item.Track.Album.Name;
            if (!string.IsNullOrWhiteSpace(item.Track.AlbumArtist))
                tf.Tag.AlbumArtists = [item.Track.AlbumArtist];
            else if (tf.Tag.Performers.Length > 0)
                tf.Tag.AlbumArtists = [tf.Tag.Performers[0]];
            if (item.Track.TrackNumber > 0)
                tf.Tag.Track = (uint)item.Track.TrackNumber;
            if (item.Track.DiscNumber > 0)
                tf.Tag.Disc = (uint)item.Track.DiscNumber;
            if (item.Track.Year > 0)
                tf.Tag.Year = (uint)item.Track.Year;
            if (item.Track.Genres.Count > 0)
                tf.Tag.Genres = [.. item.Track.Genres];
            if (item.Track.Bpm is > 0)
                tf.Tag.BeatsPerMinute = (uint)Math.Round(item.Track.Bpm.Value);
            if (!string.IsNullOrWhiteSpace(item.Track.MusicalKey))
                tf.Tag.InitialKey = item.Track.MusicalKey;

            // Convert YouTube's -14 LUFS loudnessDb to ReplayGain's standard -18 LUFS reference
            float? rgDb = item.Track.ReplayGainDb ?? (youtubeLoudnessDb.HasValue ? -4.0f - youtubeLoudnessDb.Value : null);
            if (rgDb.HasValue && !float.IsNaN(rgDb.Value))
            {
                tf.Tag.ReplayGainTrackGain = Math.Round(rgDb.Value, 2);
                item.Track.ReplayGainDb ??= rgDb.Value;
            }
            if (measuredPeakLinear > 0)
                tf.Tag.ReplayGainTrackPeak = Math.Round(measuredPeakLinear, 6);

            var cover = MediaImage.Pick(item.Track.Album.Images, 500);
            if (cover != null && !string.IsNullOrEmpty(cover.Url))
            {
                var imgBytes = File.Exists(cover.Url)
                    ? await File.ReadAllBytesAsync(cover.Url, ct)
                    : await HttpHelper.Client.GetByteArrayAsync(cover.Url, ct);
                tf.Tag.Pictures = [new TagLib.Picture(new TagLib.ByteVector(imgBytes))];
            }

            TagLib.Id3v2.Tag? id3v2 = destPath.EndsWith(".mp3", StringComparison.OrdinalIgnoreCase)
                ? tf.GetTag(TagLib.TagTypes.Id3v2, true) as TagLib.Id3v2.Tag
                : tf.GetTag(TagLib.TagTypes.Id3v2, false) as TagLib.Id3v2.Tag;

            if (id3v2 != null)
            {
                var tsse = TagLib.Id3v2.TextInformationFrame.Get(id3v2, "TSSE", true);
                tsse.Text = [$"OmniTune {Shipping.UpdaterService.CurrentVersion}"];
            }

            if (AppSettings.Current.LyricsInDownloads)
            {
                var lrcs = await _lyrics.FetchCandidatesAsync(item.Track, ct);
                var best = lrcs.FirstOrDefault();
                if (best != null)
                {
                    var lyricsToEmbed = ShiftLyricsForCuts(best, appliedCuts);
                    if (!string.IsNullOrWhiteSpace(lyricsToEmbed.PlainText))
                        tf.Tag.Lyrics = lyricsToEmbed.PlainText;

                    if (lyricsToEmbed.Synced && lyricsToEmbed.Lines.Count > 0)
                    {
                        await File.WriteAllTextAsync(
                            Path.ChangeExtension(destPath, ".lrc"),
                            LyricsService.ExportToLrc(lyricsToEmbed, item.Track.Name, item.Track.ArtistLine, item.Track.Album.Name),
                            ct);

                        if (id3v2 != null)
                            WriteId3SyltFrame(id3v2, lyricsToEmbed);
                    }
                }
            }

            tf.Save();
        }
        catch { }
    }

    public static LyricsData ShiftLyricsForCuts(LyricsData source, IReadOnlyList<CutRange> cuts)
    {
        if (cuts.Count == 0 || !source.Synced) return source;

        var shifted = new LyricsData
        {
            Source = source.Source,
            LrclibId = source.LrclibId,
            Language = source.Language,
            Synced = source.Synced,
            WordSynced = source.WordSynced,
            Instrumental = source.Instrumental,
            OffsetMs = source.OffsetMs,
        };

        foreach (var line in source.Lines)
        {
            long? newTime = DownloadTranscoder.ShiftTimestampMs(line.TimeMs, cuts);
            if (newTime == null) continue;

            long? newEnd = line.EndMs >= 0 ? DownloadTranscoder.ShiftTimestampMs(line.EndMs, cuts) : -1;
            var newWords = new List<LyricWord>();
            foreach (var w in line.Words)
            {
                long? wStart = DownloadTranscoder.ShiftTimestampMs(w.StartMs, cuts);
                if (wStart == null) continue;
                long wEnd = w.EndMs >= 0 ? (DownloadTranscoder.ShiftTimestampMs(w.EndMs, cuts) ?? -1) : -1;
                newWords.Add(new LyricWord
                {
                    StartMs = wStart.Value,
                    EndMs = wEnd,
                    Text = w.Text,
                    IsBackground = w.IsBackground
                });
            }

            shifted.Lines.Add(new LyricLine
            {
                TimeMs = newTime.Value,
                EndMs = newEnd ?? -1,
                Text = newWords.Count > 0 ? string.Concat(newWords.Select(w => w.Text)).Trim() : line.Text,
                Translation = line.Translation,
                Romanization = line.Romanization,
                Singer = line.Singer,
                Voice = line.Voice,
                Words = newWords,
                BackgroundText = line.BackgroundText
            });
        }

        shifted.PlainText = shifted.Lines.Count > 0
            ? string.Join(Environment.NewLine, shifted.Lines.Select(l => l.Text))
            : source.PlainText;
        shifted.WordSynced = shifted.HasWordTiming;
        return shifted;
    }

    private static void WriteId3SyltFrame(TagLib.Id3v2.Tag id3v2, LyricsData lyrics)
    {
        var sylt = TagLib.Id3v2.SynchronisedLyricsFrame.Get(
            id3v2, "Lyrics", "eng", TagLib.Id3v2.SynchedTextType.Lyrics, true);
        sylt.TextEncoding = TagLib.StringType.UTF8;
        sylt.Format = TagLib.Id3v2.TimestampFormat.AbsoluteMilliseconds;
        sylt.Type = TagLib.Id3v2.SynchedTextType.Lyrics;
        sylt.Language = "eng";
        sylt.Description = "Lyrics";

        var entries = new List<TagLib.Id3v2.SynchedText>();
        bool wordSynced = lyrics.HasWordTiming;

        for (int i = 0; i < lyrics.Lines.Count; i++)
        {
            var line = lyrics.Lines[i];
            if (wordSynced && line.Words.Count > 0)
            {
                for (int w = 0; w < line.Words.Count; w++)
                {
                    var word = line.Words[w];
                    string text = w == 0 ? "\n" + word.Text : word.Text;
                    entries.Add(new TagLib.Id3v2.SynchedText(Math.Max(0, word.StartMs), text));
                }
            }
            else if (!string.IsNullOrWhiteSpace(line.Text))
            {
                entries.Add(new TagLib.Id3v2.SynchedText(Math.Max(0, line.TimeMs), line.Text));
            }
        }

        if (entries.Count > 0)
            sylt.Text = [.. entries];
    }

    private static string? FindCachedAudioFile(string? videoId, int itag = 0)
    {
        if (string.IsNullOrEmpty(videoId)) return null;
        return AudioCache.TryGet(videoId, itag);
    }

    private static void DeleteCachedAudioFile(string? videoId)
    {
        if (string.IsNullOrEmpty(videoId)) return;
        foreach (var ext in new[] { ".m4a", ".webm", ".ogg", ".audio" })
        {
            var p = Path.Combine(AppPaths.AudioCacheDir, $"{videoId}{ext}");
            try { if (File.Exists(p)) File.Delete(p); } catch { }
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
