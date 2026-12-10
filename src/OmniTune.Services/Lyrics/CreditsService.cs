using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text;
using System.Threading;
using System.Threading.Tasks;
using OmniTune.Core.Models;
using OmniTune.Core.Storage;

namespace OmniTune.Services.Lyrics;

public enum CreditGroup
{
    Performers,
    Writers,
    Producers,
    Engineers,
    Other
}

public sealed class CreditsService
{
    public const int MemoryCacheCapacity = 48;
    public const long HitTtlSec = 30L * 86400;
    public const long MissTtlSec = 3L * 86400;
    private const int CacheVersion = 1;

    private static readonly Dictionary<string, string> RoleSynonyms = new(StringComparer.OrdinalIgnoreCase)
    {
        // Writers / Composition
        ["writer"] = "Writer",
        ["written by"] = "Writer",
        ["written-by"] = "Writer",
        ["songwriter"] = "Writer",
        ["song writer"] = "Writer",
        ["composer"] = "Composer",
        ["composed by"] = "Composer",
        ["music"] = "Composer",
        ["music by"] = "Composer",
        ["lyricist"] = "Lyricist",
        ["lyrics"] = "Lyricist",
        ["lyrics by"] = "Lyricist",
        ["words"] = "Lyricist",
        ["words by"] = "Lyricist",
        ["author"] = "Lyricist",
        ["arranger"] = "Arranger",
        ["arrangement"] = "Arranger",
        ["arranged by"] = "Arranger",
        ["orchestrator"] = "Orchestrator",
        ["orchestration"] = "Orchestrator",
        ["librettist"] = "Librettist",
        ["translator"] = "Translator",
        ["adapter"] = "Adapter",

        // Producers
        ["producer"] = "Producer",
        ["produced by"] = "Producer",
        ["record producer"] = "Producer",
        ["music producer"] = "Producer",
        ["co-producer"] = "Co-Producer",
        ["coproducer"] = "Co-Producer",
        ["co producer"] = "Co-Producer",
        ["executive producer"] = "Executive Producer",
        ["exec producer"] = "Executive Producer",
        ["exec. producer"] = "Executive Producer",
        ["vocal producer"] = "Vocal Producer",
        ["vocal production"] = "Vocal Producer",
        ["additional producer"] = "Additional Producer",
        ["additional production"] = "Additional Producer",
        ["associate producer"] = "Associate Producer",
        ["remixer"] = "Remixer",

        // Engineers / Technical
        ["engineer"] = "Engineer",
        ["engineering"] = "Engineer",
        ["engineered by"] = "Engineer",
        ["audio engineer"] = "Engineer",
        ["sound engineer"] = "Engineer",
        ["recording"] = "Recording Engineer",
        ["recording engineer"] = "Recording Engineer",
        ["recorded by"] = "Recording Engineer",
        ["recordist"] = "Recording Engineer",
        ["mixing"] = "Mixing Engineer",
        ["mix"] = "Mixing Engineer",
        ["mix engineer"] = "Mixing Engineer",
        ["mixing engineer"] = "Mixing Engineer",
        ["mixed by"] = "Mixing Engineer",
        ["mastering"] = "Mastering Engineer",
        ["mastering engineer"] = "Mastering Engineer",
        ["mastered by"] = "Mastering Engineer",
        ["assistant engineer"] = "Assistant Engineer",
        ["assistant mixing engineer"] = "Assistant Mixing Engineer",
        ["assistant recording engineer"] = "Assistant Recording Engineer",
        ["assistant mastering engineer"] = "Assistant Mastering Engineer",
        ["vocal engineer"] = "Vocal Engineer",
        ["vocal editing"] = "Vocal Engineer",
        ["programming"] = "Programming",
        ["programmer"] = "Programming",
        ["drum programming"] = "Drum Programming",
        ["synth programming"] = "Synth Programming",
        ["sound design"] = "Sound Designer",
        ["sound designer"] = "Sound Designer",
        ["editor"] = "Editor",
        ["editing"] = "Editor",

        // Performers / Vocals / Instruments
        ["main artist"] = "Main Artist",
        ["primary artist"] = "Main Artist",
        ["performer"] = "Performer",
        ["performing artist"] = "Performer",
        ["featured artist"] = "Featured Artist",
        ["featuring"] = "Featured Artist",
        ["feat."] = "Featured Artist",
        ["guest"] = "Featured Artist",
        ["vocal"] = "Vocals",
        ["vocals"] = "Vocals",
        ["vocalist"] = "Vocals",
        ["singer"] = "Vocals",
        ["lead vocals"] = "Lead Vocals",
        ["lead vocalist"] = "Lead Vocals",
        ["background vocals"] = "Background Vocals",
        ["backing vocals"] = "Background Vocals",
        ["backing vocal"] = "Background Vocals",
        ["chorus"] = "Background Vocals",
        ["guitar"] = "Guitar",
        ["electric guitar"] = "Electric Guitar",
        ["acoustic guitar"] = "Acoustic Guitar",
        ["bass"] = "Bass",
        ["bass guitar"] = "Bass Guitar",
        ["double bass"] = "Double Bass",
        ["upright bass"] = "Double Bass",
        ["drums"] = "Drums",
        ["drum kit"] = "Drums",
        ["percussion"] = "Percussion",
        ["piano"] = "Piano",
        ["keyboards"] = "Keyboards",
        ["keyboard"] = "Keyboards",
        ["keys"] = "Keyboards",
        ["synth"] = "Synthesizer",
        ["synthesizer"] = "Synthesizer",
        ["organ"] = "Organ",
        ["strings"] = "Strings",
        ["violin"] = "Violin",
        ["viola"] = "Viola",
        ["cello"] = "Cello",
        ["saxophone"] = "Saxophone",
        ["sax"] = "Saxophone",
        ["trumpet"] = "Trumpet",
        ["trombone"] = "Trombone",
        ["flute"] = "Flute",
        ["dj"] = "DJ",
        ["turntables"] = "Turntables",
        ["conductor"] = "Conductor",

        // Other
        ["artwork"] = "Artwork",
        ["cover art"] = "Artwork",
        ["art direction"] = "Art Direction",
        ["design"] = "Design",
        ["photography"] = "Photography",
        ["photographer"] = "Photography",
        ["a&r"] = "A&R",
        ["publisher"] = "Publisher",
        ["publishing"] = "Publisher",
        ["management"] = "Management",
        ["label"] = "Label"
    };

    private sealed class CacheEntry
    {
        public string Key { get; init; } = "";
        public bool Found { get; init; }
        public long CachedAtUnix { get; init; }
        public TrackCredits? Credits { get; init; }
    }

    private sealed class DiskDto
    {
        public int v { get; set; } = CacheVersion;
        public bool found { get; set; }
        public long at { get; set; }
        public TrackCredits? credits { get; set; }
    }

    private readonly string _cacheDir;
    private readonly object _memLock = new();
    private readonly Dictionary<string, LinkedListNode<CacheEntry>> _lruMap = new(StringComparer.Ordinal);
    private readonly LinkedList<CacheEntry> _lruList = new();

    public CreditsService() : this(null) { }

    public CreditsService(string? cacheDir)
    {
        _cacheDir = string.IsNullOrWhiteSpace(cacheDir) ? AppPaths.CreditsCacheDir : cacheDir;
    }

    public static string CanonicalRole(string? role)
    {
        if (string.IsNullOrWhiteSpace(role)) return "";
        var clean = string.Join(' ', role.Trim().Split((char[]?)null, StringSplitOptions.RemoveEmptyEntries));
        if (RoleSynonyms.TryGetValue(clean, out var mapped))
            return mapped;

        // Try stripping trailing parenthetical qualifier for synonym lookup? Keep unknown specifics nicely cased
        return char.IsLower(clean[0])
            ? CultureInfo.InvariantCulture.TextInfo.ToTitleCase(clean)
            : clean;
    }

    public static CreditGroup ClassifyGroup(string? role, string? roleGroupHint = null)
    {
        var r = CanonicalRole(role).ToLowerInvariant();
        var hint = (roleGroupHint ?? "").Trim().ToLowerInvariant();

        // Explicit role keywords override broad container group hints like "Production & Engineering"
        if (!string.IsNullOrEmpty(r))
        {
            if (r.Contains("engineer", StringComparison.Ordinal) ||
                (r.Contains("mix", StringComparison.Ordinal) && !r.Contains("remix", StringComparison.Ordinal)) ||
                r.Contains("master", StringComparison.Ordinal) ||
                r.Contains("recordist", StringComparison.Ordinal) ||
                r.Contains("recorded by", StringComparison.Ordinal) ||
                r.Contains("program", StringComparison.Ordinal) ||
                r.Contains("sound design", StringComparison.Ordinal) ||
                r.Contains("editor", StringComparison.Ordinal) ||
                r.Contains("editing", StringComparison.Ordinal) ||
                r.Contains("technician", StringComparison.Ordinal))
            {
                return CreditGroup.Engineers;
            }

            if (r.Contains("produc", StringComparison.Ordinal) ||
                r.Contains("beatmaker", StringComparison.Ordinal) ||
                r.Contains("remixer", StringComparison.Ordinal))
            {
                return CreditGroup.Producers;
            }

            if (r.Contains("writer", StringComparison.Ordinal) ||
                r.Contains("composer", StringComparison.Ordinal) ||
                r.Contains("lyric", StringComparison.Ordinal) ||
                r.Contains("arrang", StringComparison.Ordinal) ||
                r.Contains("orchestr", StringComparison.Ordinal) ||
                r.Contains("librettist", StringComparison.Ordinal) ||
                r.Contains("author", StringComparison.Ordinal) ||
                r.Contains("words", StringComparison.Ordinal) ||
                r.Contains("adapter", StringComparison.Ordinal) ||
                r.Contains("translator", StringComparison.Ordinal))
            {
                return CreditGroup.Writers;
            }

            if (r.Contains("artist", StringComparison.Ordinal) ||
                r.Contains("perform", StringComparison.Ordinal) ||
                r.Contains("vocal", StringComparison.Ordinal) ||
                r.Contains("singer", StringComparison.Ordinal) ||
                r.Contains("guitar", StringComparison.Ordinal) ||
                r.Contains("bass", StringComparison.Ordinal) ||
                r.Contains("drum", StringComparison.Ordinal) ||
                r.Contains("percussion", StringComparison.Ordinal) ||
                r.Contains("piano", StringComparison.Ordinal) ||
                r.Contains("keyboard", StringComparison.Ordinal) ||
                r.Contains("synth", StringComparison.Ordinal) ||
                r.Contains("organ", StringComparison.Ordinal) ||
                r.Contains("string", StringComparison.Ordinal) ||
                r.Contains("violin", StringComparison.Ordinal) ||
                r.Contains("viola", StringComparison.Ordinal) ||
                r.Contains("cello", StringComparison.Ordinal) ||
                r.Contains("sax", StringComparison.Ordinal) ||
                r.Contains("trumpet", StringComparison.Ordinal) ||
                r.Contains("trombone", StringComparison.Ordinal) ||
                r.Contains("flute", StringComparison.Ordinal) ||
                r.Contains("horn", StringComparison.Ordinal) ||
                r.Contains("clarinet", StringComparison.Ordinal) ||
                r.Contains("harp", StringComparison.Ordinal) ||
                r.Contains("harmonica", StringComparison.Ordinal) ||
                r.Contains("banjo", StringComparison.Ordinal) ||
                r.Contains("ukulele", StringComparison.Ordinal) ||
                r.Contains("accordion", StringComparison.Ordinal) ||
                r.Contains("turntable", StringComparison.Ordinal) ||
                r.Contains("dj", StringComparison.Ordinal) ||
                r.Contains("choir", StringComparison.Ordinal) ||
                r.Contains("ensemble", StringComparison.Ordinal) ||
                r.Contains("conductor", StringComparison.Ordinal) ||
                r.Contains("soloist", StringComparison.Ordinal) ||
                r.Contains("rap", StringComparison.Ordinal))
            {
                return CreditGroup.Performers;
            }
        }

        if (!string.IsNullOrEmpty(hint))
        {
            if (hint.Contains("perform", StringComparison.Ordinal) ||
                hint.Contains("artist", StringComparison.Ordinal) ||
                hint.Contains("vocal", StringComparison.Ordinal))
                return CreditGroup.Performers;

            if (hint.Contains("writ", StringComparison.Ordinal) ||
                hint.Contains("compos", StringComparison.Ordinal) ||
                hint.Contains("lyric", StringComparison.Ordinal))
                return CreditGroup.Writers;

            if (hint.Contains("produc", StringComparison.Ordinal))
                return CreditGroup.Producers;

            if (hint.Contains("engineer", StringComparison.Ordinal) ||
                hint.Contains("mix", StringComparison.Ordinal) ||
                hint.Contains("master", StringComparison.Ordinal) ||
                hint.Contains("technic", StringComparison.Ordinal))
                return CreditGroup.Engineers;
        }

        return CreditGroup.Other;
    }

    public async Task<TrackCredits?> GetCreditsAsync(
        Track track,
        Func<string, CancellationToken, Task<TrackCredits?>>? fetchSpotifyCredits,
        Func<string, string, int, CancellationToken, Task<TrackCredits?>>? fetchMbCredits,
        bool preferSpotify = true,
        CancellationToken ct = default)
    {
        ArgumentNullException.ThrowIfNull(track);
        var key = BuildCacheKey(track);
        if (string.IsNullOrEmpty(key)) return null;

        if (TryGetCached(key, out var cached))
            return cached;

        TrackCredits? raw = null;
        bool hadTransientFailure = false;

        async Task<TrackCredits?> TrySpotifyAsync()
        {
            if (fetchSpotifyCredits == null || !IsSpotifyTrackId(track.Id))
                return null;
            try
            {
                return await fetchSpotifyCredits(track.Id, ct);
            }
            catch (OperationCanceledException) when (ct.IsCancellationRequested) { throw; }
            catch
            {
                hadTransientFailure = true;
                return null;
            }
        }

        async Task<TrackCredits?> TryMbAsync()
        {
            if (fetchMbCredits == null || string.IsNullOrWhiteSpace(track.Name))
                return null;
            var primaryArtist = track.Artists.FirstOrDefault()?.Name ?? "";
            if (string.IsNullOrWhiteSpace(primaryArtist) &&
                !string.Equals(track.ArtistLine, "Unknown Artist", StringComparison.OrdinalIgnoreCase))
            {
                primaryArtist = track.ArtistLine.Split(',')[0].Trim();
            }
            int durSec = track.DurationMs > 0 ? track.DurationMs / 1000 : 0;
            try
            {
                return await fetchMbCredits(primaryArtist, track.Name, durSec, ct);
            }
            catch (OperationCanceledException) when (ct.IsCancellationRequested) { throw; }
            catch
            {
                hadTransientFailure = true;
                return null;
            }
        }

        if (preferSpotify)
        {
            raw = await TrySpotifyAsync();
            if (!HasUsableCredits(raw))
            {
                var mb = await TryMbAsync();
                if (HasUsableCredits(mb)) raw = mb;
            }
        }
        else
        {
            raw = await TryMbAsync();
            if (!HasUsableCredits(raw))
            {
                var sp = await TrySpotifyAsync();
                if (HasUsableCredits(sp)) raw = sp;
            }
        }

        if (HasUsableCredits(raw))
        {
            var normalized = NormalizeCredits(raw!, track.Name);
            StoreCache(key, found: true, normalized);
            return CloneCredits(normalized);
        }

        if (!hadTransientFailure)
            StoreCache(key, found: false, credits: null);

        return null;
    }

    public static TrackCredits NormalizeCredits(TrackCredits raw, string? fallbackTitle = null)
    {
        var result = new TrackCredits
        {
            Title = !string.IsNullOrWhiteSpace(raw.Title) ? raw.Title.Trim() : (fallbackTitle?.Trim() ?? ""),
            Provider = raw.Provider?.Trim() ?? "",
            Label = raw.Label?.Trim() ?? "",
            Copyright = raw.Copyright?.Trim() ?? "",
            Sources = raw.Sources?
                .Where(s => !string.IsNullOrWhiteSpace(s))
                .Select(s => s.Trim())
                .Distinct(StringComparer.OrdinalIgnoreCase)
                .ToList() ?? []
        };

        var buckets = new Dictionary<CreditGroup, List<CreditEntry>>
        {
            [CreditGroup.Performers] = result.PerformerEntries,
            [CreditGroup.Writers] = result.WriterEntries,
            [CreditGroup.Producers] = result.ProducerEntries,
            [CreditGroup.Engineers] = result.EngineerEntries,
            [CreditGroup.Other] = result.OtherEntries
        };

        void AddEntryRole(CreditGroup targetGroup, string name, string artistId, string? role)
        {
            var cleanName = name.Trim();
            if (string.IsNullOrEmpty(cleanName)) return;

            var list = buckets[targetGroup];
            var existing = list.FirstOrDefault(e =>
                (!string.IsNullOrEmpty(artistId) && string.Equals(e.ArtistId, artistId, StringComparison.Ordinal)) ||
                string.Equals(e.Name, cleanName, StringComparison.OrdinalIgnoreCase));

            if (existing == null)
            {
                existing = new CreditEntry
                {
                    Name = cleanName,
                    ArtistId = artistId.Trim()
                };
                list.Add(existing);
            }
            else if (string.IsNullOrEmpty(existing.ArtistId) && !string.IsNullOrEmpty(artistId))
            {
                existing.ArtistId = artistId.Trim();
            }

            if (!string.IsNullOrWhiteSpace(role))
            {
                var canon = CanonicalRole(role);
                if (!string.IsNullOrEmpty(canon) && !existing.Roles.Contains(canon, StringComparer.OrdinalIgnoreCase))
                    existing.Roles.Add(canon);
            }
        }

        void IngestEntries(IEnumerable<CreditEntry>? entries, string groupHint, CreditGroup defaultGroup)
        {
            if (entries == null) return;
            foreach (var entry in entries)
            {
                if (entry == null || string.IsNullOrWhiteSpace(entry.Name)) continue;
                var roles = entry.Roles?.Where(r => !string.IsNullOrWhiteSpace(r)).ToList() ?? [];
                if (roles.Count == 0)
                {
                    AddEntryRole(defaultGroup, entry.Name, entry.ArtistId ?? "", null);
                    continue;
                }

                foreach (var r in roles)
                {
                    var canon = CanonicalRole(r);
                    var grp = ClassifyGroup(canon, groupHint);
                    AddEntryRole(grp, entry.Name, entry.ArtistId ?? "", canon);
                }
            }
        }

        IngestEntries(raw.PerformerEntries, "Performers", CreditGroup.Performers);
        IngestEntries(raw.WriterEntries, "Writers", CreditGroup.Writers);
        IngestEntries(raw.ProducerEntries, "Producers", CreditGroup.Producers);
        IngestEntries(raw.EngineerEntries, "Engineers", CreditGroup.Engineers);
        IngestEntries(raw.OtherEntries, "Other", CreditGroup.Other);

        // Also ingest any flat names not already covered by structured entries
        if (raw.Performers != null)
        {
            foreach (var name in raw.Performers)
            {
                if (string.IsNullOrWhiteSpace(name)) continue;
                if (!result.PerformerEntries.Any(e => string.Equals(e.Name, name.Trim(), StringComparison.OrdinalIgnoreCase)))
                    AddEntryRole(CreditGroup.Performers, name, "", "Performer");
            }
        }
        if (raw.Writers != null)
        {
            foreach (var name in raw.Writers)
            {
                if (string.IsNullOrWhiteSpace(name)) continue;
                if (!result.WriterEntries.Any(e => string.Equals(e.Name, name.Trim(), StringComparison.OrdinalIgnoreCase)))
                    AddEntryRole(CreditGroup.Writers, name, "", "Writer");
            }
        }
        if (raw.Producers != null)
        {
            foreach (var name in raw.Producers)
            {
                if (string.IsNullOrWhiteSpace(name)) continue;
                if (!result.ProducerEntries.Any(e => string.Equals(e.Name, name.Trim(), StringComparison.OrdinalIgnoreCase)))
                    AddEntryRole(CreditGroup.Producers, name, "", "Producer");
            }
        }

        result.Performers = result.PerformerEntries.Select(e => e.Name).Distinct(StringComparer.OrdinalIgnoreCase).ToList();
        result.Writers = result.WriterEntries.Select(e => e.Name).Distinct(StringComparer.OrdinalIgnoreCase).ToList();
        result.Producers = result.ProducerEntries.Select(e => e.Name).Distinct(StringComparer.OrdinalIgnoreCase).ToList();

        return result;
    }

    public void ClearMemoryCache()
    {
        lock (_memLock)
        {
            _lruMap.Clear();
            _lruList.Clear();
        }
    }

    private bool TryGetCached(string key, out TrackCredits? credits)
    {
        long now = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
        lock (_memLock)
        {
            if (_lruMap.TryGetValue(key, out var node))
            {
                if (!IsExpired(node.Value.Found, node.Value.CachedAtUnix, now))
                {
                    _lruList.Remove(node);
                    _lruList.AddFirst(node);
                    credits = node.Value.Found && node.Value.Credits != null
                        ? CloneCredits(node.Value.Credits)
                        : null;
                    return true;
                }
                _lruList.Remove(node);
                _lruMap.Remove(key);
            }
        }

        var path = DiskFilePath(key);
        if (!File.Exists(path))
        {
            credits = null;
            return false;
        }

        var dto = SafeStorage.ReadJson<DiskDto>(path);
        if (dto.v != CacheVersion || dto.at <= 0 || IsExpired(dto.found, dto.at, now))
        {
            credits = null;
            return false;
        }

        var normalized = dto.found && dto.credits != null ? NormalizeCredits(dto.credits) : null;
        PutMemory(new CacheEntry
        {
            Key = key,
            Found = dto.found && normalized != null,
            CachedAtUnix = dto.at,
            Credits = normalized
        });

        credits = normalized != null ? CloneCredits(normalized) : null;
        return true;
    }

    private void StoreCache(string key, bool found, TrackCredits? credits)
    {
        long now = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
        var memEntry = new CacheEntry
        {
            Key = key,
            Found = found && credits != null,
            CachedAtUnix = now,
            Credits = credits != null ? CloneCredits(credits) : null
        };
        PutMemory(memEntry);

        try
        {
            var dto = new DiskDto
            {
                v = CacheVersion,
                found = memEntry.Found,
                at = now,
                credits = memEntry.Credits
            };
            SafeStorage.WriteJson(DiskFilePath(key), dto);
        }
        catch { }
    }

    private void PutMemory(CacheEntry entry)
    {
        lock (_memLock)
        {
            if (_lruMap.TryGetValue(entry.Key, out var existing))
            {
                _lruList.Remove(existing);
                _lruMap.Remove(entry.Key);
            }

            var node = new LinkedListNode<CacheEntry>(entry);
            _lruList.AddFirst(node);
            _lruMap[entry.Key] = node;

            while (_lruList.Count > MemoryCacheCapacity && _lruList.Last is { } tail)
            {
                _lruMap.Remove(tail.Value.Key);
                _lruList.RemoveLast();
            }
        }
    }

    private static bool IsExpired(bool found, long cachedAtUnix, long nowUnix)
    {
        long age = nowUnix - cachedAtUnix;
        if (age < 0) return true;
        return age >= (found ? HitTtlSec : MissTtlSec);
    }

    private string DiskFilePath(string key)
    {
        bool safe = key.Length is > 0 and <= 80 &&
                    key.All(c => char.IsAsciiLetterOrDigit(c) || c == '-' || c == '_');
        var fileName = safe ? $"{key}.json" : $"c{Fnv1a64(key):x16}.json";
        return Path.Combine(_cacheDir, fileName);
    }

    private static ulong Fnv1a64(string text)
    {
        ulong hash = 14695981039346656037UL;
        foreach (byte b in Encoding.UTF8.GetBytes(text))
        {
            hash ^= b;
            hash *= 1099511628211UL;
        }
        return hash;
    }

    private static string BuildCacheKey(Track track)
    {
        if (!string.IsNullOrWhiteSpace(track.Id))
            return track.Id.Trim();
        if (string.IsNullOrWhiteSpace(track.Name))
            return "";
        return $"{track.ArtistLine.Trim()}|{track.Name.Trim()}|{track.DurationMs / 1000}";
    }

    private static bool IsSpotifyTrackId(string? id)
    {
        if (string.IsNullOrWhiteSpace(id)) return false;
        if (id.StartsWith("spotify:track:", StringComparison.Ordinal)) return true;
        return !id.Contains(':') && id.Length == 22 && id.All(char.IsAsciiLetterOrDigit);
    }

    private static bool HasUsableCredits(TrackCredits? c)
    {
        if (c == null) return false;
        return c.PerformerEntries.Count > 0 ||
               c.WriterEntries.Count > 0 ||
               c.ProducerEntries.Count > 0 ||
               c.EngineerEntries.Count > 0 ||
               c.OtherEntries.Count > 0 ||
               c.Performers.Count > 0 ||
               c.Writers.Count > 0 ||
               c.Producers.Count > 0 ||
               !string.IsNullOrWhiteSpace(c.Label) ||
               !string.IsNullOrWhiteSpace(c.Copyright);
    }

    private static TrackCredits CloneCredits(TrackCredits src) => new()
    {
        Title = src.Title,
        Provider = src.Provider,
        Performers = [.. src.Performers],
        Writers = [.. src.Writers],
        Producers = [.. src.Producers],
        PerformerEntries = src.PerformerEntries.Select(e => new CreditEntry { Name = e.Name, ArtistId = e.ArtistId, Roles = [.. e.Roles] }).ToList(),
        WriterEntries = src.WriterEntries.Select(e => new CreditEntry { Name = e.Name, ArtistId = e.ArtistId, Roles = [.. e.Roles] }).ToList(),
        ProducerEntries = src.ProducerEntries.Select(e => new CreditEntry { Name = e.Name, ArtistId = e.ArtistId, Roles = [.. e.Roles] }).ToList(),
        EngineerEntries = src.EngineerEntries.Select(e => new CreditEntry { Name = e.Name, ArtistId = e.ArtistId, Roles = [.. e.Roles] }).ToList(),
        OtherEntries = src.OtherEntries.Select(e => new CreditEntry { Name = e.Name, ArtistId = e.ArtistId, Roles = [.. e.Roles] }).ToList(),
        Sources = [.. src.Sources],
        Label = src.Label,
        Copyright = src.Copyright
    };
}
