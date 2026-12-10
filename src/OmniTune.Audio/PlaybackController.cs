using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Threading;
using System.Threading.Tasks;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Core.Storage;

namespace OmniTune.Audio;

public enum PlaybackStatus { Idle, Resolving, Buffering, Playing, Paused, Error }

public interface IStreamResolver
{
    Task<(string Url, string MimeType, YouTubeMatch Match)?> ResolveAudioStreamAsync(Track track, AudioQuality quality, CancellationToken ct);
    Task<List<Track>> GetRadioRecommendationsAsync(Track seed, CancellationToken ct);
    Task<List<(long StartMs, long EndMs)>> GetSkipSegmentsMsAsync(string videoId, long durationMs, CancellationToken ct)
        => Task.FromResult<List<(long StartMs, long EndMs)>>([]);
    void ForgetStream(string videoId) { }
}

public sealed class PlaybackController : IDisposable
{
    private readonly AudioEngine _engine;
    private readonly Random _rng = new();
    private ulong _tagCounter = 1;
    private ulong _activeTag;
    private CancellationTokenSource? _resolveCts;
    private CancellationTokenSource? _prefetchCts;
    private CancellationTokenSource? _previewCts;
    private ulong _previewTag;
    private ulong _prefetchForTag;
    private int _retryCount;
    private int _failStreak;
    private int _activeQueueIndex = 0;

    public List<NamedQueue> Queues { get; } = [];
    public NamedQueue ActiveQueue => Queues[_activeQueueIndex];
    public int ActiveQueueIndex => _activeQueueIndex;

    public PlaybackStatus Status { get; private set; } = PlaybackStatus.Idle;
    public YouTubeMatch? CurrentMatch { get; private set; }
    public string LastError { get; private set; } = "";
    public string LiveRadioTitle { get; private set; } = "";
    public bool IsPreviewing { get; private set; }
    public bool PreviewLoading { get; private set; }
    public Track? PreviewingTrack { get; private set; }
    public string PreviewContextLabel { get; private set; } = "";
    public long PreviewElapsedMs => _engine.PreviewElapsedMs;
    public long PreviewLimitMs => AudioEngine.PreviewLimitMs;

    private float _preMuteVolume = 0.7f;

    public HashSet<string> BlacklistedTrackIds { get; } = [];
    public HashSet<string> BlacklistedArtistIds { get; } = [];
    public Dictionary<string, long> SnoozedUntilUnix { get; } = []; // trackId -> unix sec
    public List<SnoozeEntry> SnoozedEntries { get; } = [];
    public string ActiveAccountId { get; set; } = "";

    public IStreamResolver? Resolver { get; set; }
    public Func<string, string?>? LocalDownloadLookup { get; set; }
    public Func<Track, (bool VoiceBoost, bool TrimSilence)>? PodcastSpeechLookup { get; set; }
    public Func<Track, bool>? ExternalSkipCheck { get; set; }
    public Func<Track, bool>? ExternalAutoPickExclude { get; set; }

    public event Action? OnChanged;
    public event Action<Track>? OnTrackChanged;
    public event Action<string>? OnErrorToast;

    public AudioEngine Engine => _engine;

    public PlaybackController(AudioEngine engine)
    {
        _engine = engine;
        _engine.OnStateChanged += HandleEngineState;
        _engine.OnTrackEnded += HandleTrackEnded;
        _engine.OnError += HandleEngineError;
        _engine.OnExclusiveFallback += (reason, msg) =>
        {
            string desc = reason switch
            {
                ExclusiveFallbackReason.Busy => "another app is holding the audio device",
                ExclusiveFallbackReason.NotAllowed => "exclusive mode is disabled in Windows Sound settings",
                ExclusiveFallbackReason.Format => "device rejected exclusive hardware format",
                _ => msg
            };
            OnErrorToast?.Invoke($"WASAPI Exclusive fallback to Shared ({reason}): {desc}");
        };
        _engine.OnLiveTitleChanged += (title, tag) =>
        {
            if (tag == _activeTag)
            {
                LiveRadioTitle = title;
                OnChanged?.Invoke();
            }
        };
        _engine.OnPreviewStateChanged += (st, tag) =>
        {
            if (tag != 0 && tag != _previewTag) return;
            PreviewLoading = st == AudioEngineState.Loading;
            IsPreviewing = st is AudioEngineState.Loading or AudioEngineState.Playing;
            if (!IsPreviewing)
            {
                _previewCts?.Cancel();
                PreviewingTrack = null;
                PreviewContextLabel = "";
            }
            if (st == AudioEngineState.Error)
                OnErrorToast?.Invoke(I18n.Tr("Önizleme açılamadı"));
            OnChanged?.Invoke();
        };

        LoadPersistedState();
        if (Queues.Count == 0)
            Queues.Add(new NamedQueue { Name = "Main Queue" });
    }

    public Track? CurrentTrack
    {
        get
        {
            var q = ActiveQueue;
            if (q.CurrentOrderIndex < 0 || q.CurrentOrderIndex >= q.Order.Count) return null;
            int idx = q.Order[q.CurrentOrderIndex];
            return idx >= 0 && idx < q.Items.Count ? q.Items[idx] : null;
        }
    }

    public float Volume
    {
        get => _engine.Volume;
        set
        {
            _engine.Volume = value;
            AppSettings.Current.Volume = _engine.Volume;
            AppSettings.Current.MarkDirty();
            OnChanged?.Invoke();
        }
    }

    public bool Shuffle => ActiveQueue.Shuffle;
    public bool IsSmartShuffle => ActiveQueue.Shuffle && AppSettings.Current.SmartShuffle;
    public RepeatMode Repeat => Enum.TryParse<RepeatMode>(ActiveQueue.Repeat, out var r) ? r : RepeatMode.Off;

    public float Speed
    {
        get => CurrentTrack?.IsPodcast == true ? AppSettings.Current.PodcastSpeed : AppSettings.Current.MusicSpeed;
        set
        {
            var clamped = Math.Clamp(value, 0.5f, 2.0f);
            if (CurrentTrack?.IsPodcast == true) AppSettings.Current.PodcastSpeed = clamped;
            else AppSettings.Current.MusicSpeed = clamped;
            AppSettings.Current.MarkDirty();
            _engine.SetSpeed(clamped);
            OnChanged?.Invoke();
        }
    }

    public AudioEngine.AudioClock GetClock() => _engine.GetClock();
    public long PositionMs => _engine.PositionMs;
    public long DurationMs => _engine.DurationMs > 0 ? _engine.DurationMs : (CurrentTrack?.DurationMs ?? 0);
    public float BufferFraction => _engine.BufferFraction;
    public void ApplySpeechOverrides(bool voiceBoost, bool trimSilence) => _engine.SetSpeechOverrides(voiceBoost, trimSilence);

    public bool IsSnoozed(Track t, out int daysLeft)
    {
        daysLeft = 0;
        long now = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
        if (SnoozedUntilUnix.TryGetValue(t.Id, out var u) && u > now)
        {
            daysLeft = (int)((u - now + 86399) / 86400);
            return true;
        }
        var tName = FoldSnoozeKey(t.Name);
        var tArtist = FoldSnoozeKey(t.Artists.FirstOrDefault()?.Name ?? "");
        if (string.IsNullOrEmpty(tName)) return false;

        foreach (var e in SnoozedEntries)
        {
            if (e.UntilUnix <= now) continue;
            if (!string.Equals(FoldSnoozeKey(e.Name), tName, StringComparison.Ordinal)) continue;
            if (!string.Equals(FoldSnoozeKey(e.FirstArtist), tArtist, StringComparison.Ordinal)) continue;
            bool sameDur = e.DurationMs > 0 && t.DurationMs > 0 && Math.Abs(e.DurationMs - t.DurationMs) <= 3000;
            bool diffCat = CatalogOf(e.Id) != CatalogOf(t.Id);
            if (e.Id == t.Id || sameDur || (diffCat && (e.DurationMs == 0 || t.DurationMs == 0)))
            {
                daysLeft = (int)((e.UntilUnix - now + 86399) / 86400);
                return true;
            }
        }
        return false;
    }

    private static string FoldSnoozeKey(string s) => (s ?? "").Trim().ToLowerInvariant();
    private static string CatalogOf(string id) => id.StartsWith("spotify:", StringComparison.Ordinal) ? "sp"
        : id.StartsWith("yt:", StringComparison.Ordinal) ? "yt"
        : id.StartsWith("local:", StringComparison.Ordinal) ? "loc" : "oth";

    public bool ShouldSkip(Track t)
    {
        if (!t.Playable) return true;
        if (BlacklistedTrackIds.Contains(t.Id)) return true;
        if (t.Artists.Any(a => BlacklistedArtistIds.Contains(a.Id))) return true;
        if (IsSnoozed(t, out _)) return true;
        if (AppSettings.Current.SkipExplicit && t.ExplicitContent) return true;
        if (AppSettings.Current.AiFilter == "hide" && t.IsAiArtist) return true;
        if (ExternalSkipCheck?.Invoke(t) == true) return true;
        return false;
    }

    public void PlayContext(List<Track> tracks, int startIndex, PlayContext context)
    {
        if (tracks.Count == 0) return;
        var q = ActiveQueue;
        _failStreak = 0;
        _retryCount = 0;
        q.Items = tracks.Select(t => t.Clone(queued: false)).ToList();
        q.Context = context;
        q.Order = Enumerable.Range(0, q.Items.Count).ToList();

        if (startIndex < 0)
        {
            var candidates = q.Order.Where(i => !ShouldSkip(q.Items[i])).ToList();
            if (candidates.Count == 0)
            {
                OnErrorToast?.Invoke(I18n.Tr("Çalınabilir şarkı bulunamadı"));
                return;
            }
            startIndex = q.Shuffle ? candidates[_rng.Next(candidates.Count)] : candidates[0];
        }

        if (q.Shuffle)
        {
            var rest = q.Order.Where(i => i != startIndex).OrderBy(_ => _rng.Next()).ToList();
            rest.Insert(0, startIndex);
            q.Order = rest;
            q.CurrentOrderIndex = 0;
        }
        else
        {
            q.CurrentOrderIndex = q.Order.IndexOf(startIndex);
        }

        SaveQueues();
        _ = StartCurrentTrackAsync();
        if (IsSmartShuffle) _ = TopUpSmartShuffleAsync();
    }

    public void PlaySingle(Track track, PlayContext? context = null) =>
        PlayContext([track], 0, context ?? new PlayContext { Kind = "track", Id = track.Id, Name = track.Name });

    public void PlayNext(Track track)
    {
        var q = ActiveQueue;
        var cloned = track.Clone(queued: true);
        q.Items.Add(cloned);
        int newItemIdx = q.Items.Count - 1;
        int insertPos = Math.Clamp(q.CurrentOrderIndex + 1, 0, q.Order.Count);
        q.Order.Insert(insertPos, newItemIdx);
        if (q.CurrentOrderIndex < 0)
        {
            q.CurrentOrderIndex = 0;
            _ = StartCurrentTrackAsync();
        }
        SaveQueues();
        OnChanged?.Invoke();
    }

    public void Enqueue(IEnumerable<Track> tracks)
    {
        var q = ActiveQueue;
        bool wasEmpty = CurrentTrack == null;
        int insertAt = q.CurrentOrderIndex + 1;
        while (insertAt < q.Order.Count && q.Items[q.Order[insertAt]].Queued)
            insertAt++;

        foreach (var t in tracks)
        {
            q.Items.Add(t.Clone(queued: true));
            q.Order.Insert(insertAt++, q.Items.Count - 1);
        }
        if (wasEmpty && q.Order.Count > 0)
        {
            q.CurrentOrderIndex = 0;
            _ = StartCurrentTrackAsync();
        }
        SaveQueues();
        OnChanged?.Invoke();
    }

    public void JumpTo(int orderIndex)
    {
        var q = ActiveQueue;
        if (orderIndex < 0 || orderIndex >= q.Order.Count) return;
        q.CurrentOrderIndex = orderIndex;
        SaveQueues();
        _ = StartCurrentTrackAsync();
    }

    public void RemoveAt(int orderIndex)
    {
        var q = ActiveQueue;
        if (orderIndex < 0 || orderIndex >= q.Order.Count || orderIndex == q.CurrentOrderIndex) return;
        q.Order.RemoveAt(orderIndex);
        if (orderIndex < q.CurrentOrderIndex) q.CurrentOrderIndex--;
        SaveQueues();
        OnChanged?.Invoke();
    }

    public void MoveOrder(int fromOrderIdx, int toOrderIdx)
    {
        var q = ActiveQueue;
        if (fromOrderIdx == toOrderIdx || fromOrderIdx <= q.CurrentOrderIndex || toOrderIdx <= q.CurrentOrderIndex) return;
        if (fromOrderIdx < 0 || fromOrderIdx >= q.Order.Count || toOrderIdx < 0 || toOrderIdx >= q.Order.Count) return;
        int val = q.Order[fromOrderIdx];
        q.Order.RemoveAt(fromOrderIdx);
        q.Order.Insert(toOrderIdx, val);
        SaveQueues();
        OnChanged?.Invoke();
    }

    public void ClearUpcoming()
    {
        var q = ActiveQueue;
        if (q.CurrentOrderIndex >= 0 && q.CurrentOrderIndex + 1 < q.Order.Count)
        {
            q.Order.RemoveRange(q.CurrentOrderIndex + 1, q.Order.Count - (q.CurrentOrderIndex + 1));
            SaveQueues();
            OnChanged?.Invoke();
        }
    }

    public (List<int> Order, int CurrentPos) CaptureOrderSnapshot() => ([.. ActiveQueue.Order], ActiveQueue.CurrentOrderIndex);

    public void RestoreOrderSnapshot(List<int> order, int pos)
    {
        var q = ActiveQueue;
        q.Order = [.. order];
        q.CurrentOrderIndex = pos;
        SaveQueues();
        OnChanged?.Invoke();
    }

    public void Play()
    {
        _engine.NotifyUserChangedPlayback();
        if (Status == PlaybackStatus.Paused)
            _engine.Play();
        else if (CurrentTrack != null && Status is not (PlaybackStatus.Playing or PlaybackStatus.Buffering or PlaybackStatus.Resolving))
            _ = StartCurrentTrackAsync();
    }

    public void Pause()
    {
        _engine.NotifyUserChangedPlayback();
        if (Status is PlaybackStatus.Resolving)
        {
            _resolveCts?.Cancel();
            Status = PlaybackStatus.Paused;
            OnChanged?.Invoke();
            return;
        }
        if (Status is PlaybackStatus.Playing or PlaybackStatus.Buffering)
            _engine.Pause();
    }

    public void TogglePause()
    {
        if (Status is PlaybackStatus.Playing or PlaybackStatus.Buffering)
            Pause();
        else
            Play();
    }

    public void Next()
    {
        _failStreak = 0;
        _retryCount = 0;
        AdvanceInternal(userInitiated: true);
    }

    private void AdvanceInternal(bool userInitiated)
    {
        var q = ActiveQueue;
        if (q.Order.Count == 0) return;

        if (!userInitiated && Repeat == RepeatMode.One)
        {
            _ = StartCurrentTrackAsync();
            return;
        }

        int nextPos = q.CurrentOrderIndex + 1;
        while (nextPos < q.Order.Count && ShouldSkip(q.Items[q.Order[nextPos]]))
            nextPos++;

        if (nextPos >= q.Order.Count)
        {
            if (Repeat == RepeatMode.All)
            {
                int first = Enumerable.Range(0, q.Order.Count).FirstOrDefault(i => !ShouldSkip(q.Items[q.Order[i]]), -1);
                if (first < 0)
                {
                    _engine.Stop();
                    Status = PlaybackStatus.Idle;
                    OnChanged?.Invoke();
                    return;
                }
                q.CurrentOrderIndex = first;
                _ = StartCurrentTrackAsync();
            }
            else if (AppSettings.Current.EndlessPlayback && CurrentTrack != null && Resolver != null)
            {
                _ = AppendEndlessAndAdvanceAsync(CurrentTrack);
            }
            else
            {
                _engine.Stop();
                Status = PlaybackStatus.Idle;
                OnChanged?.Invoke();
            }
            return;
        }
        q.CurrentOrderIndex = nextPos;
        SaveQueues();
        _ = StartCurrentTrackAsync();
        if (IsSmartShuffle) _ = TopUpSmartShuffleAsync();
    }

    private async Task AppendEndlessAndAdvanceAsync(Track seed)
    {
        try
        {
            if (Resolver == null) return;
            var recs = await Resolver.GetRadioRecommendationsAsync(seed, CancellationToken.None);
            if (recs.Count > 0)
            {
                var q = ActiveQueue;
                int start = q.Order.Count;
                foreach (var r in recs)
                {
                    if (ExternalAutoPickExclude?.Invoke(r) == true || ShouldSkip(r)) continue;
                    r.Recommended = true;
                    q.Items.Add(r);
                    q.Order.Add(q.Items.Count - 1);
                }
                q.CurrentOrderIndex = start;
                SaveQueues();
                await StartCurrentTrackAsync();
                return;
            }
        }
        catch { }
        _engine.Stop();
        Status = PlaybackStatus.Idle;
        OnChanged?.Invoke();
    }

    public void Previous()
    {
        _failStreak = 0;
        _retryCount = 0;
        if (PositionMs > 3000)
        {
            _engine.Seek(0);
            OnChanged?.Invoke();
            return;
        }
        var q = ActiveQueue;
        if (q.CurrentOrderIndex > 0)
        {
            q.CurrentOrderIndex--;
            SaveQueues();
            _ = StartCurrentTrackAsync();
        }
        else
        {
            _engine.Seek(0);
        }
    }

    public void Seek(long ms)
    {
        _engine.Seek(ms);
        OnChanged?.Invoke();
    }

    public void SeekRelative(long deltaMs)
    {
        long target = Math.Clamp(PositionMs + deltaMs, 0, Math.Max(0, DurationMs));
        Seek(target);
    }

    public void AdjustVolume(float delta) => Volume = Math.Clamp(Volume + delta, 0f, 1f);

    public void ToggleMute()
    {
        if (Volume > 0.001f)
        {
            _preMuteVolume = Volume;
            Volume = 0f;
        }
        else
        {
            Volume = _preMuteVolume > 0.05f ? _preMuteVolume : 0.7f;
        }
    }

    public void StepSpeed(float delta) => Speed = Speed + delta;
    public void ResetSpeed() => Speed = 1.0f;

    public void TogglePlainShuffle()
    {
        var q = ActiveQueue;
        q.Shuffle = !q.Shuffle;
        AppSettings.Current.Shuffle = q.Shuffle;
        if (!q.Shuffle)
        {
            AppSettings.Current.SmartShuffle = false;
            DropUpcomingRecommendations();
        }
        AppSettings.Current.MarkDirty();
        ReorderQueueForShuffleState(q);
    }

    public void ToggleSmartShuffle()
    {
        var q = ActiveQueue;
        bool enable = !(q.Shuffle && AppSettings.Current.SmartShuffle);
        q.Shuffle = enable || q.Shuffle;
        AppSettings.Current.Shuffle = q.Shuffle;
        AppSettings.Current.SmartShuffle = enable;
        if (!enable) DropUpcomingRecommendations();
        AppSettings.Current.MarkDirty();
        ReorderQueueForShuffleState(q);
    }

    public void ToggleShuffle() => CycleShuffleMode();

    /// <summary>Cycles Off -> Shuffle -> Smart Shuffle -> Off (1:1 ShadeTube SmartShuffle behavior).</summary>
    public void CycleShuffleMode()
    {
        var q = ActiveQueue;
        if (!q.Shuffle)
        {
            q.Shuffle = true;
            AppSettings.Current.Shuffle = true;
            AppSettings.Current.SmartShuffle = false;
        }
        else if (!AppSettings.Current.SmartShuffle)
        {
            AppSettings.Current.SmartShuffle = true;
        }
        else
        {
            q.Shuffle = false;
            AppSettings.Current.Shuffle = false;
            AppSettings.Current.SmartShuffle = false;
            DropUpcomingRecommendations();
        }
        AppSettings.Current.MarkDirty();
        ReorderQueueForShuffleState(q);
    }

    private void ReorderQueueForShuffleState(NamedQueue q)
    {
        if (q.Order.Count > 1 && q.CurrentOrderIndex >= 0)
        {
            int curItem = q.Order[q.CurrentOrderIndex];
            if (q.Shuffle)
            {
                var rest = q.Order.Where((_, idx) => idx != q.CurrentOrderIndex).OrderBy(_ => _rng.Next()).ToList();
                rest.Insert(0, curItem);
                q.Order = rest;
                q.CurrentOrderIndex = 0;
                if (AppSettings.Current.SmartShuffle)
                    _ = TopUpSmartShuffleAsync();
            }
            else
            {
                q.Order = Enumerable.Range(0, q.Items.Count).Where(i => !q.Items[i].Recommended || i == curItem).ToList();
                q.CurrentOrderIndex = q.Order.IndexOf(curItem);
            }
        }
        else if (q.Shuffle && AppSettings.Current.SmartShuffle)
        {
            _ = TopUpSmartShuffleAsync();
        }
        SaveQueues();
        OnChanged?.Invoke();
    }

    public void DropUpcomingRecommendations()
    {
        var q = ActiveQueue;
        for (int i = q.Order.Count - 1; i > q.CurrentOrderIndex; i--)
        {
            int idx = q.Order[i];
            if (idx >= 0 && idx < q.Items.Count && q.Items[idx].Recommended)
                q.Order.RemoveAt(i);
        }
    }

    private async Task TopUpSmartShuffleAsync()
    {
        if (!IsSmartShuffle || Resolver == null) return;
        var seed = CurrentTrack ?? ActiveQueue.Items.FirstOrDefault();
        if (seed == null || seed.IsRadio || seed.IsPodcast) return;

        var q = ActiveQueue;
        int upcomingCount = Math.Max(0, q.Order.Count - 1 - q.CurrentOrderIndex);
        int upcomingRecs = 0;
        for (int i = q.CurrentOrderIndex + 1; i < q.Order.Count; i++)
            if (q.Items[q.Order[i]].Recommended) upcomingRecs++;
        if (upcomingRecs >= 3 && upcomingCount >= 8) return;

        try
        {
            var recs = await Resolver.GetRadioRecommendationsAsync(seed, CancellationToken.None);
            var existingIds = q.Items.Select(x => x.Id).ToHashSet(StringComparer.Ordinal);
            var fresh = recs.Where(r => !existingIds.Contains(r.Id) && !ShouldSkip(r)).Take(4).ToList();
            if (fresh.Count == 0 || !IsSmartShuffle) return;

            int cursor = Math.Min(q.Order.Count, q.CurrentOrderIndex + 3);
            foreach (var r in fresh)
            {
                r.Recommended = true;
                q.Items.Add(r);
                int idx = q.Items.Count - 1;
                if (cursor <= q.Order.Count) q.Order.Insert(cursor, idx);
                else q.Order.Add(idx);
                cursor = Math.Min(q.Order.Count, cursor + 4);
            }
            SaveQueues();
            OnChanged?.Invoke();
        }
        catch { }
    }

    public void CycleRepeat()
    {
        var next = Repeat switch
        {
            RepeatMode.Off => RepeatMode.All,
            RepeatMode.All => RepeatMode.One,
            _ => RepeatMode.Off
        };
        ActiveQueue.Repeat = next.ToString();
        AppSettings.Current.Repeat = next;
        AppSettings.Current.MarkDirty();
        SaveQueues();
        OnChanged?.Invoke();
    }

    public void SwitchQueue(int index)
    {
        if (index < 0 || index >= Queues.Count || index == _activeQueueIndex) return;
        ActiveQueue.PositionMs = PositionMs;
        _activeQueueIndex = index;
        SaveQueues();
        if (CurrentTrack != null) _ = StartCurrentTrackAsync();
        else
        {
            _engine.Stop();
            OnChanged?.Invoke();
        }
    }

    public void CreateQueue(string name)
    {
        if (Queues.Count >= 10) return;
        Queues.Add(new NamedQueue { Name = name });
        SwitchQueue(Queues.Count - 1);
    }

    public void RenameQueue(int index, string newName)
    {
        if (index < 0 || index >= Queues.Count || string.IsNullOrWhiteSpace(newName)) return;
        Queues[index].Name = newName.Trim();
        SaveQueues();
        OnChanged?.Invoke();
    }

    public void DeleteQueue(int index)
    {
        if (Queues.Count <= 1 || index < 0 || index >= Queues.Count) return;
        Queues.RemoveAt(index);
        _activeQueueIndex = Math.Clamp(_activeQueueIndex, 0, Queues.Count - 1);
        SaveQueues();
        OnChanged?.Invoke();
    }

    public void UseManualMatch(YouTubeMatch match)
    {
        var cur = CurrentTrack;
        if (cur == null) return;
        cur.VideoId = match.VideoId;
        CurrentMatch = match;
        var pos = PositionMs;
        _ = StartCurrentTrackAsync(resumeAtMs: pos);
    }

    /// <summary>
    /// Computes preview start offset (~35% into track), shifted cleanly past any overlapping
    /// SponsorBlock segments so the 20s preview lands on actual music (ShadeTube PreviewSession.cpp).
    /// </summary>
    public static long ComputePreviewStartMs(long durationMs, IReadOnlyList<(long StartMs, long EndMs)>? skipSegments = null)
    {
        const long limitMs = AudioEngine.PreviewLimitMs;
        const long shortSongMs = limitMs + 10_000;
        if (durationMs <= shortSongMs) return 0;

        long latest = durationMs - limitMs;
        long at = Math.Min(durationMs * 35 / 100, latest);

        if (skipSegments is { Count: > 0 })
        {
            (long StartMs, long EndMs)? Inside(long pos)
            {
                foreach (var s in skipSegments)
                    if (s.EndMs > s.StartMs && pos >= s.StartMs - 1000 && pos < s.EndMs)
                        return s;
                return null;
            }

            for (int round = 0; round < 8; round++)
            {
                var hit = Inside(at);
                if (hit == null) break;
                at = hit.Value.EndMs + 500;
            }
            if (at > latest)
            {
                at = latest;
                for (int round = 0; round < 8; round++)
                {
                    var hit = Inside(at);
                    if (hit == null) break;
                    at = hit.Value.StartMs - limitMs;
                }
            }
        }

        return Math.Clamp(at, 0, Math.Max(0, latest));
    }

    public void BeginCollectionPreviewLoading(string collectionTitle)
    {
        if (AppSettings.Current.PreviewMode == "off") return;
        StopPreview();
        _previewTag = ++_tagCounter;
        PreviewingTrack = null;
        PreviewContextLabel = collectionTitle ?? "";
        PreviewLoading = true;
        IsPreviewing = true;
        OnChanged?.Invoke();
    }

    public async Task StartPreviewAsync(Track track, string? contextLabel = null)
    {
        if (AppSettings.Current.PreviewMode == "off") return;
        if (track == null || !track.Playable || track.IsRadio || track.IsPodcast || string.IsNullOrWhiteSpace(track.Name))
        {
            StopPreview();
            OnErrorToast?.Invoke(I18n.Tr("Şarkı yok"));
            return;
        }
        if (CurrentTrack?.Id == track.Id && Status == PlaybackStatus.Playing)
        {
            StopPreview();
            OnErrorToast?.Invoke(I18n.Tr("Şu an çalıyor"));
            return;
        }

        _previewCts?.Cancel();
        var cts = new CancellationTokenSource();
        _previewCts = cts;
        var ct = cts.Token;

        ulong myTag = ++_tagCounter;
        _previewTag = myTag;
        PreviewingTrack = track;
        PreviewContextLabel = contextLabel ?? "";
        PreviewLoading = true;
        IsPreviewing = true;
        OnChanged?.Invoke();

        // Fail-safe resolve timeout (12s matching ShadeTube kResolveTimeoutMs)
        _ = Task.Run(async () =>
        {
            try
            {
                await Task.Delay(12_000, ct);
                if (!ct.IsCancellationRequested && _previewTag == myTag && PreviewLoading)
                {
                    StopPreview();
                    OnErrorToast?.Invoke(I18n.Tr("Önizleme açılamadı"));
                }
            }
            catch { }
        });

        try
        {
            var localFile = !string.IsNullOrEmpty(track.LocalPath) && File.Exists(track.LocalPath)
                ? track.LocalPath
                : LocalDownloadLookup?.Invoke(track.Id) ?? GetCachedAudioPath(track);

            if (!string.IsNullOrEmpty(localFile) && File.Exists(localFile))
            {
                List<(long StartMs, long EndMs)> skip = [];
                if (AppSettings.Current.SponsorBlockEnabled && !string.IsNullOrEmpty(track.VideoId) && Resolver != null)
                {
                    try
                    {
                        using var sbCts = CancellationTokenSource.CreateLinkedTokenSource(ct);
                        sbCts.CancelAfter(1000);
                        skip = await Resolver.GetSkipSegmentsMsAsync(track.VideoId, track.DurationMs, sbCts.Token);
                    }
                    catch { }
                }
                if (ct.IsCancellationRequested || _previewTag != myTag) return;

                long startAt = ComputePreviewStartMs(track.DurationMs, skip);
                await _engine.StartPreviewAsync(new StreamSource
                {
                    LocalPath = localFile,
                    DurationMsHint = track.DurationMs,
                    StartAtMs = startAt,
                    GainDb = ComputeGainDb(track.ReplayGainDb, null, track.ReplayGainPeak),
                    Tag = myTag
                });
                SchedulePreviewWallTimeout(myTag, ct);
                return;
            }

            if (Resolver != null)
            {
                var res = await Resolver.ResolveAudioStreamAsync(track, AudioQuality.Normal, ct);
                if (ct.IsCancellationRequested || _previewTag != myTag) return;
                if (res == null)
                {
                    StopPreview();
                    OnErrorToast?.Invoke(I18n.Tr("Önizleme açılamadı"));
                    return;
                }

                long durMs = track.DurationMs > 0 ? track.DurationMs : res.Value.Match.DurationMs;
                List<(long StartMs, long EndMs)> skip = [];
                if (AppSettings.Current.SponsorBlockEnabled && !string.IsNullOrEmpty(res.Value.Match.VideoId))
                {
                    try
                    {
                        using var sbCts = CancellationTokenSource.CreateLinkedTokenSource(ct);
                        sbCts.CancelAfter(1200);
                        skip = await Resolver.GetSkipSegmentsMsAsync(res.Value.Match.VideoId, durMs, sbCts.Token);
                    }
                    catch { }
                }
                if (ct.IsCancellationRequested || _previewTag != myTag) return;

                long startAt = ComputePreviewStartMs(durMs, skip);
                await _engine.StartPreviewAsync(new StreamSource
                {
                    Url = res.Value.Url,
                    MimeType = res.Value.MimeType,
                    DurationMsHint = durMs,
                    StartAtMs = startAt,
                    GainDb = ComputeGainDb(track.ReplayGainDb, res.Value.Match.LoudnessDb, track.ReplayGainPeak),
                    Tag = myTag
                });
                SchedulePreviewWallTimeout(myTag, ct);
            }
        }
        catch (OperationCanceledException) { }
        catch
        {
            if (_previewTag == myTag)
            {
                StopPreview();
                OnErrorToast?.Invoke(I18n.Tr("Önizleme açılamadı"));
            }
        }
    }

    private void SchedulePreviewWallTimeout(ulong myTag, CancellationToken ct)
    {
        _ = Task.Run(async () =>
        {
            try
            {
                await Task.Delay(TimeSpan.FromMilliseconds(AudioEngine.PreviewLimitMs + 500), ct);
                if (!ct.IsCancellationRequested && _previewTag == myTag && IsPreviewing)
                    StopPreview();
            }
            catch { }
        });
    }

    public void StopPreview()
    {
        _previewCts?.Cancel();
        _previewTag = 0;
        PreviewLoading = false;
        IsPreviewing = false;
        PreviewingTrack = null;
        PreviewContextLabel = "";
        _engine.StopPreview();
        OnChanged?.Invoke();
    }

    public void SnoozeTrack30Days(string trackId) =>
        SnoozeTrack30Days(new Track { Id = trackId, Name = trackId });

    public void SnoozeTrack30Days(Track track)
    {
        long now = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
        long until = DateTimeOffset.UtcNow.AddDays(30).ToUnixTimeSeconds();
        SnoozedUntilUnix[track.Id] = until;
        SnoozedEntries.RemoveAll(e => e.Id == track.Id);
        SnoozedEntries.Insert(0, new SnoozeEntry
        {
            Id = track.Id,
            Name = track.Name,
            ArtistLine = track.ArtistLine,
            FirstArtist = track.Artists.FirstOrDefault()?.Name ?? "",
            DurationMs = track.DurationMs,
            SnoozedAtUnix = now,
            UntilUnix = until
        });
        if (SnoozedEntries.Count > 2000) SnoozedEntries.RemoveRange(2000, SnoozedEntries.Count - 2000);
        SaveSnoozed();
        if (CurrentTrack?.Id == track.Id) Next();
        OnChanged?.Invoke();
    }

    public void UnsnoozeTrack(string trackId)
    {
        SnoozedUntilUnix.Remove(trackId);
        SnoozedEntries.RemoveAll(e => e.Id == trackId);
        SaveSnoozed();
        OnChanged?.Invoke();
    }

    public void ClearSnoozed()
    {
        SnoozedUntilUnix.Clear();
        SnoozedEntries.Clear();
        SaveSnoozed();
        OnChanged?.Invoke();
    }

    private void SaveSnoozed()
    {
        SafeStorage.WriteJson(AppPaths.ActiveSnoozeFile, SnoozedUntilUnix);
        SafeStorage.WriteJson(AppPaths.AccountFile(ActiveAccountId, "snoozed.json"), SnoozedEntries);
    }

    public void BlacklistTrack(string trackId)
    {
        BlacklistedTrackIds.Add(trackId);
        SaveBlacklist();
        if (CurrentTrack?.Id == trackId) Next();
        OnChanged?.Invoke();
    }

    public void BlacklistArtist(string artistId)
    {
        BlacklistedArtistIds.Add(artistId);
        SaveBlacklist();
        OnChanged?.Invoke();
    }

    public void UnblacklistArtist(string artistId)
    {
        if (BlacklistedArtistIds.Remove(artistId))
        {
            SaveBlacklist();
            OnChanged?.Invoke();
        }
    }

    private async Task StartCurrentTrackAsync(long resumeAtMs = 0, bool keepRetries = false)
    {
        var track = CurrentTrack;
        if (track == null) return;

        _resolveCts?.Cancel();
        _resolveCts = new CancellationTokenSource();
        var ct = _resolveCts.Token;

        _prefetchCts?.Cancel();
        _prefetchForTag = 0;
        if (!keepRetries) _retryCount = 0;

        _activeTag = ++_tagCounter;
        var myTag = _activeTag;
        LiveRadioTitle = "";

        // Release any previous playback/preload immediately so a finishing track cannot race into Next().
        if (resumeAtMs == 0) _engine.Stop();
        else _engine.ClearPreload();

        Status = PlaybackStatus.Resolving;
        OnTrackChanged?.Invoke(track);
        OnChanged?.Invoke();

        try
        {
            var speechCfg = track.IsPodcast && PodcastSpeechLookup != null
                ? PodcastSpeechLookup(track)
                : (VoiceBoost: false, TrimSilence: false);

            var src = new StreamSource
            {
                Tag = myTag,
                DurationMsHint = track.DurationMs,
                Speed = Speed,
                GainDb = ComputeGainDb(track.ReplayGainDb, null, track.ReplayGainPeak),
                CrossfadeMs = AppSettings.Current.Transition == "gapless" ? 0 : AppSettings.Current.CrossfadeSec * 1000,
                Transition = AppSettings.Current.Transition,
                Live = track.IsRadio,
                SpeechVoiceBoost = speechCfg.VoiceBoost,
                SpeechTrimSilence = speechCfg.TrimSilence
            };

            if (track.IsRadio && !string.IsNullOrEmpty(track.StreamUrl))
            {
                src.Url = track.StreamUrl;
                bool ok = await _engine.OpenAsync(src, ct, suppressErrorEvent: true);
                if (!ok && !ct.IsCancellationRequested) throw new Exception($"Could not connect to radio stream {track.Name}");
                return;
            }

            var localFile = !string.IsNullOrEmpty(track.LocalPath) && File.Exists(track.LocalPath)
                ? track.LocalPath
                : LocalDownloadLookup?.Invoke(track.Id);

            if (!string.IsNullOrEmpty(localFile) && File.Exists(localFile))
            {
                src.LocalPath = localFile;
                bool ok = await _engine.OpenAsync(src, ct, suppressErrorEvent: true);
                if (!ok && !ct.IsCancellationRequested) throw new Exception($"Could not open local file {Path.GetFileName(localFile)}");
                if (resumeAtMs > 0) _engine.Seek(resumeAtMs);
                return;
            }

            // Check AudioCache; if a cached entry fails to decode, discard it and re-resolve from network.
            var cached = GetCachedAudioPath(track);
            if (!string.IsNullOrEmpty(cached) && File.Exists(cached))
            {
                src.LocalPath = cached;
                bool ok = await _engine.OpenAsync(src, ct, suppressErrorEvent: true);
                if (ct.IsCancellationRequested) return;
                if (ok)
                {
                    if (resumeAtMs > 0) _engine.Seek(resumeAtMs);
                    return;
                }
                AppLogger.Warn("Player", $"Cached audio unusable ({Path.GetFileName(cached)}), removing and re-resolving");
                try { File.Delete(cached); } catch { }
                src.LocalPath = "";
            }

            if (track.IsPodcast && !string.IsNullOrEmpty(track.StreamUrl))
            {
                src.Url = track.StreamUrl;
                bool ok = await _engine.OpenAsync(src, ct, suppressErrorEvent: true);
                if (!ok && !ct.IsCancellationRequested) throw new Exception($"Could not play episode {track.Name}");
                if (resumeAtMs > 0) _engine.Seek(resumeAtMs);
                return;
            }

            if (Resolver == null)
                throw new InvalidOperationException("No stream resolver configured.");

            for (int attempt = 0; attempt < 2; attempt++)
            {
                ct.ThrowIfCancellationRequested();
                var resolved = await Resolver.ResolveAudioStreamAsync(track, AppSettings.Current.Quality, ct);
                if (ct.IsCancellationRequested) return;
                if (resolved == null)
                    throw new Exception($"No playable stream found for {track.Name}");

                track.VideoId = resolved.Value.Match.VideoId;
                CurrentMatch = resolved.Value.Match;
                src.LocalPath = "";
                src.Url = resolved.Value.Url;
                src.MimeType = resolved.Value.MimeType;
                src.GainDb = ComputeGainDb(track.ReplayGainDb, resolved.Value.Match.LoudnessDb, track.ReplayGainPeak);
                var match = resolved.Value.Match;
                string profile = AudioCache.BuildQualityProfile(string.IsNullOrEmpty(match.Codec) ? resolved.Value.MimeType : match.Codec, AppSettings.Current.Quality);
                src.OnCachedLocalFile = tmpFile => StoreInAudioCache(track, tmpFile, match.Itag, profile, match.LoudnessDb);

                bool opened = await _engine.OpenAsync(src, ct, suppressErrorEvent: true);
                if (ct.IsCancellationRequested) return;
                if (opened)
                {
                    if (resumeAtMs > 0) _engine.Seek(resumeAtMs);
                    return;
                }

                // Stream URL failed (e.g. 403 / bad stream): forget cached stream & retry fresh once.
                if (!string.IsNullOrEmpty(track.VideoId))
                    Resolver.ForgetStream(track.VideoId);
            }
            throw new Exception($"Failed to play stream for {track.Name}");
        }
        catch (OperationCanceledException) { }
        catch (Exception ex)
        {
            if (ct.IsCancellationRequested || myTag != _activeTag) return;
            await HandleFailureOrAdvanceAsync(myTag, track, ex.Message);
        }
    }

    /// <summary>Matches ShadeTube Player::maybePrefetch(): preload next track only when within 25s of end.</summary>
    public void CheckPrefetch()
    {
        if (!AppSettings.Current.PreloadNext || Status != PlaybackStatus.Playing) return;
        if (_activeTag == 0 || _prefetchForTag == _activeTag) return;
        long dur = DurationMs;
        long pos = PositionMs;
        if (dur <= 0 || dur - pos > 25_000) return;
        _prefetchForTag = _activeTag;
        _prefetchCts?.Cancel();
        _prefetchCts = new CancellationTokenSource();
        _ = PreloadUpcomingAsync(_activeTag, _prefetchCts.Token);
    }

    private async Task PreloadUpcomingAsync(ulong currentTag, CancellationToken ct)
    {
        var q = ActiveQueue;
        int nextPos = q.CurrentOrderIndex + 1;
        while (nextPos < q.Order.Count && ShouldSkip(q.Items[q.Order[nextPos]]))
            nextPos++;
        if (nextPos >= q.Order.Count || Resolver == null) return;
        var nextTrack = q.Items[q.Order[nextPos]];
        if (nextTrack.IsRadio || nextTrack.IsPodcast) return;

        var cached = !string.IsNullOrEmpty(nextTrack.LocalPath) && File.Exists(nextTrack.LocalPath)
            ? nextTrack.LocalPath
            : LocalDownloadLookup?.Invoke(nextTrack.Id) ?? GetCachedAudioPath(nextTrack);

        if (!string.IsNullOrEmpty(cached) && File.Exists(cached))
        {
            if (_activeTag != currentTag || ct.IsCancellationRequested) return;
            await _engine.PreloadNextAsync(new StreamSource
            {
                LocalPath = cached,
                DurationMsHint = nextTrack.DurationMs,
                Speed = nextTrack.IsPodcast ? AppSettings.Current.PodcastSpeed : AppSettings.Current.MusicSpeed,
                GainDb = ComputeGainDb(nextTrack.ReplayGainDb, null, nextTrack.ReplayGainPeak),
                CrossfadeMs = AppSettings.Current.Transition == "gapless" ? 0 : AppSettings.Current.CrossfadeSec * 1000,
                Transition = AppSettings.Current.Transition,
                Tag = ++_tagCounter
            }, ct);
            return;
        }

        try
        {
            var res = await Resolver.ResolveAudioStreamAsync(nextTrack, AppSettings.Current.Quality, ct);
            if (res != null && _activeTag == currentTag && !ct.IsCancellationRequested)
            {
                var nextMatch = res.Value.Match;
                string nextProfile = AudioCache.BuildQualityProfile(string.IsNullOrEmpty(nextMatch.Codec) ? res.Value.MimeType : nextMatch.Codec, AppSettings.Current.Quality);
                await _engine.PreloadNextAsync(new StreamSource
                {
                    Url = res.Value.Url,
                    MimeType = res.Value.MimeType,
                    DurationMsHint = nextTrack.DurationMs,
                    Speed = nextTrack.IsPodcast ? AppSettings.Current.PodcastSpeed : AppSettings.Current.MusicSpeed,
                    GainDb = ComputeGainDb(nextTrack.ReplayGainDb, nextMatch.LoudnessDb, nextTrack.ReplayGainPeak),
                    CrossfadeMs = AppSettings.Current.Transition == "gapless" ? 0 : AppSettings.Current.CrossfadeSec * 1000,
                    Transition = AppSettings.Current.Transition,
                    OnCachedLocalFile = tmpFile => StoreInAudioCache(nextTrack, tmpFile, nextMatch.Itag, nextProfile, nextMatch.LoudnessDb),
                    Tag = ++_tagCounter
                }, ct);
            }
        }
        catch { }
    }

    private static float MaxBoostDb() => AppSettings.Current.LoudnessTarget >= -12 ? 8.0f : 4.0f;

    /// <summary>
    /// Computes normalization gain: ReplayGain tags reference -18 LUFS (unlike YouTube loudnessDb's -14 LUFS).
    /// Applies peak clipping guard when peak amplitude is known and respects +4/+8 dB boost ceiling.
    /// </summary>
    public static float ComputeGainDb(float? replayGainDb, float? youtubeLoudnessDb, float? peakLinear = null)
    {
        float target = AppSettings.Current.LoudnessTarget;
        float maxBoost = MaxBoostDb();
        float gainDb = 0f;

        if (replayGainDb.HasValue && !float.IsNaN(replayGainDb.Value))
            gainDb = Math.Clamp(replayGainDb.Value + (target + 18.0f), -20f, maxBoost);
        else if (youtubeLoudnessDb.HasValue && !float.IsNaN(youtubeLoudnessDb.Value))
            gainDb = Math.Clamp((target + 14.0f) - youtubeLoudnessDb.Value, -20f, maxBoost);

        if (peakLinear.HasValue && peakLinear.Value > 0.001f && !float.IsNaN(peakLinear.Value))
        {
            float headroomDb = -20f * MathF.Log10(peakLinear.Value);
            if (gainDb > headroomDb) gainDb = headroomDb;
        }

        return Math.Clamp(gainDb, -20f, maxBoost);
    }

    private void HandleEngineState(AudioEngineState st, ulong tag)
    {
        if (tag != _activeTag && tag != 0) return;
        Status = st switch
        {
            AudioEngineState.Loading => PlaybackStatus.Buffering,
            AudioEngineState.Playing => PlaybackStatus.Playing,
            AudioEngineState.Paused => PlaybackStatus.Paused,
            AudioEngineState.Error => PlaybackStatus.Error,
            _ => PlaybackStatus.Idle
        };
        if (st == AudioEngineState.Playing)
        {
            _failStreak = 0;
            _retryCount = 0;
        }
        OnChanged?.Invoke();
    }

    private void HandleTrackEnded(ulong finishedTag, ulong promotedTag)
    {
        if (promotedTag != 0)
        {
            _activeTag = promotedTag;
            _failStreak = 0;
            _retryCount = 0;
            _prefetchForTag = 0;
            var q = ActiveQueue;
            int nextPos = q.CurrentOrderIndex + 1;
            while (nextPos < q.Order.Count && ShouldSkip(q.Items[q.Order[nextPos]]))
                nextPos++;
            if (nextPos < q.Order.Count) q.CurrentOrderIndex = nextPos;
            SaveQueues();
            if (CurrentTrack != null) OnTrackChanged?.Invoke(CurrentTrack);
            OnChanged?.Invoke();
        }
        else if (finishedTag == _activeTag)
        {
            AdvanceInternal(userInitiated: false);
        }
    }

    private void HandleEngineError(string msg, ulong tag)
    {
        if (tag != _activeTag) return;
        var track = CurrentTrack;
        if (track != null && !track.IsRadio && string.IsNullOrEmpty(track.LocalPath) && _retryCount < 1 && Resolver != null)
        {
            _retryCount++;
            if (!string.IsNullOrEmpty(track.VideoId)) Resolver.ForgetStream(track.VideoId);
            _ = StartCurrentTrackAsync(PositionMs, keepRetries: true);
            return;
        }
        _ = HandleFailureOrAdvanceAsync(tag, track, msg);
    }

    private async Task HandleFailureOrAdvanceAsync(ulong failedTag, Track? track, string errorMsg)
    {
        if (failedTag != _activeTag) return;
        LastError = errorMsg;
        Status = PlaybackStatus.Error;
        OnErrorToast?.Invoke(track != null ? $"Could not play \"{track.Name}\" — moving to next" : errorMsg);
        OnChanged?.Invoke();

        var q = ActiveQueue;
        int playableCount = Math.Max(1, q.Order.Count(i => !ShouldSkip(q.Items[i])));
        if (playableCount <= 1 && Repeat == RepeatMode.Off && !AppSettings.Current.EndlessPlayback) return;

        await Task.Delay(1200);
        if (failedTag != _activeTag || Status != PlaybackStatus.Error) return;

        _failStreak++;
        if (_failStreak >= playableCount)
        {
            AppLogger.Warn("Player", $"{_failStreak} consecutive failures: stopping playback");
            _failStreak = 0;
            _engine.Stop();
            Status = PlaybackStatus.Idle;
            OnErrorToast?.Invoke(I18n.Tr("Çalınabilir şarkı bulunamadı"));
            OnChanged?.Invoke();
            return;
        }
        AdvanceInternal(userInitiated: false);
    }

    private static string? GetCachedAudioPath(Track track)
    {
        if (AppSettings.Current.AudioCacheMb <= 0 || string.IsNullOrEmpty(track.VideoId)) return null;
        string preferredProfile = AppSettings.Current.Quality == AudioQuality.High ? "" : "ml";
        return AudioCache.TryGet(track.VideoId, 0, preferredProfile)
            ?? AudioCache.TryGet(track.VideoId);
    }

    private static void StoreInAudioCache(Track track, string tempFile, int itag = 0, string profile = "", float? loudnessDb = null)
    {
        if (string.IsNullOrEmpty(track.VideoId)) return;
        AudioCache.StoreFromFile(track.VideoId, tempFile, itag, profile, track.DurationMs, loudnessDb, track.ReplayGainPeak);
    }

    private sealed class BlacklistState
    {
        public List<string> Tracks { get; set; } = [];
        public List<string> Artists { get; set; } = [];
    }

    private void SaveBlacklist()
    {
        SafeStorage.WriteJson(AppPaths.ActiveBlacklistFile, new BlacklistState
        {
            Tracks = [.. BlacklistedTrackIds],
            Artists = [.. BlacklistedArtistIds]
        });
    }

    private void SaveQueues() => SafeStorage.WriteJson(AppPaths.QueuesFile, Queues);

    public void SwitchAccount(string? accountId)
    {
        ActiveAccountId = accountId ?? "";
        BlacklistedTrackIds.Clear();
        BlacklistedArtistIds.Clear();
        SnoozedUntilUnix.Clear();
        SnoozedEntries.Clear();
        LoadBlacklistAndSnoozeOnly();
        OnChanged?.Invoke();
    }

    private void LoadBlacklistAndSnoozeOnly()
    {
        var blPath = File.Exists(AppPaths.ActiveBlacklistFile) ? AppPaths.ActiveBlacklistFile : AppPaths.BlacklistFile;
        var bl = SafeStorage.ReadJson<BlacklistState>(blPath);
        foreach (var t in bl.Tracks) BlacklistedTrackIds.Add(t);
        foreach (var a in bl.Artists) BlacklistedArtistIds.Add(a);

        var snPath = File.Exists(AppPaths.ActiveSnoozeFile) ? AppPaths.ActiveSnoozeFile : AppPaths.SnoozeFile;
        var sn = SafeStorage.ReadJson<Dictionary<string, long>>(snPath);
        foreach (var kv in sn) SnoozedUntilUnix[kv.Key] = kv.Value;

        var entries = SafeStorage.ReadJson<List<SnoozeEntry>>(AppPaths.AccountFile(ActiveAccountId, "snoozed.json"));
        long nowUnix = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
        foreach (var e in entries)
        {
            if (e.UntilUnix <= nowUnix) continue;
            SnoozedEntries.Add(e);
            SnoozedUntilUnix[e.Id] = e.UntilUnix;
        }
    }

    private void LoadPersistedState()
    {
        var queues = SafeStorage.ReadJson<List<NamedQueue>>(AppPaths.QueuesFile);
        if (queues.Count > 0) Queues.AddRange(queues);
        LoadBlacklistAndSnoozeOnly();
    }

    public void Dispose()
    {
        _resolveCts?.Cancel();
        SaveQueues();
        _engine.Dispose();
    }
}
