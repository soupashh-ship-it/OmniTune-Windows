using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Net.Http;
using System.Text.Json;
using System.Threading.Tasks;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Core.Storage;

namespace OmniTune.Services.Analytics;

public sealed record DetailedStatsSummary(
    long TotalMs,
    int Streams,
    int DistinctTracks,
    int DistinctArtists,
    List<(Track Track, int Streams, long ListenedMs)> TopTracks,
    List<(string Name, string ArtistId, int Streams, long ListenedMs)> TopArtists,
    List<(string AlbumName, string ArtistLine, string CoverUrl, bool VariousArtists, int Streams, long ListenedMs)> TopAlbums,
    List<ListeningEvent> RecentPlays,
    long[,] Heatmap7x24Ms);

public sealed class AnalyticsService
{
    private const long MinPlayMs = 1_000;
    private const long StreamThresholdMs = 30_000;
    private const long ShortTrackMs = 60_000;
    private const long RestartThresholdMs = 10_000;
    private const long GapCreditMaxMs = 5_000;

    public List<ListeningEvent> Events { get; private set; } = [];
    public List<SmartRuleList> RuleLists { get; private set; } = [];
    public event Action? OnChanged;

    private readonly object _eventsLock = new();
    private System.Threading.Timer? _saveTimer;

    // Live active play tracking (real listening clock ignoring seeks)
    private Track? _curTrack;
    private long _curStartedUnix;
    private long _curListenedMs;
    private long _curLastPosMs;
    private long _curLastWallMs;
    private bool _curLastPlaying;
    private long _curDurationMs;

    public AnalyticsService()
    {
        LoadAllEvents();
        RuleLists = SafeStorage.ReadJson<List<SmartRuleList>>(AppPaths.RuleListsFile);
        if (RuleLists.Count == 0)
        {
            RuleLists.Add(new SmartRuleList
            {
                Name = "High-Energy Workout (140–175 BPM)",
                Rules = [new SmartRule { Field = "bpm", Operator = "between", Value1 = "140", Value2 = "175" }]
            });
            RuleLists.Add(new SmartRuleList
            {
                Name = "Hidden Gems (Liked · <10 Plays)",
                Rules =
                [
                    new SmartRule { Field = "liked", Operator = "is", Value1 = "true" },
                    new SmartRule { Field = "plays", Operator = "lt", Value1 = "10" }
                ]
            });
        }
    }

    public void SwitchAccount(string? accountId)
    {
        FlushPendingSaves();
        AppPaths.ActiveAccountId = accountId ?? "";
        lock (_eventsLock)
        {
            LoadAllEvents();
        }
        OnChanged?.Invoke();
    }

    private void LoadAllEvents()
    {
        var hPath = File.Exists(AppPaths.ActiveHistoryFile) ? AppPaths.ActiveHistoryFile : AppPaths.HistoryFile;
        var spPath = File.Exists(AppPaths.ActiveImportedSpotifyHistoryFile) ? AppPaths.ActiveImportedSpotifyHistoryFile : AppPaths.ImportedSpotifyHistoryFile;
        var lfmPath = File.Exists(AppPaths.ActiveImportedLastFmFile) ? AppPaths.ActiveImportedLastFmFile : AppPaths.ImportedLastFmFile;
        var lbPath = File.Exists(AppPaths.ActiveImportedListenBrainzFile) ? AppPaths.ActiveImportedListenBrainzFile : AppPaths.ImportedListenBrainzFile;

        var native = SafeStorage.ReadJson<List<ListeningEvent>>(hPath);
        var spImp = SafeStorage.ReadJson<List<ListeningEvent>>(spPath);
        var lfmImp = SafeStorage.ReadJson<List<ListeningEvent>>(lfmPath);
        var lbImp = SafeStorage.ReadJson<List<ListeningEvent>>(lbPath);
        Events = native.Concat(spImp).Concat(lfmImp).Concat(lbImp)
            .OrderBy(e => e.StartedAtUnix)
            .ToList();
    }

    private void SaveBySource(string? onlySource = null)
    {
        List<ListeningEvent> snap;
        lock (_eventsLock) snap = [.. Events];
        if (onlySource == null || onlySource == "omnitune")
            SafeStorage.WriteJson(AppPaths.ActiveHistoryFile, snap.Where(e => e.Source is not ("spotify-import" or "lastfm-import" or "listenbrainz-import")).TakeLast(100_000).ToList());
        if (onlySource == null || onlySource == "spotify-import")
            SafeStorage.WriteJson(AppPaths.ActiveImportedSpotifyHistoryFile, snap.Where(e => e.Source == "spotify-import").ToList());
        if (onlySource == null || onlySource == "lastfm-import")
            SafeStorage.WriteJson(AppPaths.ActiveImportedLastFmFile, snap.Where(e => e.Source == "lastfm-import").ToList());
        if (onlySource == null || onlySource == "listenbrainz-import")
            SafeStorage.WriteJson(AppPaths.ActiveImportedListenBrainzFile, snap.Where(e => e.Source == "listenbrainz-import").ToList());
    }

    private void ScheduleNativeSave()
    {
        _saveTimer?.Dispose();
        _saveTimer = new System.Threading.Timer(_ => SaveBySource("omnitune"), null, 1500, System.Threading.Timeout.Infinite);
    }

    public void FlushPendingSaves()
    {
        _saveTimer?.Dispose();
        _saveTimer = null;
        SaveBySource("omnitune");
    }

    public static bool CountsAsStream(long playedMs, long durationMs = 0)
    {
        if (playedMs >= StreamThresholdMs) return true;
        if (durationMs > 0 && durationMs < ShortTrackMs && playedMs >= durationMs / 2) return true;
        return false;
    }

    public bool IsPrivateSessionActive()
    {
        var s = AppSettings.Current;
        if (s.PrivateSessionUntil == 0) return false;
        if (s.PrivateSessionUntil == -1) return true;
        return s.PrivateSessionUntil > DateTimeOffset.UtcNow.ToUnixTimeSeconds();
    }

    public void SetPrivateSession(bool enable)
    {
        var s = AppSettings.Current;
        s.PrivateSessionUntil = enable
            ? (s.PrivateSessionEnds == "restart" ? -1 : DateTimeOffset.UtcNow.AddHours(6).ToUnixTimeSeconds())
            : 0;
        s.MarkDirty();
        OnChanged?.Invoke();
    }

    public void TrackStarted(Track track, long positionMs)
    {
        if (_curTrack != null && _curTrack.Id == track.Id && _curTrack.Name == track.Name && positionMs > RestartThresholdMs)
            return; // same track re-resolved / resumed
        FinishCurrentPlay();
        if (IsPrivateSessionActive() || track.IsRadio) return;

        _curTrack = track;
        _curStartedUnix = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
        _curListenedMs = 0;
        _curLastPosMs = Math.Max(0, positionMs);
        _curLastWallMs = Environment.TickCount64;
        _curLastPlaying = false;
        _curDurationMs = track.DurationMs;
    }

    public void Progress(long positionMs, bool playing, long durationMs)
    {
        if (_curTrack == null || IsPrivateSessionActive()) return;
        if (_curDurationMs <= 0 && durationMs > 0) _curDurationMs = durationMs;

        long nowWall = Environment.TickCount64;
        if (_curLastPlaying && playing)
        {
            long posDelta = positionMs - _curLastPosMs;
            long wallDelta = Math.Max(0, nowWall - _curLastWallMs);
            long jitterAllowance = wallDelta / 40 + 1500;
            if (posDelta > 0 && posDelta <= wallDelta + jitterAllowance)
            {
                _curListenedMs += posDelta;
            }
            else if (posDelta < 0 && positionMs < RestartThresholdMs && _curLastPosMs > RestartThresholdMs * 2)
            {
                // Restarted from top (e.g. Repeat One or Previous) -> commit previous play & start new
                var t = _curTrack;
                FinishCurrentPlay();
                _curTrack = t;
                _curStartedUnix = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
                _curListenedMs = 0;
            }
        }
        else if (playing && _curLastPlaying && _curLastPosMs > 0 && positionMs == _curLastPosMs)
        {
            long wallDelta = Math.Min(GapCreditMaxMs, Math.Max(0, nowWall - _curLastWallMs));
            if (wallDelta > 0) _curListenedMs += wallDelta;
        }
        _curLastPosMs = positionMs;
        _curLastWallMs = nowWall;
        _curLastPlaying = playing;
    }

    public void FinishCurrentPlay()
    {
        if (_curTrack == null) return;
        var tr = _curTrack;
        var ms = _curListenedMs;
        var started = _curStartedUnix;
        _curTrack = null;
        _curListenedMs = 0;
        if (ms >= MinPlayMs && !IsPrivateSessionActive() && !tr.IsRadio)
            CommitPlay(tr, ms, started);
    }

    public void RecordPlay(Track track, long playedMs)
    {
        if (IsPrivateSessionActive() || track.IsRadio || playedMs < MinPlayMs) return;
        CommitPlay(track, playedMs, DateTimeOffset.UtcNow.ToUnixTimeSeconds());
    }

    private void CommitPlay(Track track, long playedMs, long startedAtUnix)
    {
        lock (_eventsLock)
        {
            Events.Add(new ListeningEvent
            {
                TrackId = track.Id,
                TrackName = track.Name,
                ArtistName = track.ArtistLine,
                ArtistId = track.Artists.FirstOrDefault()?.Id ?? "",
                AlbumName = track.Album.Name,
                AlbumId = track.Album.Id,
                CoverUrl = MediaImage.Pick(track.Album.Images, 250)?.Url ?? "",
                StartedAtUnix = startedAtUnix,
                PlayedMs = playedMs,
                DurationMs = (int)Math.Clamp(_curDurationMs, 0, int.MaxValue),
                Source = "omnitune"
            });
        }
        ScheduleNativeSave();
        OnChanged?.Invoke();
    }

    public int ImportedCount(string? source = null) => source == null
        ? Events.Count(e => e.Source is "spotify-import" or "lastfm-import" or "listenbrainz-import")
        : Events.Count(e => e.Source == source);

    public void RemoveImported(string? source = null)
    {
        if (source == null)
            Events.RemoveAll(e => e.Source is "spotify-import" or "lastfm-import" or "listenbrainz-import");
        else
            Events.RemoveAll(e => e.Source == source);
        SaveBySource(source);
        OnChanged?.Invoke();
    }

    public DetailedStatsSummary GetDetailedStats(int? lastDays)
    {
        long cutoff = lastDays.HasValue
            ? DateTimeOffset.UtcNow.AddDays(-lastDays.Value).ToUnixTimeSeconds()
            : 0;
        var allFiltered = Events.Where(e => e.StartedAtUnix >= cutoff).ToList();
        if (_curTrack != null && _curListenedMs >= MinPlayMs && _curStartedUnix >= cutoff)
        {
            allFiltered.Add(new ListeningEvent
            {
                TrackId = _curTrack.Id,
                TrackName = _curTrack.Name,
                ArtistName = _curTrack.ArtistLine,
                ArtistId = _curTrack.Artists.FirstOrDefault()?.Id ?? "",
                AlbumName = _curTrack.Album.Name,
                AlbumId = _curTrack.Album.Id,
                CoverUrl = MediaImage.Pick(_curTrack.Album.Images, 250)?.Url ?? "",
                StartedAtUnix = _curStartedUnix,
                PlayedMs = _curListenedMs
            });
        }

        long totalMs = allFiltered.Sum(e => e.PlayedMs);
        var streamEvents = allFiltered.Where(e => CountsAsStream(e.PlayedMs)).ToList();

        var trackGroups = streamEvents
            .GroupBy(e => $"{e.TrackName.Trim().ToLowerInvariant()}|{e.ArtistName.Split(',')[0].Trim().ToLowerInvariant()}")
            .Select(g =>
            {
                var rep = g.OrderByDescending(x => x.CoverUrl.Length).First();
                var tr = new Track
                {
                    Id = rep.TrackId,
                    Name = rep.TrackName,
                    Artists = [new ArtistRef { Id = rep.ArtistId, Name = rep.ArtistName }],
                    Album = new AlbumRef
                    {
                        Id = rep.AlbumId,
                        Name = rep.AlbumName,
                        Images = string.IsNullOrEmpty(rep.CoverUrl) ? [] : [new MediaImage { Url = rep.CoverUrl, Width = 300, Height = 300 }]
                    }
                };
                return (Track: tr, Streams: g.Count(), ListenedMs: g.Sum(x => x.PlayedMs), Latest: g.Max(x => x.StartedAtUnix));
            })
            .OrderByDescending(x => x.Streams)
            .ThenByDescending(x => x.ListenedMs)
            .ThenByDescending(x => x.Latest)
            .ToList();

        var artistGroups = streamEvents
            .GroupBy(e => e.ArtistName.Split(',')[0].Trim(), StringComparer.OrdinalIgnoreCase)
            .Where(g => !string.IsNullOrWhiteSpace(g.Key))
            .Select(g => (
                Name: g.First().ArtistName.Split(',')[0].Trim(),
                ArtistId: g.FirstOrDefault(x => !string.IsNullOrEmpty(x.ArtistId))?.ArtistId ?? "",
                Streams: g.Count(),
                ListenedMs: g.Sum(x => x.PlayedMs)))
            .OrderByDescending(x => x.Streams)
            .ThenByDescending(x => x.ListenedMs)
            .ToList();

        var albumGroups = streamEvents
            .Where(e => !string.IsNullOrWhiteSpace(e.AlbumName))
            .GroupBy(e => string.IsNullOrEmpty(e.AlbumId) ? $"{e.AlbumName.Trim().ToLowerInvariant()}|{e.ArtistName.Split(',')[0].Trim().ToLowerInvariant()}" : e.AlbumId)
            .Select(g =>
            {
                var artists = g.Select(x => x.ArtistName.Split(',')[0].Trim()).Distinct(StringComparer.OrdinalIgnoreCase).ToList();
                var cover = g.FirstOrDefault(x => !string.IsNullOrEmpty(x.CoverUrl))?.CoverUrl ?? "";
                return (
                    AlbumName: g.First().AlbumName,
                    ArtistLine: artists.Count > 1 ? "Various Artists" : (artists.FirstOrDefault() ?? ""),
                    CoverUrl: cover,
                    VariousArtists: artists.Count > 1,
                    Streams: g.Count(),
                    ListenedMs: g.Sum(x => x.PlayedMs));
            })
            .OrderByDescending(x => x.Streams)
            .ThenByDescending(x => x.ListenedMs)
            .ToList();

        var heat = new long[7, 24];
        foreach (var ev in allFiltered)
        {
            var dt = DateTimeOffset.FromUnixTimeSeconds(ev.StartedAtUnix).ToLocalTime();
            int day = ((int)dt.DayOfWeek + 6) % 7; // Monday = 0 .. Sunday = 6
            long remaining = ev.PlayedMs;
            int h = dt.Hour;
            int min = dt.Minute;
            while (remaining > 0)
            {
                long slice = Math.Min(remaining, (60L - min) * 60_000L);
                heat[day, h] += slice;
                remaining -= slice;
                min = 0;
                if (++h >= 24) { h = 0; day = (day + 1) % 7; }
            }
        }

        return new DetailedStatsSummary(
            totalMs,
            streamEvents.Count,
            trackGroups.Count,
            artistGroups.Count,
            trackGroups.Take(25).Select(x => (x.Track, x.Streams, x.ListenedMs)).ToList(),
            artistGroups.Take(20).ToList(),
            albumGroups.Take(15).ToList(),
            streamEvents.OrderByDescending(e => e.StartedAtUnix).Take(25).ToList(),
            heat);
    }

    public (long TotalMs, int TotalPlays, List<(string Name, string Sub, string Art, int Count)> TopTracks,
            List<(string Name, int Count)> TopArtists, int[,] Heatmap7x24) GetStats(int? lastDays)
    {
        var d = GetDetailedStats(lastDays);
        var hm = new int[7, 24];
        for (int r = 0; r < 7; r++)
            for (int c = 0; c < 24; c++)
                hm[r, c] = (int)Math.Min(int.MaxValue, d.Heatmap7x24Ms[r, c] / 60_000);
        return (
            d.TotalMs,
            d.Streams,
            d.TopTracks.Select(t => (t.Track.Name, t.Track.ArtistLine, MediaImage.Pick(t.Track.Album.Images, 200)?.Url ?? "", t.Streams)).ToList(),
            d.TopArtists.Select(a => (a.Name, a.Streams)).ToList(),
            hm);
    }

    public List<Track> EvaluateRuleList(SmartRuleList list, IEnumerable<Track> pool, HashSet<string> likedIds)
    {
        var playCounts = Events.GroupBy(e => e.TrackId).ToDictionary(g => g.Key, g => g.Count());
        return pool.Where(t =>
        {
            if (list.Rules.Count == 0) return true;
            bool match = list.MatchAll;
            foreach (var r in list.Rules)
            {
                bool ok = EvalRule(r, t, playCounts.GetValueOrDefault(t.Id, 0), likedIds.Contains(t.Id));
                if (list.MatchAll && !ok) return false;
                if (!list.MatchAll && ok) return true;
            }
            return match;
        }).Take(list.Limit).ToList();
    }

    private static bool EvalRule(SmartRule r, Track t, int plays, bool isLiked)
    {
        double num = r.Field switch
        {
            "plays" => plays,
            "bpm" => t.Bpm ?? 0,
            "duration" => t.DurationMs / 1000.0,
            "year" => t.Year,
            _ => 0
        };
        double.TryParse(r.Value1, out var v1);
        double.TryParse(r.Value2, out var v2);

        return r.Field switch
        {
            "liked" => isLiked == r.Value1.Equals("true", StringComparison.OrdinalIgnoreCase),
            "explicit" => t.ExplicitContent == r.Value1.Equals("true", StringComparison.OrdinalIgnoreCase),
            "downloaded" => !string.IsNullOrEmpty(t.LocalPath) == r.Value1.Equals("true", StringComparison.OrdinalIgnoreCase),
            "key" => (t.CamelotKey ?? "").Contains(r.Value1, StringComparison.OrdinalIgnoreCase) || (t.MusicalKey ?? "").Contains(r.Value1, StringComparison.OrdinalIgnoreCase),
            "artist" => t.ArtistLine.Contains(r.Value1, StringComparison.OrdinalIgnoreCase),
            "genre" => t.Genres.Any(g => g.Contains(r.Value1, StringComparison.OrdinalIgnoreCase)),
            _ => r.Operator switch
            {
                "eq" => Math.Abs(num - v1) < 0.01,
                "gt" => num > v1,
                "lt" => num < v1,
                "between" => num >= Math.Min(v1, v2) && num <= Math.Max(v1, v2),
                _ => true
            }
        };
    }

    public void SaveRuleLists() => SafeStorage.WriteJson(AppPaths.RuleListsFile, RuleLists);

    public static List<Track> SmartReorderHarmonic(List<Track> tracks) =>
        SmartOrderService.Reorder(tracks);

    // ---- Imports: Spotify JSON/ZIP + Last.fm / ListenBrainz API & exports ----
    public int ImportSpotifyHistoryJson(string path) => ImportSpotifyHistoryFiles([path]).Added;

    public (int Added, int Duplicates) ImportSpotifyHistoryFiles(IEnumerable<string> paths)
    {
        var raw = new List<ListeningEvent>();
        foreach (var path in paths)
        {
            try
            {
                if (path.EndsWith(".zip", StringComparison.OrdinalIgnoreCase))
                {
                    using var archive = ZipFile.OpenRead(path);
                    foreach (var entry in archive.Entries)
                    {
                        var leaf = Path.GetFileName(entry.FullName);
                        if (!leaf.EndsWith(".json", StringComparison.OrdinalIgnoreCase)) continue;
                        if (!(leaf.StartsWith("Streaming_History_Audio", StringComparison.OrdinalIgnoreCase)
                           || leaf.StartsWith("endsong", StringComparison.OrdinalIgnoreCase)
                           || leaf.StartsWith("StreamingHistory_music", StringComparison.OrdinalIgnoreCase)
                           || (leaf.StartsWith("StreamingHistory", StringComparison.OrdinalIgnoreCase)
                               && !leaf.Contains("podcast", StringComparison.OrdinalIgnoreCase)
                               && !leaf.Contains("video", StringComparison.OrdinalIgnoreCase))))
                            continue;
                        using var sr = new StreamReader(entry.Open());
                        ParseSpotifyHistoryText(sr.ReadToEnd(), raw);
                    }
                }
                else
                {
                    ParseSpotifyHistoryText(File.ReadAllText(path), raw);
                }
            }
            catch { }
        }
        return MergeImportedEvents(raw, "spotify-import");
    }

    private static void ParseSpotifyHistoryText(string json, List<ListeningEvent> outEvents)
    {
        using var doc = JsonDocument.Parse(json);
        if (doc.RootElement.ValueKind != JsonValueKind.Array) return;
        foreach (var item in doc.RootElement.EnumerateArray())
        {
            var track = item.TryGetProperty("master_metadata_track_name", out var tn) ? tn.GetString()
                : item.TryGetProperty("trackName", out var tn2) ? tn2.GetString() : null;
            var artist = item.TryGetProperty("master_metadata_album_artist_name", out var an) ? an.GetString()
                : item.TryGetProperty("artistName", out var an2) ? an2.GetString() : "";
            var album = item.TryGetProperty("master_metadata_album_album_name", out var al) ? (al.GetString() ?? "") : "";
            var uri = item.TryGetProperty("spotify_track_uri", out var u) ? (u.GetString() ?? "") : "";
            long ms = item.TryGetProperty("ms_played", out var mp) ? mp.GetInt64()
                : item.TryGetProperty("msPlayed", out var mp2) ? mp2.GetInt64() : 0;
            if (string.IsNullOrWhiteSpace(track) || ms < MinPlayMs) continue;

            long endUnix = 0;
            if (item.TryGetProperty("ts", out var tsEl) && DateTimeOffset.TryParse(tsEl.GetString(), CultureInfo.InvariantCulture, DateTimeStyles.AssumeUniversal, out var dto1))
                endUnix = dto1.ToUnixTimeSeconds();
            else if (item.TryGetProperty("endTime", out var etEl) && DateTimeOffset.TryParseExact(etEl.GetString(), "yyyy-MM-dd HH:mm", CultureInfo.InvariantCulture, DateTimeStyles.AssumeUniversal, out var dto2))
                endUnix = dto2.ToUnixTimeSeconds();
            else
                endUnix = DateTimeOffset.UtcNow.ToUnixTimeSeconds();

            long startUnix = Math.Max(0, endUnix - ms / 1000);
            outEvents.Add(new ListeningEvent
            {
                TrackId = !string.IsNullOrEmpty(uri) ? uri : $"import:{artist}:{track}",
                TrackName = track!,
                ArtistName = artist ?? "",
                AlbumName = album,
                PlayedMs = ms,
                StartedAtUnix = startUnix,
                Source = "spotify-import"
            });
        }
    }

    public (int Added, int Duplicates) ImportLastfmExportFiles(IEnumerable<string> paths)
    {
        var raw = new List<ListeningEvent>();
        foreach (var path in paths)
        {
            try
            {
                if (path.EndsWith(".zip", StringComparison.OrdinalIgnoreCase))
                {
                    using var archive = ZipFile.OpenRead(path);
                    foreach (var entry in archive.Entries)
                    {
                        var ext = Path.GetExtension(entry.FullName).ToLowerInvariant();
                        if (ext is not (".csv" or ".tsv" or ".txt" or ".json" or ".jsonl")) continue;
                        using var sr = new StreamReader(entry.Open());
                        ParseLastfmExportText(sr.ReadToEnd(), ext, raw);
                    }
                }
                else
                {
                    ParseLastfmExportText(File.ReadAllText(path), Path.GetExtension(path).ToLowerInvariant(), raw);
                }
            }
            catch { }
        }
        return MergeImportedEvents(raw, "lastfm-import");
    }

    private static void ParseLastfmExportText(string text, string ext, List<ListeningEvent> outEvents)
    {
        if (ext is ".json" or ".jsonl")
        {
            var lines = ext == ".jsonl" ? text.Split('\n', StringSplitOptions.RemoveEmptyEntries) : [text];
            foreach (var chunk in lines)
            {
                try
                {
                    using var doc = JsonDocument.Parse(chunk);
                    IEnumerable<JsonElement> items = doc.RootElement.ValueKind == JsonValueKind.Array
                        ? doc.RootElement.EnumerateArray()
                        : [doc.RootElement];
                    foreach (var el in items)
                    {
                        var tn = el.TryGetProperty("track", out var tp) ? tp.GetString() : (el.TryGetProperty("name", out var np) ? np.GetString() : "");
                        var an = el.TryGetProperty("artist", out var ap) ? ap.GetString() : "";
                        var al = el.TryGetProperty("album", out var alp) ? alp.GetString() : "";
                        long uts = el.TryGetProperty("uts", out var up) && up.TryGetInt64(out var uv) ? uv
                            : el.TryGetProperty("date_uts", out var dup) && long.TryParse(dup.GetString(), out var duv) ? duv : 0;
                        if (string.IsNullOrWhiteSpace(tn) || uts <= 0) continue;
                        outEvents.Add(new ListeningEvent { TrackId = $"import:{an}:{tn}", TrackName = tn!, ArtistName = an ?? "", AlbumName = al ?? "", StartedAtUnix = uts, PlayedMs = 210_000, Source = "lastfm-import" });
                    }
                }
                catch { }
            }
            return;
        }

        // CSV / TSV / TXT lines: artist,album,track,uts OR uts\ttrack\tartist\talbum
        foreach (var rawLine in text.Split('\n', StringSplitOptions.RemoveEmptyEntries))
        {
            var line = rawLine.Trim();
            if (string.IsNullOrEmpty(line) || line.StartsWith("uts", StringComparison.OrdinalIgnoreCase) || line.StartsWith("artist", StringComparison.OrdinalIgnoreCase)) continue;
            var cols = line.Contains('\t') ? line.Split('\t') : SplitCsvLine(line);
            if (cols.Length < 4) continue;
            if (long.TryParse(cols[0].Trim(), out long utsFirst) && utsFirst > 900_000_000)
            {
                outEvents.Add(new ListeningEvent { TrackId = $"import:{cols[2]}:{cols[1]}", TrackName = cols[1].Trim(), ArtistName = cols[2].Trim(), AlbumName = cols[3].Trim(), StartedAtUnix = utsFirst, PlayedMs = 210_000, Source = "lastfm-import" });
            }
            else if (long.TryParse(cols[^1].Trim(), out long utsLast) && utsLast > 900_000_000)
            {
                outEvents.Add(new ListeningEvent { TrackId = $"import:{cols[0]}:{cols[2]}", TrackName = cols[2].Trim(), ArtistName = cols[0].Trim(), AlbumName = cols[1].Trim(), StartedAtUnix = utsLast, PlayedMs = 210_000, Source = "lastfm-import" });
            }
            else if (DateTimeOffset.TryParse(cols[3].Trim(), CultureInfo.InvariantCulture, DateTimeStyles.AssumeUniversal, out var dto))
            {
                outEvents.Add(new ListeningEvent { TrackId = $"import:{cols[0]}:{cols[2]}", TrackName = cols[2].Trim(), ArtistName = cols[0].Trim(), AlbumName = cols[1].Trim(), StartedAtUnix = dto.ToUnixTimeSeconds(), PlayedMs = 210_000, Source = "lastfm-import" });
            }
        }
    }

    public (int Added, int Duplicates) ImportListenBrainzExportFiles(IEnumerable<string> paths)
    {
        var raw = new List<ListeningEvent>();
        foreach (var path in paths)
        {
            try
            {
                if (path.EndsWith(".zip", StringComparison.OrdinalIgnoreCase))
                {
                    using var archive = ZipFile.OpenRead(path);
                    foreach (var entry in archive.Entries)
                    {
                        var ext = Path.GetExtension(entry.FullName).ToLowerInvariant();
                        if (ext is not (".jsonl" or ".listens" or ".json" or ".txt")) continue;
                        using var sr = new StreamReader(entry.Open());
                        ParseListenBrainzExportStream(sr, raw);
                    }
                }
                else
                {
                    using var sr = new StreamReader(path);
                    ParseListenBrainzExportStream(sr, raw);
                }
            }
            catch { }
        }
        return MergeImportedEvents(raw, "listenbrainz-import");
    }

    private static void ParseListenBrainzExportStream(StreamReader sr, List<ListeningEvent> outEvents)
    {
        string? line;
        while ((line = sr.ReadLine()) != null)
        {
            var trimmed = line.Trim();
            if (string.IsNullOrEmpty(trimmed) || !trimmed.StartsWith('{')) continue;
            try
            {
                using var doc = JsonDocument.Parse(trimmed);
                var item = doc.RootElement;
                long ts = item.TryGetProperty("listened_at", out var la) ? la.GetInt64() : 0;
                if (ts <= 0 || !item.TryGetProperty("track_metadata", out var meta)) continue;
                var tn = meta.TryGetProperty("track_name", out var tEl) ? (tEl.GetString() ?? "") : "";
                var an = meta.TryGetProperty("artist_name", out var aEl) ? (aEl.GetString() ?? "") : "";
                var al = meta.TryGetProperty("release_name", out var rEl) ? (rEl.GetString() ?? "") : "";
                if (string.IsNullOrWhiteSpace(tn)) continue;
                outEvents.Add(new ListeningEvent { TrackId = $"import:{an}:{tn}", TrackName = tn, ArtistName = an, AlbumName = al, StartedAtUnix = ts, PlayedMs = 210_000, Source = "listenbrainz-import" });
            }
            catch { }
        }
    }

    private static string[] SplitCsvLine(string line)
    {
        var list = new List<string>();
        var cur = new System.Text.StringBuilder();
        bool inQuotes = false;
        for (int i = 0; i < line.Length; i++)
        {
            char c = line[i];
            if (c == '"')
            {
                if (inQuotes && i + 1 < line.Length && line[i + 1] == '"') { cur.Append('"'); i++; }
                else inQuotes = !inQuotes;
            }
            else if (c == ',' && !inQuotes) { list.Add(cur.ToString()); cur.Clear(); }
            else cur.Append(c);
        }
        list.Add(cur.ToString());
        return list.ToArray();
    }

    public async Task<(int Added, int Duplicates, string Error)> ImportLastfmHistoryAsync(string user, string apiKey, int maxPages = 0)
    {
        if (string.IsNullOrWhiteSpace(user) || string.IsNullOrWhiteSpace(apiKey))
            return (0, 0, "Last.fm username and API key are required");
        var list = new List<ListeningEvent>();
        try
        {
            int totalPages = maxPages > 0 ? maxPages : int.MaxValue;
            for (int page = 1; page <= totalPages; page++)
            {
                var url = $"https://ws.audioscrobbler.com/2.0/?method=user.getRecentTracks&user={Uri.EscapeDataString(user.Trim())}&api_key={Uri.EscapeDataString(apiKey.Trim())}&limit=200&page={page}&format=json";
                var resp = await HttpHelper.Client.GetAsync(url);
                if ((int)resp.StatusCode == 429) { await Task.Delay(2500); page--; continue; }
                if (!resp.IsSuccessStatusCode) break;
                var json = await resp.Content.ReadAsStringAsync();
                using var doc = JsonDocument.Parse(json);
                if (!doc.RootElement.TryGetProperty("recenttracks", out var rt)) break;
                if (rt.TryGetProperty("@attr", out var rootAttr) && rootAttr.TryGetProperty("totalPages", out var tpEl) &&
                    int.TryParse(tpEl.GetString(), out int tp) && tp > 0)
                    totalPages = maxPages > 0 ? Math.Min(maxPages, tp) : tp;

                if (!rt.TryGetProperty("track", out var tracks) || tracks.ValueKind != JsonValueKind.Array) break;
                int pageCount = 0;
                foreach (var tr in tracks.EnumerateArray())
                {
                    if (tr.TryGetProperty("@attr", out var attr) && attr.TryGetProperty("nowplaying", out _)) continue;
                    var name = tr.TryGetProperty("name", out var nEl) ? (nEl.GetString() ?? "") : "";
                    var artist = tr.TryGetProperty("artist", out var aEl) ? (aEl.ValueKind == JsonValueKind.Object && aEl.TryGetProperty("#text", out var at) ? (at.GetString() ?? "") : (aEl.GetString() ?? "")) : "";
                    var album = tr.TryGetProperty("album", out var alEl) && alEl.TryGetProperty("#text", out var alt) ? (alt.GetString() ?? "") : "";
                    long ts = tr.TryGetProperty("date", out var dEl) && dEl.TryGetProperty("uts", out var uts) && long.TryParse(uts.GetString(), out var uVal) ? uVal : 0;
                    if (string.IsNullOrWhiteSpace(name) || ts <= 0) continue;
                    list.Add(new ListeningEvent
                    {
                        TrackId = $"import:{artist}:{name}",
                        TrackName = name,
                        ArtistName = artist,
                        AlbumName = album,
                        StartedAtUnix = ts,
                        PlayedMs = 210_000,
                        Source = "lastfm-import"
                    });
                    pageCount++;
                }
                if (pageCount < 200) break;
                await Task.Delay(260);
            }
            var (added, dups) = MergeImportedEvents(list, "lastfm-import");
            return (added, dups, "");
        }
        catch (Exception ex) { return (0, 0, ex.Message); }
    }

    public async Task<(int Added, int Duplicates, string Error)> ImportListenBrainzHistoryAsync(string user, string? token = null, int maxPages = 0)
    {
        if (string.IsNullOrWhiteSpace(user)) return (0, 0, "ListenBrainz username is required");
        var list = new List<ListeningEvent>();
        try
        {
            long? maxTs = null;
            int limit = maxPages > 0 ? maxPages : 500; // unbounded practical ceiling (500k listens)
            for (int page = 0; page < limit; page++)
            {
                var url = $"https://api.listenbrainz.org/1/user/{Uri.EscapeDataString(user.Trim())}/listens?count=1000" + (maxTs.HasValue ? $"&max_ts={maxTs.Value}" : "");
                using var req = new HttpRequestMessage(HttpMethod.Get, url);
                if (!string.IsNullOrWhiteSpace(token)) req.Headers.Add("Authorization", $"Token {token}");
                var resp = await HttpHelper.Client.SendAsync(req);
                if ((int)resp.StatusCode == 429)
                {
                    int waitSec = resp.Headers.TryGetValues("X-RateLimit-Reset-In", out var rVals) && int.TryParse(rVals.FirstOrDefault(), out var sec) ? Math.Clamp(sec, 1, 15) : 3;
                    await Task.Delay(waitSec * 1000);
                    page--;
                    continue;
                }
                if (!resp.IsSuccessStatusCode) break;
                var json = await resp.Content.ReadAsStringAsync();
                using var doc = JsonDocument.Parse(json);
                if (!doc.RootElement.TryGetProperty("payload", out var pay) || !pay.TryGetProperty("listens", out var listens)) break;
                int count = 0;
                long oldest = long.MaxValue;
                foreach (var item in listens.EnumerateArray())
                {
                    long ts = item.TryGetProperty("listened_at", out var la) ? la.GetInt64() : 0;
                    if (ts <= 0) continue;
                    oldest = Math.Min(oldest, ts);
                    var meta = item.GetProperty("track_metadata");
                    var tn = meta.TryGetProperty("track_name", out var tEl) ? (tEl.GetString() ?? "") : "";
                    var an = meta.TryGetProperty("artist_name", out var aEl) ? (aEl.GetString() ?? "") : "";
                    var al = meta.TryGetProperty("release_name", out var rEl) ? (rEl.GetString() ?? "") : "";
                    if (string.IsNullOrWhiteSpace(tn)) continue;
                    list.Add(new ListeningEvent
                    {
                        TrackId = $"import:{an}:{tn}",
                        TrackName = tn,
                        ArtistName = an,
                        AlbumName = al,
                        StartedAtUnix = ts,
                        PlayedMs = 210_000,
                        Source = "listenbrainz-import"
                    });
                    count++;
                }
                if (count < 1000 || oldest == long.MaxValue) break;
                maxTs = oldest;
                int delayMs = 250;
                if (resp.Headers.TryGetValues("X-RateLimit-Remaining", out var remV) && int.TryParse(remV.FirstOrDefault(), out int rem) && rem <= 1 &&
                    resp.Headers.TryGetValues("X-RateLimit-Reset-In", out var rstV) && int.TryParse(rstV.FirstOrDefault(), out int rst))
                    delayMs = Math.Clamp(rst * 1000, 250, 10_000);
                await Task.Delay(delayMs);
            }
            var (added, dups) = MergeImportedEvents(list, "listenbrainz-import");
            return (added, dups, "");
        }
        catch (Exception ex) { return (0, 0, ex.Message); }
    }

    private (int Added, int Duplicates) MergeImportedEvents(List<ListeningEvent> incoming, string source)
    {
        if (incoming.Count == 0) return (0, 0);
        var existingBySong = Events
            .GroupBy(e => $"{e.TrackName.Trim().ToLowerInvariant()}|{e.ArtistName.Split(',')[0].Trim().ToLowerInvariant()}")
            .ToDictionary(g => g.Key, g => g.Select(x => (Start: x.StartedAtUnix, End: x.StartedAtUnix + x.PlayedMs / 1000)).ToList());

        int added = 0, dups = 0;
        foreach (var ev in incoming)
        {
            var key = $"{ev.TrackName.Trim().ToLowerInvariant()}|{ev.ArtistName.Split(',')[0].Trim().ToLowerInvariant()}";
            long evEnd = ev.StartedAtUnix + ev.PlayedMs / 1000;
            bool isDup = false;
            if (existingBySong.TryGetValue(key, out var list))
            {
                foreach (var ex in list)
                {
                    if (Math.Abs(ex.Start - ev.StartedAtUnix) <= 90 || Math.Abs(ex.End - evEnd) <= 60)
                    {
                        isDup = true;
                        break;
                    }
                }
            }
            else
            {
                existingBySong[key] = list = [];
            }
            if (isDup) { dups++; continue; }
            ev.Source = source;
            Events.Add(ev);
            list.Add((ev.StartedAtUnix, evEnd));
            added++;
        }

        if (added > 0)
        {
            Events.Sort((a, b) => a.StartedAtUnix.CompareTo(b.StartedAtUnix));
            SaveBySource(source);
            OnChanged?.Invoke();
        }
        return (added, dups);
    }
}
