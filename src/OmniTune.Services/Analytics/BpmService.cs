using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Threading;
using System.Threading.Tasks;
using OmniTune.Audio;
using OmniTune.Audio.Dsp;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Core.Storage;

namespace OmniTune.Services.Analytics;

public sealed class BpmStoreEntry
{
    public string TrackId { get; set; } = "";
    public double Bpm { get; set; }
    public string MusicalKey { get; set; } = "";
    public string CamelotKey { get; set; } = "";
    public double Energy { get; set; } = 0.5;
    public string Source { get; set; } = "analysis"; // "tag" | "analysis" (Tag > Analysis)
    public long UpdatedAtUnix { get; set; }
}

/// <summary>
/// Persistent `bpm.json` BPM/Key/Energy store with Tag > Analysis priority,
/// background file/cache analysis queue, and on-demand streaming playlist analyzer (`AnalyseNow`).
/// </summary>
public sealed class BpmService
{
    public static BpmService Current { get; } = new();

    private readonly object _sync = new();
    private readonly Dictionary<string, BpmStoreEntry> _entries = new(StringComparer.Ordinal);
    private readonly SemaphoreSlim _workerGate = new(2, 2);

    public event Action? OnStoreChanged;

    private BpmService()
    {
        Load();
    }

    public int Count { get { lock (_sync) return _entries.Count; } }

    public BpmStoreEntry? Get(string trackId)
    {
        if (string.IsNullOrEmpty(trackId)) return null;
        lock (_sync) return _entries.TryGetValue(trackId, out var e) ? e : null;
    }

    public void HydrateTrack(Track t)
    {
        if (t == null || string.IsNullOrEmpty(t.Id)) return;
        BpmStoreEntry? e;
        lock (_sync) _entries.TryGetValue(t.Id, out e);
        if (e == null) return;

        // Tag metadata always wins over analysis
        if (t.Bpm is null or <= 0 && e.Bpm > 0) t.Bpm = e.Bpm;
        if (string.IsNullOrWhiteSpace(t.MusicalKey) && !string.IsNullOrWhiteSpace(e.MusicalKey)) t.MusicalKey = e.MusicalKey;
        if (string.IsNullOrWhiteSpace(t.CamelotKey) && !string.IsNullOrWhiteSpace(e.CamelotKey)) t.CamelotKey = e.CamelotKey;
        if (t.Energy is null or <= 0 && e.Energy > 0) t.Energy = e.Energy;
    }

    public void HydrateTracks(IEnumerable<Track> tracks)
    {
        foreach (var t in tracks) HydrateTrack(t);
    }

    public void Upsert(string trackId, double bpm, string musicalKey, string camelotKey, double energy, string source)
    {
        if (string.IsNullOrEmpty(trackId)) return;
        lock (_sync)
        {
            if (_entries.TryGetValue(trackId, out var existing) &&
                existing.Source == "tag" && source != "tag")
                return; // Tag > Analysis priority rule

            _entries[trackId] = new BpmStoreEntry
            {
                TrackId = trackId,
                Bpm = bpm,
                MusicalKey = musicalKey,
                CamelotKey = camelotKey,
                Energy = energy,
                Source = source,
                UpdatedAtUnix = DateTimeOffset.UtcNow.ToUnixTimeSeconds()
            };
        }
        Save();
        OnStoreChanged?.Invoke();
    }

    public void AnalyzeLocalFileInBackground(Track track, string localPath)
    {
        if (!AppSettings.Current.BpmAnalysis || string.IsNullOrEmpty(localPath) || !File.Exists(localPath)) return;
        if (track.Bpm is > 0 && !string.IsNullOrWhiteSpace(track.CamelotKey)) return;

        HydrateTrack(track);
        if (track.Bpm is > 0 && !string.IsNullOrWhiteSpace(track.CamelotKey)) return;

        _ = Task.Run(async () =>
        {
            await _workerGate.WaitAsync();
            try
            {
                var (bpm, key, camelot, energy) = BpmKeyAnalyzer.AnalyzeFile(localPath);
                if (bpm > 0)
                {
                    if (track.Bpm is null or <= 0) track.Bpm = bpm;
                    if (string.IsNullOrWhiteSpace(track.MusicalKey)) track.MusicalKey = key;
                    if (string.IsNullOrWhiteSpace(track.CamelotKey)) track.CamelotKey = camelot;
                    if (track.Energy is null or <= 0) track.Energy = energy;
                    Upsert(track.Id, bpm, key, camelot, energy, "analysis");
                }
            }
            catch { }
            finally { _workerGate.Release(); }
        });
    }

    /// <summary>
    /// On-demand streaming analyzer ("Analyse now"): analyzes every missing track in a playlist/queue
    /// from local path, AudioCache, or streaming resolver before SmartOrder sorting.
    /// </summary>
    public async Task<int> AnalysePlaylistNowAsync(
        IList<Track> tracks,
        IStreamResolver? resolver,
        Action<int, int>? onProgress = null,
        CancellationToken ct = default)
    {
        HydrateTracks(tracks);
        var todo = tracks.Where(t => !(t.Bpm is > 0 && !string.IsNullOrWhiteSpace(t.CamelotKey))).ToList();
        int total = todo.Count;
        int done = 0;
        onProgress?.Invoke(0, total);
        if (total == 0) return 0;

        int analyzed = 0;
        foreach (var t in todo)
        {
            if (ct.IsCancellationRequested) break;
            try
            {
                string? fileToScan = !string.IsNullOrEmpty(t.LocalPath) && File.Exists(t.LocalPath)
                    ? t.LocalPath
                    : (!string.IsNullOrEmpty(t.VideoId) ? AudioCache.TryGet(t.VideoId) : null);

                string? tempFile = null;
                if (fileToScan == null && resolver != null)
                {
                    var res = await resolver.ResolveAudioStreamAsync(t, AudioQuality.Normal, ct);
                    if (res != null && !string.IsNullOrEmpty(res.Value.Url))
                    {
                        var ext = res.Value.MimeType.Contains("webm", StringComparison.OrdinalIgnoreCase) ? ".webm"
                            : res.Value.MimeType.Contains("ogg", StringComparison.OrdinalIgnoreCase) ? ".ogg"
                            : ".m4a";
                        tempFile = Path.Combine(Path.GetTempPath(), $"OmniTune-bpm-{Guid.NewGuid():N}{ext}");
                        await AudioEngine.DownloadStreamAsync(res.Value.Url, tempFile, null, ct);
                        fileToScan = tempFile;
                        if (!string.IsNullOrEmpty(res.Value.Match.VideoId))
                        {
                            t.VideoId = res.Value.Match.VideoId;
                            AudioCache.StoreFromFile(t.VideoId, tempFile, res.Value.Match.Itag,
                                AudioCache.BuildQualityProfile(res.Value.Match.Codec, AudioQuality.Normal),
                                t.DurationMs, res.Value.Match.LoudnessDb);
                        }
                    }
                }

                if (!string.IsNullOrEmpty(fileToScan) && File.Exists(fileToScan))
                {
                    var (bpm, key, camelot, energy) = await Task.Run(() => BpmKeyAnalyzer.AnalyzeFile(fileToScan), ct);
                    if (bpm > 0)
                    {
                        t.Bpm ??= bpm;
                        if (string.IsNullOrWhiteSpace(t.MusicalKey)) t.MusicalKey = key;
                        if (string.IsNullOrWhiteSpace(t.CamelotKey)) t.CamelotKey = camelot;
                        t.Energy ??= energy;
                        Upsert(t.Id, bpm, key, camelot, energy, "analysis");
                        analyzed++;
                    }
                }

                if (tempFile != null)
                    try { if (File.Exists(tempFile)) File.Delete(tempFile); } catch { }
            }
            catch (OperationCanceledException) { break; }
            catch { }
            finally
            {
                done++;
                onProgress?.Invoke(done, total);
            }
        }
        return analyzed;
    }

    private void Load()
    {
        lock (_sync)
        {
            var list = SafeStorage.ReadJson<List<BpmStoreEntry>>(AppPaths.BpmStoreFile);
            foreach (var e in list)
            {
                if (!string.IsNullOrEmpty(e.TrackId))
                    _entries[e.TrackId] = e;
            }
        }
    }

    private void Save()
    {
        List<BpmStoreEntry> snapshot;
        lock (_sync) snapshot = _entries.Values.ToList();
        SafeStorage.WriteJson(AppPaths.BpmStoreFile, snapshot);
    }
}
