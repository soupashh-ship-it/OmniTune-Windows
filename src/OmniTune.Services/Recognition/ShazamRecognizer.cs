using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Net.Http;
using System.Text;
using System.Text.Json;
using System.Threading;
using System.Threading.Tasks;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Core.Storage;

namespace OmniTune.Services.Recognition;

public enum RecognitionSource
{
    System,
    Microphone
}

public sealed class RecognizedSong
{
    public string Key { get; set; } = "";
    public string Title { get; set; } = "";
    public string Artist { get; set; } = "";
    public string Album { get; set; } = "";
    public string Label { get; set; } = "";
    public string Year { get; set; } = "";
    public string Genre { get; set; } = "";
    public string Isrc { get; set; } = "";
    public string CoverUrl { get; set; } = "";
    public string AppleMusicUrl { get; set; } = "";
    public string ShazamUrl { get; set; } = "";
    public double OffsetSec { get; set; }
    public double TimeSkew { get; set; }
    public double FrequencySkew { get; set; }
}

public sealed class ShazamAnswer
{
    public RecognizedSong? Song { get; set; }
    public int RetryMs { get; set; }
    public string TagId { get; set; } = "";
}

public sealed class ShazamServiceException(int status, string message) : Exception(message)
{
    public int Status { get; } = status;
}

public sealed class RecognitionHistoryEntry
{
    public long TimestampUnix { get; set; }
    public RecognizedSong Song { get; set; } = new();
    public Track? Track { get; set; }
}

public static class ShazamRecognizer
{
    private static readonly string[] ArtistSeparators =
    [
        " featuring ", " feat. ", " feat ", " ft. ", " ft ", " with ",
        " & ", " x ", " X ", " and ", ", ", " / ", " + ", " vs. ", " vs "
    ];

    public static string BuildUrl(string uuid1, string uuid2) =>
        $"https://amp.shazam.com/discovery/v5/en-US/US/iphone/-/tag/{uuid1}/{uuid2}" +
        "?sync=true&webv3=true&sampling=true&connected=&shazamapiversion=v3&sharehub=true&hubv5minorversion=v5.1&hidelb=true&video=v3";

    public static string BuildBody(ShazamSignature sig, long timestampMs)
    {
        var payload = new
        {
            timezone = "Europe/London",
            signature = new
            {
                uri = sig.ToDataUri(),
                samplems = (long)(sig.Seconds * 1000.0)
            },
            timestamp = timestampMs,
            context = new { },
            geolocation = new { }
        };
        return JsonSerializer.Serialize(payload);
    }

    public static ShazamAnswer ParseAnswer(string json)
    {
        using var doc = JsonDocument.Parse(json);
        if (doc.RootElement.ValueKind != JsonValueKind.Object)
            throw new InvalidDataException("Shazam answer is not a JSON object");

        var root = doc.RootElement;
        var answer = new ShazamAnswer
        {
            TagId = GetString(root, "tagid"),
            RetryMs = (int)GetDouble(root, "retryms")
        };

        if (!root.TryGetProperty("matches", out var matches) ||
            matches.ValueKind != JsonValueKind.Array ||
            matches.GetArrayLength() == 0)
            return answer;

        if (!root.TryGetProperty("track", out var t) || t.ValueKind != JsonValueKind.Object)
            return answer;

        var song = new RecognizedSong
        {
            Key = GetString(t, "key"),
            Title = GetString(t, "title"),
            Artist = GetString(t, "subtitle"),
            Isrc = GetString(t, "isrc")
        };
        if (string.IsNullOrEmpty(song.Title)) return answer;

        if (t.TryGetProperty("genres", out var genres) && genres.ValueKind == JsonValueKind.Object)
            song.Genre = GetString(genres, "primary");

        if (t.TryGetProperty("images", out var images) && images.ValueKind == JsonValueKind.Object)
        {
            song.CoverUrl = GetString(images, "coverarthq");
            if (string.IsNullOrEmpty(song.CoverUrl))
                song.CoverUrl = GetString(images, "coverart");
        }

        if (t.TryGetProperty("sections", out var secs) && secs.ValueKind == JsonValueKind.Array)
        {
            foreach (var sec in secs.EnumerateArray())
            {
                if (GetString(sec, "type") != "SONG") continue;
                if (!sec.TryGetProperty("metadata", out var md) || md.ValueKind != JsonValueKind.Array) continue;
                foreach (var row in md.EnumerateArray())
                {
                    var key = GetString(row, "title");
                    var val = GetString(row, "text");
                    if (key == "Album") song.Album = val;
                    else if (key == "Label") song.Label = val;
                    else if (key == "Released") song.Year = val;
                }
            }
        }

        song.AppleMusicUrl = ExtractAppleMusicUrl(t);
        song.ShazamUrl = GetString(t, "url");
        if (string.IsNullOrEmpty(song.ShazamUrl) && !string.IsNullOrEmpty(song.Key))
            song.ShazamUrl = $"https://www.shazam.com/track/{song.Key}";

        var m0 = matches[0];
        song.OffsetSec = GetDouble(m0, "offset");
        song.TimeSkew = GetDouble(m0, "timeskew");
        song.FrequencySkew = GetDouble(m0, "frequencyskew");
        answer.Song = song;
        return answer;
    }

    public static async Task<ShazamAnswer> IdentifyAsync(ShazamSignature sig, CancellationToken ct)
    {
        long nowMs = DateTimeOffset.UtcNow.ToUnixTimeMilliseconds();
        string url = BuildUrl(Guid.NewGuid().ToString().ToUpperInvariant(), Guid.NewGuid().ToString().ToUpperInvariant());
        string body = BuildBody(sig, nowMs);

        using var req = new HttpRequestMessage(HttpMethod.Post, url)
        {
            Content = new StringContent(body, Encoding.UTF8, "application/json")
        };
        req.Headers.TryAddWithoutValidation("Accept", "*/*");
        req.Headers.TryAddWithoutValidation("Accept-Language", "en-US");
        req.Headers.TryAddWithoutValidation("X-Shazam-Platform", "IPHONE");
        req.Headers.TryAddWithoutValidation("X-Shazam-AppVersion", "14.1.0");
        req.Headers.TryAddWithoutValidation("User-Agent", "Dalvik/2.1.0 (Linux; U; Android 6.0.1; SM-G920F Build/MMB29K)");

        HttpResponseMessage resp;
        try
        {
            resp = await HttpHelper.NeutralClient.SendAsync(req, ct);
        }
        catch (OperationCanceledException) { throw; }
        catch (Exception ex)
        {
            throw new ShazamServiceException(0, ex.Message);
        }

        using (resp)
        {
            int status = (int)resp.StatusCode;
            string respText = await resp.Content.ReadAsStringAsync(ct);
            if (!resp.IsSuccessStatusCode)
            {
                AppLogger.Warn("Recognize", $"Shazam answered HTTP {status}");
                throw new ShazamServiceException(status, $"HTTP {status}");
            }
            try
            {
                return ParseAnswer(respText);
            }
            catch (Exception ex)
            {
                throw new ShazamServiceException(status, ex.Message);
            }
        }
    }

    private static string ExtractAppleMusicUrl(JsonElement track)
    {
        if (!track.TryGetProperty("hub", out var hub) || hub.ValueKind != JsonValueKind.Object) return "";
        static string Scan(JsonElement arr)
        {
            if (arr.ValueKind != JsonValueKind.Array) return "";
            foreach (var a in arr.EnumerateArray())
            {
                string uri = GetString(a, "uri");
                if (uri.StartsWith("https://music.apple.com/", StringComparison.OrdinalIgnoreCase))
                {
                    int q = uri.IndexOf('?');
                    return q >= 0 ? uri[..q] : uri;
                }
            }
            return "";
        }

        if (hub.TryGetProperty("options", out var opts) && opts.ValueKind == JsonValueKind.Array)
        {
            foreach (var opt in opts.EnumerateArray())
            {
                if (opt.ValueKind == JsonValueKind.Object && opt.TryGetProperty("actions", out var act))
                {
                    var u = Scan(act);
                    if (!string.IsNullOrEmpty(u)) return u;
                }
            }
        }
        return hub.TryGetProperty("actions", out var direct) ? Scan(direct) : "";
    }

    private static string GetString(JsonElement el, string prop)
    {
        if (el.ValueKind != JsonValueKind.Object || !el.TryGetProperty(prop, out var v)) return "";
        return v.ValueKind switch
        {
            JsonValueKind.String => v.GetString() ?? "",
            JsonValueKind.Number => v.GetRawText(),
            _ => ""
        };
    }

    private static double GetDouble(JsonElement el, string prop)
    {
        if (el.ValueKind != JsonValueKind.Object || !el.TryGetProperty(prop, out var v)) return 0.0;
        return v.ValueKind == JsonValueKind.Number && v.TryGetDouble(out double d) ? d : 0.0;
    }

    // ---- Title / Artist matching (1:1 Recognition.cpp) ----

    public static string SearchableTitle(string title)
    {
        if (string.IsNullOrWhiteSpace(title)) return "";
        string s = title.Trim();
        foreach (var ch in new[] { '(', '[' })
        {
            int idx = s.IndexOf(ch);
            if (idx > 0)
            {
                string tail = s[idx..].ToLowerInvariant();
                if (tail.Contains("feat") || tail.Contains("ft.") || tail.Contains("remaster") ||
                    tail.Contains("deluxe") || tail.Contains("version") || tail.Contains("edit") ||
                    tail.Contains("official") || tail.Contains("audio"))
                    s = s[..idx].Trim();
            }
        }
        int dash = s.IndexOf(" - ", StringComparison.Ordinal);
        if (dash > 0)
        {
            string tail = s[dash..].ToLowerInvariant();
            if (tail.Contains("remaster") || tail.Contains("live") || tail.Contains("acoustic") ||
                tail.Contains("single") || tail.Contains("radio edit"))
                s = s[..dash].Trim();
        }
        return s;
    }

    private static string LettersAndDigits(string text)
    {
        if (string.IsNullOrEmpty(text)) return "";
        string formD = text.Normalize(NormalizationForm.FormD);
        var sb = new StringBuilder(formD.Length);
        foreach (char c in formD)
        {
            if (CharUnicodeInfo.GetUnicodeCategory(c) == UnicodeCategory.NonSpacingMark) continue;
            if (char.IsLetterOrDigit(c)) sb.Append(char.ToLowerInvariant(c));
        }
        return sb.ToString();
    }

    public static string FoldTitle(string title)
    {
        string clean = SearchableTitle(title);
        string folded = LettersAndDigits(clean);
        return string.IsNullOrEmpty(folded) ? LettersAndDigits(title) : folded;
    }

    public static string FoldArtist(string artist) => LettersAndDigits(artist);

    public static List<string> SplitArtists(string credit)
    {
        var list = new List<string>();
        if (string.IsNullOrWhiteSpace(credit)) return list;
        string lower = credit.ToLowerInvariant();
        int start = 0;
        while (start < credit.Length)
        {
            int best = -1, len = 0;
            foreach (var sep in ArtistSeparators)
            {
                int at = lower.IndexOf(sep.ToLowerInvariant(), start, StringComparison.Ordinal);
                if (at >= 0 && (best < 0 || at < best || (at == best && sep.Length > len)))
                {
                    best = at;
                    len = sep.Length;
                }
            }
            string part = (best < 0 ? credit[start..] : credit[start..best]).Trim();
            if (!string.IsNullOrEmpty(part)) list.Add(part);
            if (best < 0) break;
            start = best + len;
        }
        if (list.Count == 0 && !string.IsNullOrWhiteSpace(credit)) list.Add(credit.Trim());
        return list;
    }

    public static int BestMatch(IReadOnlyList<Track> candidates, RecognizedSong song)
    {
        string title = FoldTitle(song.Title);
        if (string.IsNullOrEmpty(title)) return -1;

        var artists = SplitArtists(song.Artist).Select(FoldArtist).Where(x => x.Length > 0).ToList();
        string whole = FoldArtist(song.Artist);

        bool ArtistFits(Track t)
        {
            if (artists.Count == 0) return true;
            foreach (var rf in t.Artists)
            {
                string name = FoldArtist(rf.Name);
                if (string.IsNullOrEmpty(name)) continue;
                if (name == whole) return true;
                foreach (var a in artists)
                {
                    if (a == name ||
                        (a.Length >= 4 && name.Contains(a, StringComparison.Ordinal)) ||
                        (name.Length >= 4 && a.Contains(name, StringComparison.Ordinal)))
                        return true;
                }
            }
            return false;
        }

        int fallback = -1;
        for (int i = 0; i < candidates.Count; i++)
        {
            var t = candidates[i];
            if (string.IsNullOrEmpty(t.Name) || !ArtistFits(t)) continue;
            string name = FoldTitle(t.Name);
            if (name == title) return i;
            if (fallback < 0 && title.Length >= 4 && name.Length >= 4 &&
                (name.StartsWith(title, StringComparison.Ordinal) || title.StartsWith(name, StringComparison.Ordinal)))
                fallback = i;
        }
        return fallback;
    }

    public static string SearchQuery(RecognizedSong song)
    {
        var artists = SplitArtists(song.Artist);
        string artist = artists.Count > 0 ? artists[0] : song.Artist;
        string title = SearchableTitle(song.Title);
        if (string.IsNullOrEmpty(title)) title = song.Title;
        return string.IsNullOrEmpty(artist) ? title : $"{artist} {title}".Trim();
    }

    public static Track FallbackTrack(RecognizedSong song)
    {
        var artists = SplitArtists(song.Artist).Select(a => new ArtistRef { Name = a }).ToList();
        if (artists.Count == 0 && !string.IsNullOrEmpty(song.Artist))
            artists.Add(new ArtistRef { Name = song.Artist });

        string primaryArtist = artists.Count > 0 ? artists[0].Name : "";
        ulong h = 14695981039346656037UL;
        void Mix(string s)
        {
            foreach (char c in s)
            {
                h ^= char.ToLowerInvariant(c);
                h *= 1099511628211UL;
            }
        }
        Mix(song.Title);
        Mix("|");
        Mix(primaryArtist);

        var t = new Track
        {
            Id = $"import:{h:x16}",
            Name = song.Title,
            Artists = artists,
            Playable = true,
            Album = new AlbumRef
            {
                Name = song.Album,
                Images = string.IsNullOrEmpty(song.CoverUrl) ? [] : [new MediaImage { Url = song.CoverUrl, Width = 400, Height = 400 }]
            }
        };
        return t;
    }
}

public sealed class RecognitionHistory
{
    public const int MaxEntries = 20;
    private readonly string _filePath;
    public RecognitionSource Source { get; set; } = RecognitionSource.System;
    public List<RecognitionHistoryEntry> Entries { get; } = [];

    public RecognitionHistory(string? filePath = null)
    {
        _filePath = filePath ?? Path.Combine(AppPaths.BaseDir, "recognized.json");
        Load();
    }

    public void Load()
    {
        Entries.Clear();
        try
        {
            if (!File.Exists(_filePath)) return;
            var root = SafeStorage.ReadJson<HistoryFileModel>(_filePath);
            if (root == null) return;
            Source = string.Equals(root.Source, "microphone", StringComparison.OrdinalIgnoreCase)
                ? RecognitionSource.Microphone
                : RecognitionSource.System;
            foreach (var e in root.Songs.Take(MaxEntries))
            {
                if (!string.IsNullOrEmpty(e.Song.Title))
                    Entries.Add(e);
            }
        }
        catch { }
    }

    public void Save()
    {
        try
        {
            var data = new HistoryFileModel
            {
                Version = 1,
                Source = Source == RecognitionSource.Microphone ? "microphone" : "system",
                Songs = Entries
            };
            SafeStorage.WriteJson(_filePath, data);
        }
        catch { }
    }

    public void Add(RecognitionHistoryEntry entry)
    {
        string fTitle = ShazamRecognizer.FoldTitle(entry.Song.Title);
        string fArtist = ShazamRecognizer.FoldArtist(entry.Song.Artist);
        Entries.RemoveAll(e =>
            ShazamRecognizer.FoldTitle(e.Song.Title) == fTitle &&
            ShazamRecognizer.FoldArtist(e.Song.Artist) == fArtist);
        entry.Song.OffsetSec = 0;
        entry.Song.TimeSkew = 0;
        entry.Song.FrequencySkew = 0;
        Entries.Insert(0, entry);
        if (Entries.Count > MaxEntries)
            Entries.RemoveRange(MaxEntries, Entries.Count - MaxEntries);
        Save();
    }

    public void SetTrack(RecognizedSong song, Track track)
    {
        string fTitle = ShazamRecognizer.FoldTitle(song.Title);
        string fArtist = ShazamRecognizer.FoldArtist(song.Artist);
        foreach (var e in Entries)
        {
            if (ShazamRecognizer.FoldTitle(e.Song.Title) == fTitle &&
                ShazamRecognizer.FoldArtist(e.Song.Artist) == fArtist)
            {
                e.Track = track;
            }
        }
        Save();
    }

    public void Clear()
    {
        Entries.Clear();
        Save();
    }

    private sealed class HistoryFileModel
    {
        public int Version { get; set; } = 1;
        public string Source { get; set; } = "system";
        public List<RecognitionHistoryEntry> Songs { get; set; } = [];
    }
}
