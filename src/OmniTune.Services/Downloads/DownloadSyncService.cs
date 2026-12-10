using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Threading.Tasks;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Core.Storage;

namespace OmniTune.Services.Downloads;

public enum SyncRuleKind { Liked, Playlist, Album }

public sealed class SyncExcludedTrack
{
    public string Id { get; set; } = "";
    public string Name { get; set; } = "";
    public string Artists { get; set; } = "";
    public long ExcludedAt { get; set; }
}

public sealed class SyncRule
{
    public string Id { get; set; } = "";
    public SyncRuleKind Kind { get; set; } = SyncRuleKind.Playlist;
    public string Name { get; set; } = "";
    public List<MediaImage> Images { get; set; } = [];
    public long AddedAt { get; set; }
    public long LastSync { get; set; }
    public List<string> TrackIds { get; set; } = [];
    public List<SyncExcludedTrack> Excluded { get; set; } = [];
    public string Account { get; set; } = "";
    public int Failures { get; set; }
    public string Error { get; set; } = "";
}

public sealed class SyncAttempt
{
    public int Count { get; set; }
    public long LastAt { get; set; }
}

public sealed class SyncStateFile
{
    public List<SyncRule> Rules { get; set; } = [];
    public Dictionary<string, SyncAttempt> Attempts { get; set; } = new(StringComparer.Ordinal);
}

public sealed class DownloadSyncService
{
    private const int MaxRetryAttempts = 3;
    private readonly DownloadService _downloads;
    private readonly object _lock = new();
    private SyncStateFile _state;

    public event Action? OnChanged;

    public DownloadSyncService(DownloadService downloads)
    {
        _downloads = downloads;
        _state = SafeStorage.ReadJson<SyncStateFile>(AppPaths.SyncRulesFile);
        _state.Rules ??= [];
        _state.Attempts ??= new(StringComparer.Ordinal);

        // Migrate any legacy AppSettings.SyncedCollectionIds that aren't in sync.json yet
        foreach (var id in AppSettings.Current.SyncedCollectionIds)
        {
            if (_state.Rules.All(r => r.Id != id))
            {
                _state.Rules.Add(new SyncRule
                {
                    Id = id,
                    Kind = id == "liked" || id == "spotify:collection:tracks" ? SyncRuleKind.Liked
                        : id.Contains("album", StringComparison.OrdinalIgnoreCase) ? SyncRuleKind.Album : SyncRuleKind.Playlist,
                    Name = id == "liked" ? "Liked Songs" : id,
                    AddedAt = DateTimeOffset.UtcNow.ToUnixTimeSeconds()
                });
            }
        }
    }

    public IReadOnlyList<SyncRule> Rules { get { lock (_lock) return _state.Rules.ToList(); } }

    public bool IsSynced(string ruleId) { lock (_lock) return _state.Rules.Any(r => r.Id == ruleId); }

    public bool IsWanted(string trackId)
    {
        lock (_lock)
        {
            foreach (var r in _state.Rules)
                if (r.TrackIds.Contains(trackId) && r.Excluded.All(e => e.Id != trackId)) return true;
            return false;
        }
    }

    public bool IsExcludedAnywhere(string trackId)
    {
        lock (_lock) return _state.Rules.Any(r => r.Excluded.Any(e => e.Id == trackId));
    }

    public void EnableRule(string id, SyncRuleKind kind, string name, List<MediaImage>? images, IEnumerable<Track> tracks, string account = "")
    {
        var list = tracks.Where(Downloadable).ToList();
        lock (_lock)
        {
            var r = _state.Rules.FirstOrDefault(x => x.Id == id);
            if (r == null)
            {
                r = new SyncRule { Id = id, Kind = kind, AddedAt = DateTimeOffset.UtcNow.ToUnixTimeSeconds() };
                _state.Rules.Add(r);
            }
            r.Name = string.IsNullOrEmpty(name) ? id : name;
            if (images is { Count: > 0 }) r.Images = [.. images];
            if (!string.IsNullOrEmpty(account)) r.Account = account;
            r.LastSync = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
            r.TrackIds = list.Where(t => r.Excluded.All(e => e.Id != t.Id)).Select(t => t.Id).Distinct().ToList();

            if (!AppSettings.Current.SyncedCollectionIds.Contains(id))
            {
                AppSettings.Current.SyncedCollectionIds.Add(id);
                AppSettings.Current.MarkDirty();
            }
            SaveLocked();
        }
        QueueMissingTracks(list);
        OnChanged?.Invoke();
    }

    public void DisableRule(string id, bool deleteDownloadedFiles)
    {
        List<string> removedRuleIds;
        lock (_lock)
        {
            var r = _state.Rules.FirstOrDefault(x => x.Id == id);
            removedRuleIds = r?.TrackIds.ToList() ?? [];
            _state.Rules.RemoveAll(x => x.Id == id);
            AppSettings.Current.SyncedCollectionIds.Remove(id);
            AppSettings.Current.MarkDirty();
            SaveLocked();
        }

        if (deleteDownloadedFiles)
        {
            foreach (var tid in removedRuleIds)
            {
                if (!IsWanted(tid))
                    _downloads.RemoveSyncOnlyIfUnused(tid);
            }
        }
        else
        {
            _downloads.KeepAsManual(removedRuleIds);
        }
        OnChanged?.Invoke();
    }

    public void ExcludeTrack(Track track)
    {
        bool any = false;
        lock (_lock)
        {
            foreach (var r in _state.Rules)
            {
                if (r.TrackIds.Remove(track.Id) || r.Excluded.All(e => e.Id != track.Id))
                {
                    if (r.Excluded.All(e => e.Id != track.Id))
                    {
                        r.Excluded.Add(new SyncExcludedTrack
                        {
                            Id = track.Id,
                            Name = track.Name,
                            Artists = track.ArtistLine,
                            ExcludedAt = DateTimeOffset.UtcNow.ToUnixTimeSeconds()
                        });
                    }
                    any = true;
                }
            }
            if (any) SaveLocked();
        }
        if (!IsWanted(track.Id))
            _downloads.RemoveSyncOnlyIfUnused(track.Id);
        if (any) OnChanged?.Invoke();
    }

    public void IncludeTrack(string ruleId, string trackId)
    {
        lock (_lock)
        {
            var r = _state.Rules.FirstOrDefault(x => x.Id == ruleId);
            if (r == null) return;
            r.Excluded.RemoveAll(e => e.Id == trackId);
            SaveLocked();
        }
        OnChanged?.Invoke();
    }

    public void RetryFailed(string? ruleId = null)
    {
        lock (_lock)
        {
            if (string.IsNullOrEmpty(ruleId)) _state.Attempts.Clear();
            else
            {
                var r = _state.Rules.FirstOrDefault(x => x.Id == ruleId);
                if (r != null)
                    foreach (var tid in r.TrackIds) _state.Attempts.Remove(tid);
            }
            SaveLocked();
        }
        foreach (var item in _downloads.Items.Where(i => i.Synced && i.Status == "Failed").ToList())
            _downloads.RetryDownload(item.Track.Id);
        OnChanged?.Invoke();
    }

    public static bool IsMeteredConnection()
    {
        try
        {
            var profile = Windows.Networking.Connectivity.NetworkInformation.GetInternetConnectionProfile();
            var cost = profile?.GetConnectionCost();
            if (cost == null) return false;
            return cost.NetworkCostType is Windows.Networking.Connectivity.NetworkCostType.Fixed
                or Windows.Networking.Connectivity.NetworkCostType.Variable
                || cost.OverDataLimit
                || cost.Roaming;
        }
        catch { return false; }
    }

    public async Task RunSyncPassAsync(Func<SyncRule, Task<List<Track>?>> listTracksAsync)
    {
        if (AppSettings.Current.SyncPaused) return;
        if (!AppSettings.Current.SyncOnMetered && IsMeteredConnection()) return;
        List<SyncRule> rulesCopy;
        lock (_lock) rulesCopy = _state.Rules.ToList();
        if (rulesCopy.Count == 0) return;

        foreach (var r in rulesCopy)
        {
            if (AppSettings.Current.SyncPaused) break;
            try
            {
                var tracks = await listTracksAsync(r);
                if (tracks == null) continue;
                var valid = tracks.Where(Downloadable).ToList();
                // Protect against sudden empty API glitches wiping downloaded files
                if (valid.Count == 0 && r.TrackIds.Count > 0) continue;

                lock (_lock)
                {
                    var live = _state.Rules.FirstOrDefault(x => x.Id == r.Id);
                    if (live != null)
                    {
                        live.LastSync = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
                        live.Failures = 0;
                        live.Error = "";
                        live.TrackIds = valid.Where(t => live.Excluded.All(e => e.Id != t.Id)).Select(t => t.Id).Distinct().ToList();
                    }
                    SaveLocked();
                }
                QueueMissingTracks(valid);
            }
            catch (Exception ex)
            {
                lock (_lock)
                {
                    var live = _state.Rules.FirstOrDefault(x => x.Id == r.Id);
                    if (live != null) { live.Failures++; live.Error = ex.Message; }
                    SaveLocked();
                }
            }
        }

        if (AppSettings.Current.SyncRemoveDropped)
        {
            var syncedItems = _downloads.Items.Where(i => i.Synced).Select(i => i.Track.Id).ToList();
            foreach (var tid in syncedItems)
                if (!IsWanted(tid)) _downloads.RemoveSyncOnlyIfUnused(tid);
        }
        OnChanged?.Invoke();
    }

    private void QueueMissingTracks(IEnumerable<Track> tracks)
    {
        if (AppSettings.Current.SyncPaused) return;
        long capBytes = AppSettings.Current.SyncCapGb > 0 ? AppSettings.Current.SyncCapGb * 1024L * 1024L * 1024L : 0;
        long usedBytes = TotalSyncedBytes();

        var toQueue = new List<Track>();
        foreach (var t in tracks)
        {
            if (!Downloadable(t) || !IsWanted(t.Id)) continue;
            if (_downloads.GetDownloadedPath(t.Id) != null) continue;
            if (_downloads.Items.Any(i => i.Track.Id == t.Id && i.Status is "Queued" or "Downloading")) continue;
            if (IsRetryBlocked(t.Id)) continue;

            long est = EstimateBytes(t.DurationMs, AppSettings.Current.DownloadMp3Kbps);
            if (capBytes > 0 && usedBytes + est > capBytes) break;
            usedBytes += est;
            toQueue.Add(t);
        }
        if (toQueue.Count > 0)
            _downloads.QueueSyncedBatch(toQueue);
    }

    private bool IsRetryBlocked(string trackId)
    {
        lock (_lock)
        {
            if (!_state.Attempts.TryGetValue(trackId, out var a)) return false;
            if (a.Count >= MaxRetryAttempts) return true;
            long waitSec = a.Count <= 1 ? 3600 : 6 * 3600;
            return DateTimeOffset.UtcNow.ToUnixTimeSeconds() - a.LastAt < waitSec;
        }
    }

    public long TotalSyncedBytes()
    {
        long sum = 0;
        foreach (var item in _downloads.Items)
        {
            if (!item.Synced || item.Status != "Completed" || string.IsNullOrEmpty(item.OutputPath)) continue;
            try { if (File.Exists(item.OutputPath)) sum += new FileInfo(item.OutputPath).Length; } catch { }
        }
        return sum;
    }

    public static bool Downloadable(Track t) =>
        !string.IsNullOrEmpty(t.Id) && !t.IsRadio && !t.IsPodcast && string.IsNullOrEmpty(t.LocalPath);

    public static long EstimateBytes(int durationMs, int kbps)
    {
        long secs = Math.Max(30, durationMs > 0 ? durationMs / 1000 : 210);
        int rate = kbps > 0 ? kbps : 128;
        return secs * rate * 1000L / 8L + 150_000L;
    }

    private void SaveLocked() => SafeStorage.WriteJson(AppPaths.SyncRulesFile, _state);
}
