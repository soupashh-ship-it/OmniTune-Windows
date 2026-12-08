using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Net;
using System.Net.Http;
using System.Net.Http.Headers;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;
using System.Threading;
using System.Threading.Tasks;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Core.Storage;

namespace OmniTune.Services.Social;

public enum AiVerdict { No, Name, Listed, MarkedAi, MarkedNotAi }

public sealed record AiListSource(string Name, string Url, string License);

public sealed class AiListMeta
{
    public long FetchedAt { get; set; }
    public long CheckedAt { get; set; }
    public string Source { get; set; } = "";
    public string Etag { get; set; } = "";
    public int Entries { get; set; }
    public string Error { get; set; } = "";
}

public sealed class AiArtistCorrection
{
    public string Id { get; set; } = "";
    public string Name { get; set; } = "";
    public bool IsAi { get; set; }
    public long UpdatedAt { get; set; }
}

public sealed class AiArtistIndex
{
    public HashSet<string> Ids { get; } = new(StringComparer.Ordinal);
    public HashSet<string> WeakNames { get; } = new(StringComparer.Ordinal);
    public HashSet<string> NameOnly { get; } = new(StringComparer.Ordinal);
    public int Entries => Ids.Count + NameOnly.Count;

    public bool HasId(string? spotifyArtistId) => !string.IsNullOrEmpty(spotifyArtistId) && Ids.Contains(spotifyArtistId);
    public bool HasWeakName(string folded) => !string.IsNullOrEmpty(folded) && WeakNames.Contains(folded);
    public bool HasNameOnly(string folded) => !string.IsNullOrEmpty(folded) && NameOnly.Contains(folded);
}

/// <summary>
/// Downloads, caches, and matches community AI-artist blocklists (CennoxX, loved.music)
/// alongside per-artist user corrections ("Mark as AI" / "Not AI"), with ETag weekly refresh
/// and offline disk fallback (matches ShadeTube ContentFilter.cpp).
/// </summary>
public sealed class ContentFilterService
{
    private sealed class CorrectionsDto
    {
        public int version { get; set; } = 1;
        public List<AiArtistCorrection> artists { get; set; } = [];
    }

    public static IReadOnlyList<AiListSource> Sources { get; } =
    [
        new("CennoxX/spotify-ai-blocker", "https://raw.githubusercontent.com/CennoxX/spotify-ai-blocker/main/SpotifyAiArtists.csv", "MIT"),
        new("loved.music", "https://raw.githubusercontent.com/gounetmusic/loved-music-ai-artists/main/ai-artists.csv", "CC BY 4.0")
    ];

    public const long RefreshEverySec = 7L * 86400;
    public const long RetryAfterFailureSec = 6L * 3600;

    private readonly string _listFile = Path.Combine(AppPaths.CacheDir, "ai-artists.txt");
    private readonly string _metaFile = Path.Combine(AppPaths.CacheDir, "ai-artists.json");
    private readonly string _correctionsFile = Path.Combine(AppPaths.BaseDir, "content-filters.json");
    private readonly object _lock = new();

    private AiArtistIndex _index = new();
    private AiListMeta _meta = new();
    private List<AiArtistCorrection> _corrections = [];
    private bool _loaded;
    private int _refreshing;

    public event Action? OnChanged;

    public AiListMeta Meta
    {
        get { lock (_lock) { EnsureLoadedLocked(); return _meta; } }
    }

    public int EntryCount
    {
        get { lock (_lock) { EnsureLoadedLocked(); return _index.Entries; } }
    }

    public bool IsRefreshing => Volatile.Read(ref _refreshing) != 0;

    public List<AiArtistCorrection> GetCorrections()
    {
        lock (_lock)
        {
            EnsureLoadedLocked();
            return _corrections.Select(c => new AiArtistCorrection
            {
                Id = c.Id,
                Name = c.Name,
                IsAi = c.IsAi,
                UpdatedAt = c.UpdatedAt
            }).ToList();
        }
    }

    public void EnsureLoaded()
    {
        lock (_lock) EnsureLoadedLocked();
    }

    private void EnsureLoadedLocked()
    {
        if (_loaded) return;
        _loaded = true;

        if (File.Exists(_metaFile))
        {
            try
            {
                var m = JsonSerializer.Deserialize<AiListMeta>(File.ReadAllText(_metaFile));
                if (m != null) _meta = m;
            }
            catch { }
        }

        if (File.Exists(_listFile))
        {
            try
            {
                _index = ParseAiList(File.ReadAllText(_listFile));
                if (_meta.Entries == 0 && _index.Entries > 0)
                    _meta.Entries = _index.Entries;
            }
            catch { }
        }

        if (File.Exists(_correctionsFile))
        {
            try
            {
                var dto = JsonSerializer.Deserialize<CorrectionsDto>(File.ReadAllText(_correctionsFile));
                if (dto?.artists != null)
                    _corrections = dto.artists.Where(c => !string.IsNullOrEmpty(c.Id) || !string.IsNullOrEmpty(c.Name)).ToList();
            }
            catch { }
        }
    }

    public async Task RefreshIfDueAsync(bool force = false, CancellationToken ct = default)
    {
        lock (_lock) EnsureLoadedLocked();
        if (!force && AppSettings.Current.AiFilter == "off" && _index.Entries > 0) return;

        long now = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
        if (!force)
        {
            lock (_lock)
            {
                if (_meta.Entries > 0 && now - _meta.FetchedAt < RefreshEverySec) return;
                if (!string.IsNullOrEmpty(_meta.Error) && now - _meta.CheckedAt < RetryAfterFailureSec) return;
            }
        }

        if (Interlocked.Exchange(ref _refreshing, 1) != 0) return;
        OnChanged?.Invoke();
        try
        {
            AiListMeta curMeta;
            int curEntries;
            lock (_lock)
            {
                curMeta = new AiListMeta
                {
                    FetchedAt = _meta.FetchedAt,
                    CheckedAt = _meta.CheckedAt,
                    Source = _meta.Source,
                    Etag = _meta.Etag,
                    Entries = _meta.Entries,
                    Error = _meta.Error
                };
                curEntries = _index.Entries;
            }

            string lastError = "";
            foreach (var src in Sources)
            {
                try
                {
                    using var req = new HttpRequestMessage(HttpMethod.Get, src.Url);
                    req.Headers.Accept.Add(new MediaTypeWithQualityHeaderValue("text/csv"));
                    req.Headers.Accept.Add(new MediaTypeWithQualityHeaderValue("text/plain"));
                    req.Headers.TryAddWithoutValidation("User-Agent", "OmniTune/" + Shipping.UpdaterService.CurrentVersion);
                    if (curEntries > 0 && curMeta.Source == src.Name && !string.IsNullOrEmpty(curMeta.Etag))
                        req.Headers.TryAddWithoutValidation("If-None-Match", curMeta.Etag);

                    using var resp = await HttpHelper.Client.SendAsync(req, ct);
                    if (resp.StatusCode == HttpStatusCode.NotModified && curEntries > 0)
                    {
                        lock (_lock)
                        {
                            _meta.CheckedAt = now;
                            _meta.FetchedAt = now;
                            _meta.Error = "";
                            SaveMetaLocked();
                        }
                        AppLogger.Info("ContentFilter", $"AI artist blocklist unchanged ({src.Name}, {_index.Entries} entries)");
                        return;
                    }

                    if (!resp.IsSuccessStatusCode)
                    {
                        lastError = $"{src.Name}: HTTP {(int)resp.StatusCode}";
                        continue;
                    }

                    var body = await resp.Content.ReadAsStringAsync(ct);
                    var parsed = ParseAiList(body);
                    if (parsed.Entries == 0 || (curEntries > 100 && parsed.Entries < curEntries / 4))
                    {
                        lastError = $"{src.Name}: {parsed.Entries} entries";
                        continue;
                    }

                    string? etag = resp.Headers.ETag?.Tag;
                    if (string.IsNullOrEmpty(etag) && resp.Headers.TryGetValues("ETag", out var vals))
                        etag = vals.FirstOrDefault();

                    lock (_lock)
                    {
                        _index = parsed;
                        _meta = new AiListMeta
                        {
                            FetchedAt = now,
                            CheckedAt = now,
                            Source = src.Name,
                            Etag = etag ?? "",
                            Entries = parsed.Entries,
                            Error = ""
                        };
                        WriteAtomicText(_listFile, body);
                        SaveMetaLocked();
                    }
                    AppLogger.Info("ContentFilter", $"Loaded {parsed.Entries} AI artist entries from {src.Name}");
                    return;
                }
                catch (OperationCanceledException) { throw; }
                catch (Exception ex)
                {
                    lastError = $"{src.Name}: {ex.Message}";
                }
            }

            lock (_lock)
            {
                _meta.CheckedAt = now;
                _meta.Error = string.IsNullOrEmpty(lastError) ? "No AI blocklist source succeeded" : lastError;
                SaveMetaLocked();
            }
            AppLogger.Warn("ContentFilter", $"AI blocklist refresh failed: {_meta.Error}");
        }
        finally
        {
            Interlocked.Exchange(ref _refreshing, 0);
            OnChanged?.Invoke();
        }
    }

    public AiVerdict CheckArtist(ArtistRef artist)
    {
        if (string.IsNullOrEmpty(artist.Id) && string.IsNullOrEmpty(artist.Name))
            return AiVerdict.No;

        lock (_lock)
        {
            EnsureLoadedLocked();
            AiArtistCorrection? hit = null;
            if (!string.IsNullOrEmpty(artist.Id))
                hit = _corrections.FirstOrDefault(c => string.Equals(c.Id, artist.Id, StringComparison.OrdinalIgnoreCase));
            hit ??= _corrections.FirstOrDefault(c => CorrectionMatches(c, artist));
            if (hit != null)
                return hit.IsAi ? AiVerdict.MarkedAi : AiVerdict.MarkedNotAi;

            return CheckListVerdictLocked(artist);
        }
    }

    private AiVerdict CheckListVerdictLocked(ArtistRef artist)
    {
        if (_index.Entries == 0) return AiVerdict.No;
        bool isSpotify = artist.Id.StartsWith("spotify:artist:", StringComparison.OrdinalIgnoreCase);
        if (isSpotify && _index.HasId(artist.Id["spotify:artist:".Length..]))
            return AiVerdict.Listed;
        if (!isSpotify)
        {
            string directId = ExtractSpotifyArtistId(artist.Id);
            if (!string.IsNullOrEmpty(directId) && _index.HasId(directId))
                return AiVerdict.Listed;
        }
        if (string.IsNullOrEmpty(artist.Name)) return AiVerdict.No;
        string folded = FoldName(artist.Name);
        if (_index.HasNameOnly(folded)) return AiVerdict.Listed;
        if (!isSpotify && _index.HasWeakName(folded)) return AiVerdict.Name;
        return AiVerdict.No;
    }

    public static bool IsCertain(AiVerdict v) => v is AiVerdict.Listed or AiVerdict.MarkedAi;

    public bool IsAiArtist(ArtistRef artist) => IsCertain(CheckArtist(artist));

    public bool IsAiTrack(Track track) => track.Artists.Any(IsAiArtist);

    public bool IsLikelyAiTrack(Track track) =>
        track.Artists.Any(a => { var v = CheckArtist(a); return IsCertain(v) || v == AiVerdict.Name; });

    public bool ShouldHideTrack(Track track) =>
        AppSettings.Current.AiFilter == "hide" && (IsAiTrack(track) || track.IsAiArtist);

    public bool ShouldMarkTrack(Track track) =>
        AppSettings.Current.AiFilter != "off" && (IsAiTrack(track) || track.IsAiArtist);

    public bool KeepOutOfAutoPicks(Track track) =>
        AppSettings.Current.AiFilter != "off" && (IsLikelyAiTrack(track) || track.IsAiArtist);

    public void AnnotateTrack(Track? track)
    {
        if (track == null) return;
        track.IsAiArtist = IsAiTrack(track);
    }

    public void AnnotateTracks(IEnumerable<Track>? tracks)
    {
        if (tracks == null) return;
        foreach (var t in tracks) AnnotateTrack(t);
    }

    public List<Track> ApplyFilterToList(IEnumerable<Track> tracks)
    {
        var list = tracks.ToList();
        AnnotateTracks(list);
        if (AppSettings.Current.AiFilter == "hide")
            list.RemoveAll(t => t.IsAiArtist);
        return list;
    }

    public void SetCorrection(ArtistRef artist, bool? isAi)
    {
        if (string.IsNullOrEmpty(artist.Id) && string.IsNullOrEmpty(artist.Name)) return;
        lock (_lock)
        {
            EnsureLoadedLocked();
            _corrections.RemoveAll(c => CorrectionMatches(c, artist));
            if (isAi.HasValue)
            {
                _corrections.Insert(0, new AiArtistCorrection
                {
                    Id = artist.Id,
                    Name = artist.Name,
                    IsAi = isAi.Value,
                    UpdatedAt = DateTimeOffset.UtcNow.ToUnixTimeSeconds()
                });
            }
            SaveCorrectionsLocked();
        }
        AppLogger.Info("ContentFilter", $"AI artist override: '{artist.Name}' -> {(isAi.HasValue ? (isAi.Value ? "AI" : "Not AI") : "Cleared")}");
        OnChanged?.Invoke();
    }

    public void ClearCorrections()
    {
        lock (_lock)
        {
            EnsureLoadedLocked();
            _corrections.Clear();
            SaveCorrectionsLocked();
        }
        OnChanged?.Invoke();
    }

    private static bool CorrectionMatches(AiArtistCorrection c, ArtistRef a)
    {
        if (!string.IsNullOrEmpty(c.Id) && !string.IsNullOrEmpty(a.Id) && string.Equals(c.Id, a.Id, StringComparison.OrdinalIgnoreCase))
            return true;
        if (string.IsNullOrEmpty(c.Name) || string.IsNullOrEmpty(a.Name))
            return false;
        return string.Equals(FoldName(c.Name), FoldName(a.Name), StringComparison.Ordinal)
            && (string.IsNullOrEmpty(a.Id) || string.IsNullOrEmpty(c.Id) || !string.Equals(CatalogOf(c.Id), CatalogOf(a.Id), StringComparison.Ordinal));
    }

    private static string CatalogOf(string id)
    {
        int idx = id.IndexOf(':');
        return idx > 0 ? id[..idx].ToLowerInvariant() : "";
    }

    /// <summary>
    /// Parses CennoxX CSV, loved.music CSV/JSON, eye-wave TXT, or Spicetify JSON blocklists.
    /// </summary>
    public static AiArtistIndex ParseAiList(string text, Action? onSkipped = null)
    {
        var idx = new AiArtistIndex();
        if (string.IsNullOrWhiteSpace(text)) return idx;

        var namesById = new Dictionary<string, HashSet<string>>(StringComparer.Ordinal);
        void AddEntry(string rawId, string rawName)
        {
            string id = ExtractSpotifyArtistId(rawId);
            string folded = FoldName(rawName);
            if (!string.IsNullOrEmpty(id))
            {
                idx.Ids.Add(id);
                if (!string.IsNullOrEmpty(folded))
                {
                    if (!namesById.TryGetValue(id, out var set)) namesById[id] = set = new(StringComparer.Ordinal);
                    set.Add(folded);
                }
            }
            else if (string.IsNullOrWhiteSpace(rawId) && !string.IsNullOrEmpty(folded))
            {
                idx.NameOnly.Add(folded);
            }
            else
            {
                onSkipped?.Invoke();
            }
        }

        string trimmed = text.TrimStart();
        if (trimmed.StartsWith('{') || trimmed.StartsWith('['))
        {
            if (TryParseJsonList(trimmed, AddEntry))
            {
                BuildWeakNames(idx, namesById);
                return idx;
            }
        }

        int nameCol = -1, idCol = -1;
        bool first = true;
        using var sr = new StringReader(text);
        string? line;
        while ((line = sr.ReadLine()) != null)
        {
            line = line.Trim();
            if (line.Length == 0 || line[0] is '#' or '!') continue;

            if (first)
            {
                first = false;
                var hdrFields = SplitCsvLine(line);
                bool hasHeader = false;
                for (int i = 0; i < hdrFields.Count; i++)
                {
                    string h = hdrFields[i].Trim().ToLowerInvariant();
                    if (h is "artist" or "name" or "artist_name" or "artistname") { nameCol = i; hasHeader = true; }
                    else if (h is "id" or "spotify_id" or "artist_id" or "artistid" or "spotify" or "uri" or "spotify_uri" or "url") { idCol = i; hasHeader = true; }
                }
                if (hasHeader && string.IsNullOrEmpty(ExtractSpotifyArtistId(line)))
                    continue;
            }

            if (!line.Contains(','))
            {
                AddEntry(line, "");
                continue;
            }

            var fields = SplitCsvLine(line);
            if (idCol >= 0 || nameCol >= 0)
            {
                string rawId = idCol >= 0 && idCol < fields.Count ? fields[idCol] : "";
                string rawName = nameCol >= 0 && nameCol < fields.Count ? fields[nameCol] : "";
                if (string.IsNullOrEmpty(ExtractSpotifyArtistId(rawId)) && fields.Count > 2)
                {
                    // Unquoted artist names with commas push the id to the trailing field
                    string candidate = fields[^1];
                    if (!string.IsNullOrEmpty(ExtractSpotifyArtistId(candidate)))
                    {
                        rawId = candidate;
                        rawName = string.Join(", ", fields.Take(fields.Count - 1));
                    }
                }
                AddEntry(rawId, rawName);
            }
            else if (fields.Count >= 2)
            {
                string firstId = ExtractSpotifyArtistId(fields[0]);
                string lastId = ExtractSpotifyArtistId(fields[^1]);
                if (!string.IsNullOrEmpty(firstId))
                    AddEntry(firstId, fields.Count == 2 ? fields[1] : "");
                else if (!string.IsNullOrEmpty(lastId))
                    AddEntry(lastId, string.Join(", ", fields.Take(fields.Count - 1)));
                else
                    AddEntry(fields[1], fields[0]);
            }
        }

        BuildWeakNames(idx, namesById);
        return idx;
    }

    private static void BuildWeakNames(AiArtistIndex idx, Dictionary<string, HashSet<string>> namesById)
    {
        var counts = new Dictionary<string, int>(StringComparer.Ordinal);
        foreach (var set in namesById.Values)
            foreach (var n in set)
                counts[n] = counts.TryGetValue(n, out int cur) ? cur + 1 : 1;

        foreach (var (name, cnt) in counts)
        {
            if (cnt == 1 && name.Length >= 3)
                idx.WeakNames.Add(name);
        }
    }

    private static bool TryParseJsonList(string json, Action<string, string> addEntry)
    {
        try
        {
            using var doc = JsonDocument.Parse(json);
            var root = doc.RootElement;
            if (root.ValueKind == JsonValueKind.Object)
            {
                if (!root.TryGetProperty("artists", out var artProp)) return false;
                root = artProp;
            }
            if (root.ValueKind == JsonValueKind.Object)
            {
                foreach (var prop in root.EnumerateObject())
                {
                    if (prop.Value.ValueKind != JsonValueKind.False)
                        addEntry(prop.Name, "");
                }
                return true;
            }
            if (root.ValueKind != JsonValueKind.Array) return false;

            foreach (var item in root.EnumerateArray())
            {
                if (item.ValueKind == JsonValueKind.String)
                {
                    addEntry(item.GetString() ?? "", "");
                    continue;
                }
                if (item.ValueKind != JsonValueKind.Object) continue;

                static string Str(JsonElement e, string key) =>
                    e.TryGetProperty(key, out var p) && p.ValueKind == JsonValueKind.String ? (p.GetString() ?? "") : "";

                string id = Str(item, "id");
                if (string.IsNullOrEmpty(id)) id = Str(item, "spotify_id");
                if (string.IsNullOrEmpty(id)) id = Str(item, "artistId");
                if (string.IsNullOrEmpty(id)) id = Str(item, "uri");
                if (string.IsNullOrEmpty(id) && item.TryGetProperty("spotify", out var sp))
                {
                    if (sp.ValueKind == JsonValueKind.String) id = sp.GetString() ?? "";
                    else if (sp.ValueKind == JsonValueKind.Object)
                    {
                        id = Str(sp, "artistId");
                        if (string.IsNullOrEmpty(id)) id = Str(sp, "artistUri");
                    }
                }
                string name = Str(item, "name");
                if (string.IsNullOrEmpty(name)) name = Str(item, "artist");
                addEntry(id, name);
            }
            return true;
        }
        catch { return false; }
    }

    private static List<string> SplitCsvLine(string line)
    {
        var outList = new List<string>();
        var cur = new StringBuilder();
        bool quoted = false, wasQuoted = false;
        for (int i = 0; i < line.Length; i++)
        {
            char c = line[i];
            if (quoted)
            {
                if (c == '"')
                {
                    if (i + 1 < line.Length && line[i + 1] == '"') { cur.Append('"'); i++; }
                    else quoted = false;
                }
                else cur.Append(c);
            }
            else if (c == '"' && cur.ToString().Trim().Length == 0)
            {
                quoted = wasQuoted = true;
                cur.Clear();
            }
            else if (c == ',')
            {
                outList.Add(wasQuoted ? cur.ToString() : cur.ToString().Trim());
                cur.Clear();
                wasQuoted = false;
            }
            else cur.Append(c);
        }
        outList.Add(wasQuoted ? cur.ToString() : cur.ToString().Trim());
        return outList;
    }

    public static string ExtractSpotifyArtistId(string? raw)
    {
        if (string.IsNullOrWhiteSpace(raw)) return "";
        string s = raw.Trim();
        const string uriPrefix = "spotify:artist:";
        if (s.StartsWith(uriPrefix, StringComparison.OrdinalIgnoreCase))
            s = s[uriPrefix.Length..];
        else
        {
            int idx = s.IndexOf("/artist/", StringComparison.OrdinalIgnoreCase);
            if (idx >= 0) s = s[(idx + "/artist/".Length)..];
        }
        int q = s.IndexOfAny(['?', '#', '/', ':']);
        if (q >= 0) s = s[..q];
        return s.Length == 22 && s.All(IsBase62) ? s : "";
    }

    private static bool IsBase62(char c) => c is (>= '0' and <= '9') or (>= 'a' and <= 'z') or (>= 'A' and <= 'Z');

    public static string FoldName(string? name)
    {
        if (string.IsNullOrWhiteSpace(name)) return "";
        var replaced = name.Replace('ı', 'i').Replace('İ', 'i');
        var norm = replaced.Normalize(NormalizationForm.FormKD);
        var sb = new StringBuilder(norm.Length);
        bool prevSpace = true;
        foreach (char c in norm)
        {
            if (CharUnicodeInfo.GetUnicodeCategory(c) == UnicodeCategory.NonSpacingMark) continue;
            if (char.IsWhiteSpace(c))
            {
                if (!prevSpace) { sb.Append(' '); prevSpace = true; }
                continue;
            }
            sb.Append(char.ToLowerInvariant(c));
            prevSpace = false;
        }
        return sb.ToString().Trim();
    }

    private void SaveMetaLocked() => WriteAtomicText(_metaFile, JsonSerializer.Serialize(_meta));

    private void SaveCorrectionsLocked() => WriteAtomicText(_correctionsFile, JsonSerializer.Serialize(new CorrectionsDto
    {
        version = 1,
        artists = _corrections
    }));

    private static void WriteAtomicText(string path, string content)
    {
        try
        {
            var dir = Path.GetDirectoryName(path);
            if (!string.IsNullOrEmpty(dir)) Directory.CreateDirectory(dir);
            var tmp = path + ".tmp";
            File.WriteAllText(tmp, content, Encoding.UTF8);
            File.Move(tmp, path, overwrite: true);
        }
        catch { }
    }
}
