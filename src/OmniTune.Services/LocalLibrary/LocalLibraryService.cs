using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Threading.Tasks;
using System.Xml.Linq;
using OmniTune.Audio.Dsp;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Core.Storage;

namespace OmniTune.Services.LocalLibrary;

public sealed class LocalScanStats
{
    public int Files { get; set; }
    public int Reused { get; set; }
    public int Read { get; set; }
    public int Failed { get; set; }
    public int Removed { get; set; }
    public int Carried { get; set; }
    public long ScannedAtUnix { get; set; }
    public List<string> MissingRoots { get; set; } = [];
}

public sealed class LocalFolderNode
{
    public string Name { get; set; } = "";
    public string FullPath { get; set; } = "";
    public int ParentIndex { get; set; } = -1;
    public List<int> Children { get; set; } = [];
    public List<Track> DirectTracks { get; set; } = [];
    public int TotalTracks { get; set; }
    public long TotalDurationMs { get; set; }
    public List<MediaImage> Cover { get; set; } = [];
}

public sealed class LocalFileStamp
{
    public long Size { get; set; }
    public long MtimeUtc { get; set; }
}

public sealed class LocalLibraryService
{
    private static readonly string[] Extensions = [".mp3", ".flac", ".m4a", ".aac", ".wav", ".wma", ".ogg", ".opus"];
    private static readonly string[] FolderArtNames = ["cover.jpg", "cover.png", "folder.jpg", "folder.png", "front.jpg", "artwork.jpg"];

    private readonly string _localCacheFile = Path.Combine(AppPaths.BaseDir, "local_tracks.json");
    private readonly string _localStampsFile = Path.Combine(AppPaths.BaseDir, "local_stamps.json");
    private readonly string _localPlaylistsFile = Path.Combine(AppPaths.PlaylistsDir, "local_playlists.json");
    private readonly string _likedLocalFile = Path.Combine(AppPaths.BaseDir, "liked_tracks.json");

    public List<Track> LocalTracks { get; private set; } = [];
    public List<Playlist> LocalPlaylists { get; private set; } = [];
    public List<Track> LikedTracks { get; private set; } = [];
    public LocalScanStats LastStats { get; private set; } = new();
    public bool IsScanning { get; private set; }

    private Dictionary<string, LocalFileStamp> _stamps = new(StringComparer.OrdinalIgnoreCase);

    public event Action? OnChanged;

    public LocalLibraryService()
    {
        LocalTracks = SafeStorage.ReadJson<List<Track>>(_localCacheFile);
        _stamps = SafeStorage.ReadJson<Dictionary<string, LocalFileStamp>>(_localStampsFile);
        LocalPlaylists = SafeStorage.ReadJson<List<Playlist>>(_localPlaylistsFile);
        LikedTracks = SafeStorage.ReadJson<List<Track>>(_likedLocalFile);
    }

    public bool IsLiked(string trackId) => LikedTracks.Any(t => t.Id == trackId);

    public void ToggleLike(Track track)
    {
        var idx = LikedTracks.FindIndex(t => t.Id == TrackIdOrFallback(track));
        if (idx >= 0) LikedTracks.RemoveAt(idx);
        else
        {
            var copy = track.Clone();
            copy.AddedAt = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
            LikedTracks.Insert(0, copy);
        }
        SafeStorage.WriteJson(_likedLocalFile, LikedTracks);
        OnChanged?.Invoke();

        static string TrackIdOrFallback(Track t) => string.IsNullOrEmpty(t.Id) ? $"{t.ArtistLine}:{t.Name}" : t.Id;
    }

    public Playlist CreateLocalPlaylist(string name, IEnumerable<Track>? initialTracks = null)
    {
        var pl = new Playlist
        {
            Id = "local:" + Guid.NewGuid().ToString("N")[..12],
            Name = name,
            Owned = true,
            Editable = true,
            CreatedAt = DateTimeOffset.UtcNow.ToUnixTimeSeconds(),
            Tracks = initialTracks?.Select(t => t.Clone()).ToList() ?? []
        };
        pl.TotalTracks = pl.Tracks.Count;
        LocalPlaylists.Insert(0, pl);
        SavePlaylists();
        OnChanged?.Invoke();
        return pl;
    }

    public void AddTracksToLocalPlaylist(string playlistId, IEnumerable<Track> tracks)
    {
        var pl = LocalPlaylists.FirstOrDefault(p => p.Id == playlistId);
        if (pl == null) return;
        foreach (var t in tracks)
        {
            var copy = t.Clone();
            copy.AddedAt = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
            pl.Tracks.Add(copy);
        }
        pl.TotalTracks = pl.Tracks.Count;
        if (pl.Images.Count == 0)
            pl.Images = pl.Tracks.SelectMany(t => t.Album.Images).Take(1).ToList();
        SavePlaylists();
        OnChanged?.Invoke();
    }

    public void DeleteLocalPlaylist(string playlistId)
    {
        LocalPlaylists.RemoveAll(p => p.Id == playlistId);
        SavePlaylists();
        OnChanged?.Invoke();
    }

    public void UpdateLocalPlaylistDetails(string playlistId, string name, string description, byte[]? coverJpegBytes, bool removeCover)
    {
        var pl = LocalPlaylists.FirstOrDefault(p => p.Id == playlistId);
        if (pl == null) return;
        if (!string.IsNullOrWhiteSpace(name)) pl.Name = name.Trim();
        pl.Description = description?.Trim() ?? "";

        if (removeCover || coverJpegBytes is { Length: > 0 })
        {
            foreach (var img in pl.Images)
            {
                if (!string.IsNullOrEmpty(img.Url) && img.Url.StartsWith(AppPaths.PlaylistCoversDir, StringComparison.OrdinalIgnoreCase))
                {
                    try { if (File.Exists(img.Url)) File.Delete(img.Url); } catch { }
                }
            }
            pl.Images = [];
        }

        if (coverJpegBytes is { Length: > 0 })
        {
            Directory.CreateDirectory(AppPaths.PlaylistCoversDir);
            var safeId = new string(playlistId.Select(c => char.IsLetterOrDigit(c) ? c : '_').ToArray());
            var fileName = $"{safeId}-{DateTimeOffset.UtcNow.ToUnixTimeMilliseconds()}.jpg";
            var coverPath = Path.Combine(AppPaths.PlaylistCoversDir, fileName);
            File.WriteAllBytes(coverPath, coverJpegBytes);
            pl.Images = [new MediaImage { Url = coverPath, Width = 640, Height = 640 }];
        }

        SavePlaylists();
        OnChanged?.Invoke();
    }

    public void ReorderLocalPlaylist(string playlistId, IReadOnlyList<Track> newOrder)
    {
        var pl = LocalPlaylists.FirstOrDefault(p => p.Id == playlistId);
        if (pl == null) return;
        pl.Tracks = newOrder.Select(t => t.Clone()).ToList();
        pl.TotalTracks = pl.Tracks.Count;
        SavePlaylists();
        OnChanged?.Invoke();
    }

    public List<(int Index, Track Track)> RemoveTracksFromLocalPlaylist(string playlistId, IReadOnlyList<int> indices)
    {
        var pl = LocalPlaylists.FirstOrDefault(p => p.Id == playlistId);
        var removed = new List<(int Index, Track Track)>();
        if (pl == null || indices.Count == 0) return removed;

        foreach (int idx in indices.Distinct().Where(i => i >= 0 && i < pl.Tracks.Count).OrderByDescending(i => i))
        {
            removed.Add((idx, pl.Tracks[idx].Clone()));
            pl.Tracks.RemoveAt(idx);
        }
        removed.Reverse();
        pl.TotalTracks = pl.Tracks.Count;
        SavePlaylists();
        OnChanged?.Invoke();
        return removed;
    }

    public void ReinsertTracksLocalPlaylist(string playlistId, IReadOnlyList<(int Index, Track Track)> items)
    {
        var pl = LocalPlaylists.FirstOrDefault(p => p.Id == playlistId);
        if (pl == null || items.Count == 0) return;
        foreach (var (idx, tr) in items.OrderBy(x => x.Index))
        {
            int target = Math.Clamp(idx, 0, pl.Tracks.Count);
            pl.Tracks.Insert(target, tr.Clone());
        }
        pl.TotalTracks = pl.Tracks.Count;
        SavePlaylists();
        OnChanged?.Invoke();
    }

    public void SavePlaylists() => SafeStorage.WriteJson(_localPlaylistsFile, LocalPlaylists);

    public void AddFolder(string folder)
    {
        if (string.IsNullOrWhiteSpace(folder)) return;
        if (!AppSettings.Current.LocalFolders.Contains(folder, StringComparer.OrdinalIgnoreCase))
        {
            AppSettings.Current.LocalFolders.Add(folder);
            AppSettings.Current.MarkDirty();
        }
    }

    public void RemoveFolder(string folder)
    {
        AppSettings.Current.LocalFolders.RemoveAll(f => string.Equals(f, folder, StringComparison.OrdinalIgnoreCase));
        AppSettings.Current.MarkDirty();
    }

    public async Task ScanFoldersAsync(IProgress<(int Done, int Total)>? progress = null)
    {
        if (IsScanning) return;
        IsScanning = true;
        OnChanged?.Invoke();
        var stats = new LocalScanStats { ScannedAtUnix = DateTimeOffset.UtcNow.ToUnixTimeSeconds() };
        var prevByPath = LocalTracks.Where(t => !string.IsNullOrEmpty(t.LocalPath))
            .ToDictionary(t => t.LocalPath!, StringComparer.OrdinalIgnoreCase);

        try
        {
            var newStamps = new Dictionary<string, LocalFileStamp>(StringComparer.OrdinalIgnoreCase);
            var scanned = new List<Track>();

            await Task.Run(() =>
            {
                var foundFiles = new List<(string File, long Size, long Mtime)>();
                var unreachableRoots = new List<string>();

                foreach (var folder in AppSettings.Current.LocalFolders.Distinct(StringComparer.OrdinalIgnoreCase))
                {
                    if (!Directory.Exists(folder))
                    {
                        unreachableRoots.Add(folder);
                        continue;
                    }
                    try
                    {
                        foreach (var file in Directory.EnumerateFiles(folder, "*.*", SearchOption.AllDirectories))
                        {
                            if (!Extensions.Contains(Path.GetExtension(file).ToLowerInvariant())) continue;
                            try
                            {
                                var fi = new FileInfo(file);
                                // Skip OneDrive cloud placeholders (FileAttributes.Offline = 0x1000)
                                if ((fi.Attributes & FileAttributes.Offline) != 0) continue;
                                foundFiles.Add((file, fi.Length, fi.LastWriteTimeUtc.Ticks));
                                if (foundFiles.Count >= 50_000) break;
                            }
                            catch { stats.Failed++; }
                        }
                    }
                    catch { unreachableRoots.Add(folder); }
                }

                stats.MissingRoots = unreachableRoots;
                int done = 0, total = foundFiles.Count;
                foreach (var (file, size, mtime) in foundFiles)
                {
                    if (prevByPath.TryGetValue(file, out var prevTrack) &&
                        _stamps.TryGetValue(file, out var prevStamp) &&
                        prevStamp.Size == size && prevStamp.MtimeUtc == mtime)
                    {
                        scanned.Add(prevTrack);
                        newStamps[file] = prevStamp;
                        stats.Reused++;
                    }
                    else
                    {
                        var t = ReadTrackFromFile(file);
                        if (t != null)
                        {
                            scanned.Add(t);
                            newStamps[file] = new LocalFileStamp { Size = size, MtimeUtc = mtime };
                            stats.Read++;
                        }
                        else stats.Failed++;
                    }
                    done++;
                    if (done % 25 == 0 || done == total) progress?.Report((done, total));
                }

                // Carry over tracks from unreachable / unplugged drives so nothing is wiped
                foreach (var root in unreachableRoots)
                {
                    var normRoot = root.TrimEnd('\\', '/') + Path.DirectorySeparatorChar;
                    foreach (var kv in prevByPath)
                    {
                        if (kv.Key.StartsWith(normRoot, StringComparison.OrdinalIgnoreCase) && !newStamps.ContainsKey(kv.Key))
                        {
                            scanned.Add(kv.Value);
                            if (_stamps.TryGetValue(kv.Key, out var st)) newStamps[kv.Key] = st;
                            stats.Carried++;
                        }
                    }
                }

                stats.Files = scanned.Count;
                stats.Removed = Math.Max(0, prevByPath.Count - stats.Reused - stats.Carried);
            });

            scanned = scanned
                .OrderBy(t => string.IsNullOrEmpty(t.AlbumArtist) ? t.ArtistLine : t.AlbumArtist, StringComparer.OrdinalIgnoreCase)
                .ThenBy(t => t.Album.Name, StringComparer.OrdinalIgnoreCase)
                .ThenBy(t => t.DiscNumber)
                .ThenBy(t => t.TrackNumber)
                .ThenBy(t => t.Name, StringComparer.OrdinalIgnoreCase)
                .ToList();

            LocalTracks = scanned;
            _stamps = newStamps;
            LastStats = stats;
            SafeStorage.WriteJson(_localCacheFile, LocalTracks);
            SafeStorage.WriteJson(_localStampsFile, _stamps);
        }
        finally
        {
            IsScanning = false;
            OnChanged?.Invoke();
        }

        if (AppSettings.Current.BpmAnalysis)
            _ = AnalyzePendingBpmAsync();
    }

    public static Track? ReadTrackFromFile(string path)
    {
        try
        {
            using var tf = TagLib.File.Create(path);
            var fileNameNoExt = Path.GetFileNameWithoutExtension(path);
            var dashParts = fileNameNoExt.Split(" - ", 2);
            var title = !string.IsNullOrWhiteSpace(tf.Tag.Title)
                ? tf.Tag.Title
                : (dashParts.Length == 2 ? dashParts[1].Trim() : fileNameNoExt);
            var artists = tf.Tag.Performers.Length > 0
                ? tf.Tag.Performers.Select(p => new ArtistRef { Name = p }).ToList()
                : [new ArtistRef { Name = dashParts.Length == 2 ? dashParts[0].Trim() : "Unknown Artist" }];

            var id = "local:" + Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(path.ToLowerInvariant()))).ToLowerInvariant()[..16];

            var images = new List<MediaImage>();
            if (tf.Tag.Pictures.Length > 0)
            {
                var coverPath = Path.Combine(AppPaths.ImageCacheDir, $"{id}.jpg");
                if (!File.Exists(coverPath))
                {
                    try { File.WriteAllBytes(coverPath, tf.Tag.Pictures[0].Data.Data); } catch { }
                }
                if (File.Exists(coverPath))
                    images.Add(new MediaImage { Url = coverPath, Width = 500, Height = 500 });
            }
            if (images.Count == 0)
            {
                var dir = Path.GetDirectoryName(path);
                if (!string.IsNullOrEmpty(dir))
                {
                    foreach (var artName in FolderArtNames)
                    {
                        var candidate = Path.Combine(dir, artName);
                        if (File.Exists(candidate)) { images.Add(new MediaImage { Url = candidate, Width = 500, Height = 500 }); break; }
                    }
                }
            }

            float? rgGain = !double.IsNaN(tf.Tag.ReplayGainTrackGain) ? (float)tf.Tag.ReplayGainTrackGain
                : !double.IsNaN(tf.Tag.ReplayGainAlbumGain) ? (float)tf.Tag.ReplayGainAlbumGain
                : null;
            float? rgPeak = !double.IsNaN(tf.Tag.ReplayGainTrackPeak) && tf.Tag.ReplayGainTrackPeak > 0 ? (float)tf.Tag.ReplayGainTrackPeak
                : (!double.IsNaN(tf.Tag.ReplayGainAlbumPeak) && tf.Tag.ReplayGainAlbumPeak > 0 ? (float)tf.Tag.ReplayGainAlbumPeak : null);

            return new Track
            {
                Id = id,
                Name = title,
                Artists = artists,
                AlbumArtist = tf.Tag.FirstAlbumArtist ?? "",
                Album = new AlbumRef { Name = string.IsNullOrWhiteSpace(tf.Tag.Album) ? "Local Files" : tf.Tag.Album, Images = images },
                DurationMs = (int)tf.Properties.Duration.TotalMilliseconds,
                TrackNumber = (int)tf.Tag.Track,
                DiscNumber = (int)tf.Tag.Disc,
                Year = (int)tf.Tag.Year,
                AddedAt = new FileInfo(path).CreationTimeUtc is DateTime dt ? new DateTimeOffset(dt).ToUnixTimeSeconds() : 0,
                LocalPath = path,
                Bpm = tf.Tag.BeatsPerMinute > 0 ? tf.Tag.BeatsPerMinute : null,
                ReplayGainDb = rgGain,
                ReplayGainPeak = rgPeak,
                Genres = tf.Tag.Genres.ToList()
            };
        }
        catch { return null; }
    }

    public List<LocalFolderNode> BuildFolderTree()
    {
        var nodes = new List<LocalFolderNode>();
        var idxByPath = new Dictionary<string, int>(StringComparer.OrdinalIgnoreCase);

        int EnsureFolder(string fullPath, string? rootBound)
        {
            var norm = fullPath.TrimEnd('\\', '/');
            if (idxByPath.TryGetValue(norm, out int existing)) return existing;

            int parent = -1;
            if (rootBound != null && !string.Equals(norm, rootBound.TrimEnd('\\', '/'), StringComparison.OrdinalIgnoreCase))
            {
                var parentDir = Path.GetDirectoryName(norm);
                if (!string.IsNullOrEmpty(parentDir)) parent = EnsureFolder(parentDir, rootBound);
            }

            int idx = nodes.Count;
            nodes.Add(new LocalFolderNode
            {
                Name = Path.GetFileName(norm) is { Length: > 0 } fn ? fn : norm,
                FullPath = norm,
                ParentIndex = parent
            });
            idxByPath[norm] = idx;
            if (parent >= 0) nodes[parent].Children.Add(idx);
            return idx;
        }

        foreach (var root in AppSettings.Current.LocalFolders.Distinct(StringComparer.OrdinalIgnoreCase))
        {
            var normRoot = root.TrimEnd('\\', '/');
            EnsureFolder(normRoot, normRoot);
        }

        foreach (var t in LocalTracks)
        {
            if (string.IsNullOrEmpty(t.LocalPath)) continue;
            var dir = Path.GetDirectoryName(t.LocalPath);
            if (string.IsNullOrEmpty(dir)) continue;
            var rootMatch = AppSettings.Current.LocalFolders.FirstOrDefault(f =>
                dir.StartsWith(f.TrimEnd('\\', '/'), StringComparison.OrdinalIgnoreCase));
            int ni = EnsureFolder(dir, rootMatch ?? dir);
            nodes[ni].DirectTracks.Add(t);
        }

        for (int i = nodes.Count - 1; i >= 0; i--)
        {
            nodes[i].Children.Sort((a, b) => NaturalCompare(nodes[a].Name, nodes[b].Name));
            nodes[i].DirectTracks.Sort((a, b) => NaturalCompare(a.Name, b.Name));
            nodes[i].TotalTracks = nodes[i].DirectTracks.Count + nodes[i].Children.Sum(c => nodes[c].TotalTracks);
            nodes[i].TotalDurationMs = nodes[i].DirectTracks.Sum(t => (long)t.DurationMs) + nodes[i].Children.Sum(c => nodes[c].TotalDurationMs);
            nodes[i].Cover = nodes[i].DirectTracks.FirstOrDefault(t => t.Album.Images.Count > 0)?.Album.Images
                ?? nodes[i].Children.Select(c => nodes[c].Cover).FirstOrDefault(cov => cov.Count > 0)
                ?? [];
        }
        return nodes;
    }

    public List<(string Title, string Artist, List<Track> Tracks, List<MediaImage> Cover)> GetLocalAlbums() =>
        LocalTracks.GroupBy(t => t.Album.Name, StringComparer.OrdinalIgnoreCase)
            .Select(g =>
            {
                var list = g.OrderBy(x => x.DiscNumber).ThenBy(x => x.TrackNumber).ThenBy(x => x.Name).ToList();
                return (g.Key, string.IsNullOrEmpty(list[0].AlbumArtist) ? list[0].ArtistLine : list[0].AlbumArtist,
                    list, list.FirstOrDefault(x => x.Album.Images.Count > 0)?.Album.Images ?? []);
            })
            .OrderBy(a => a.Key, StringComparer.OrdinalIgnoreCase)
            .ToList();

    public List<(string Name, List<Track> Tracks, List<MediaImage> Cover)> GetLocalArtists() =>
        LocalTracks.GroupBy(t => t.ArtistLine, StringComparer.OrdinalIgnoreCase)
            .Select(g =>
            {
                var list = g.ToList();
                return (g.Key, list, list.FirstOrDefault(x => x.Album.Images.Count > 0)?.Album.Images ?? []);
            })
            .OrderBy(a => a.Key, StringComparer.OrdinalIgnoreCase)
            .ToList();

    public void UpdateTags(IEnumerable<Track> tracks, string? title, string? artist, string? album, uint? year, string? genre, string? coverFilePath)
    {
        foreach (var t in tracks)
        {
            if (string.IsNullOrEmpty(t.LocalPath) || !File.Exists(t.LocalPath)) continue;
            try
            {
                using var tf = TagLib.File.Create(t.LocalPath);
                if (title != null) { tf.Tag.Title = title; t.Name = title; }
                if (artist != null) { tf.Tag.Performers = [artist]; t.Artists = [new ArtistRef { Name = artist }]; }
                if (album != null) { tf.Tag.Album = album; t.Album.Name = album; }
                if (year.HasValue) { tf.Tag.Year = year.Value; t.Year = (int)year.Value; }
                if (genre != null) { tf.Tag.Genres = [genre]; t.Genres = [genre]; }
                if (!string.IsNullOrEmpty(coverFilePath) && File.Exists(coverFilePath))
                    tf.Tag.Pictures = [new TagLib.Picture(coverFilePath)];
                tf.Save();
                var fi = new FileInfo(t.LocalPath);
                _stamps[t.LocalPath] = new LocalFileStamp { Size = fi.Length, MtimeUtc = fi.LastWriteTimeUtc.Ticks };
            }
            catch (Exception ex) { AppLogger.Warn("TagEditor", $"Tag save failed for {t.LocalPath}: {ex.Message}"); }
        }
        SafeStorage.WriteJson(_localCacheFile, LocalTracks);
        SafeStorage.WriteJson(_localStampsFile, _stamps);
        OnChanged?.Invoke();
    }

    private async Task AnalyzePendingBpmAsync()
    {
        bool dirty = false;
        foreach (var t in LocalTracks.Where(x => x.Bpm == null && !string.IsNullOrEmpty(x.LocalPath)).Take(200))
        {
            var (bpm, key, camelot, energy) = await Task.Run(() => BpmKeyAnalyzer.AnalyzeFile(t.LocalPath!));
            t.Bpm = bpm;
            t.MusicalKey = key;
            t.CamelotKey = camelot;
            t.Energy = energy;
            dirty = true;
        }
        if (dirty)
        {
            SafeStorage.WriteJson(_localCacheFile, LocalTracks);
            OnChanged?.Invoke();
        }
    }

    public static void ExportPlaylist(Playlist playlist, string outputPath)
    {
        var ext = Path.GetExtension(outputPath).ToLowerInvariant();
        if (ext == ".json") { SafeStorage.WriteJson(outputPath, playlist); return; }
        if (ext == ".csv")
        {
            var sb = new StringBuilder();
            sb.AppendLine("Title,Artist,Album,DurationMs,Id");
            foreach (var t in playlist.Tracks)
                sb.AppendLine($"\"{Esc(t.Name)}\",\"{Esc(t.ArtistLine)}\",\"{Esc(t.Album.Name)}\",{t.DurationMs},\"{Esc(t.Id)}\"");
            File.WriteAllText(outputPath, sb.ToString(), Encoding.UTF8);
            return;
        }
        if (ext == ".xspf")
        {
            XNamespace ns = "http://xspf.org/ns/0/";
            var doc = new XDocument(new XElement(ns + "playlist", new XAttribute("version", "1"),
                new XElement(ns + "title", playlist.Name),
                new XElement(ns + "trackList", playlist.Tracks.Select(t =>
                    new XElement(ns + "track",
                        new XElement(ns + "title", t.Name),
                        new XElement(ns + "creator", t.ArtistLine),
                        new XElement(ns + "album", t.Album.Name),
                        new XElement(ns + "duration", t.DurationMs))))));
            doc.Save(outputPath);
            return;
        }
        var m3u = new StringBuilder("#EXTM3U\n");
        foreach (var t in playlist.Tracks)
        {
            m3u.AppendLine($"#EXTINF:{t.DurationMs / 1000},{t.ArtistLine} - {t.Name}");
            m3u.AppendLine(!string.IsNullOrEmpty(t.LocalPath) ? t.LocalPath : $"https://music.youtube.com/watch?v={t.VideoId}");
        }
        File.WriteAllText(outputPath, m3u.ToString(), Encoding.UTF8);

        static string Esc(string s) => s.Replace("\"", "\"\"");
    }

    public Playlist ImportPlaylistFile(string filePath)
    {
        var name = Path.GetFileNameWithoutExtension(filePath);
        var tracks = new List<Track>();
        var ext = Path.GetExtension(filePath).ToLowerInvariant();
        var text = File.ReadAllText(filePath, Encoding.UTF8);

        if (ext == ".json")
        {
            var imported = JsonSerializer.Deserialize<Playlist>(text, SafeStorage.JsonOpts);
            if (imported != null) tracks = imported.Tracks;
        }
        else if (ext == ".csv")
        {
            foreach (var line in text.Split('\n').Skip(1))
            {
                if (string.IsNullOrWhiteSpace(line)) continue;
                var cols = SplitCsvLine(line);
                if (cols.Count >= 2)
                {
                    tracks.Add(new Track
                    {
                        Id = "import:" + Guid.NewGuid().ToString("N")[..10],
                        Name = cols[0],
                        Artists = [new ArtistRef { Name = cols[1] }],
                        Album = new AlbumRef { Name = cols.Count > 2 ? cols[2] : "" }
                    });
                }
            }
        }
        else if (ext == ".xspf")
        {
            var doc = XDocument.Parse(text);
            foreach (var tr in doc.Descendants().Where(e => e.Name.LocalName == "track"))
            {
                tracks.Add(new Track
                {
                    Id = "import:" + Guid.NewGuid().ToString("N")[..10],
                    Name = tr.Elements().FirstOrDefault(e => e.Name.LocalName == "title")?.Value ?? "Track",
                    Artists = [new ArtistRef { Name = tr.Elements().FirstOrDefault(e => e.Name.LocalName == "creator")?.Value ?? "" }],
                    Album = new AlbumRef { Name = tr.Elements().FirstOrDefault(e => e.Name.LocalName == "album")?.Value ?? "" }
                });
            }
        }
        else
        {
            string pendingTitle = "";
            foreach (var line in text.Split(['\r', '\n'], StringSplitOptions.RemoveEmptyEntries))
            {
                if (line.StartsWith("#EXTINF:", StringComparison.OrdinalIgnoreCase))
                {
                    int comma = line.IndexOf(',');
                    if (comma >= 0) pendingTitle = line[(comma + 1)..].Trim();
                }
                else if (!line.StartsWith('#'))
                {
                    if (File.Exists(line.Trim()))
                    {
                        var lt = ReadTrackFromFile(line.Trim());
                        if (lt != null) tracks.Add(lt);
                    }
                    else
                    {
                        var parts = pendingTitle.Split(" - ", 2);
                        tracks.Add(new Track
                        {
                            Id = "import:" + Guid.NewGuid().ToString("N")[..10],
                            Name = parts.Length == 2 ? parts[1] : (string.IsNullOrEmpty(pendingTitle) ? line.Trim() : pendingTitle),
                            Artists = [new ArtistRef { Name = parts.Length == 2 ? parts[0] : "Unknown" }]
                        });
                    }
                    pendingTitle = "";
                }
            }
        }
        return CreateLocalPlaylist(name, tracks);
    }

    private static List<string> SplitCsvLine(string line)
    {
        var cols = new List<string>();
        var cur = new StringBuilder();
        bool inQuotes = false;
        foreach (char c in line.Trim())
        {
            if (c == '"') inQuotes = !inQuotes;
            else if (c == ',' && !inQuotes) { cols.Add(cur.ToString()); cur.Clear(); }
            else cur.Append(c);
        }
        cols.Add(cur.ToString());
        return cols;
    }

    public static int NaturalCompare(string? a, string? b)
    {
        a ??= "";
        b ??= "";
        int ia = 0, ib = 0;
        while (ia < a.Length && ib < b.Length)
        {
            if (char.IsDigit(a[ia]) && char.IsDigit(b[ib]))
            {
                long va = 0, vb = 0;
                while (ia < a.Length && char.IsDigit(a[ia])) va = va * 10 + (a[ia++] - '0');
                while (ib < b.Length && char.IsDigit(b[ib])) vb = vb * 10 + (b[ib++] - '0');
                int cmp = va.CompareTo(vb);
                if (cmp != 0) return cmp;
            }
            else
            {
                int cmp = char.ToUpperInvariant(a[ia]).CompareTo(char.ToUpperInvariant(b[ib]));
                if (cmp != 0) return cmp;
                ia++; ib++;
            }
        }
        return a.Length.CompareTo(b.Length);
    }
}
