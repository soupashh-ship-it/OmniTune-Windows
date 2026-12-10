using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Net;
using System.Net.Http;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;
using System.Threading;
using System.Threading.Tasks;
using System.Xml.Linq;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Core.Storage;
using OmniTune.Services.Lyrics;

namespace OmniTune.Services.Podcasts;

public sealed class PodcastService
{
    private sealed class PodcastsStateDto
    {
        public List<PodcastShow> Subscriptions { get; set; } = [];
        public Dictionary<string, (long PosMs, bool Completed)> Progress { get; set; } = new(StringComparer.Ordinal);
        public Dictionary<string, string> DownloadedFiles { get; set; } = new(StringComparer.Ordinal);
        public long TotalSavedTimeMs { get; set; }
    }

    private readonly string _legacySubsFile = Path.Combine(AppPaths.PodcastsDir, "subscriptions.json");
    private readonly object _lock = new();
    private PodcastsStateDto _state = new();

    public List<PodcastShow> Subscriptions => _state.Subscriptions;
    public event Action? OnChanged;

    public PodcastService()
    {
        if (File.Exists(AppPaths.PodcastsStateFile))
            _state = SafeStorage.ReadJson<PodcastsStateDto>(AppPaths.PodcastsStateFile);
        else if (File.Exists(_legacySubsFile))
            _state.Subscriptions = SafeStorage.ReadJson<List<PodcastShow>>(_legacySubsFile);
        _state.Subscriptions ??= [];
        _state.Progress ??= new(StringComparer.Ordinal);
        _state.DownloadedFiles ??= new(StringComparer.Ordinal);
        // Hydrate episode states
        foreach (var sh in _state.Subscriptions)
        {
            foreach (var ep in sh.Episodes)
            {
                if (_state.Progress.TryGetValue(ep.Id, out var pr)) { ep.ProgressMs = pr.PosMs; ep.Completed = pr.Completed; }
                if (_state.DownloadedFiles.TryGetValue(ep.Id, out var lf) && File.Exists(lf)) ep.LocalFile = lf;
            }
        }
    }

    public static bool IsPlayedAt(long posMs, long durMs) =>
        durMs > 0 && ((double)posMs / durMs >= 0.95 || durMs - posMs <= 30_000);

    public (long PosMs, bool Completed) GetProgress(string episodeId)
    {
        lock (_lock) return _state.Progress.TryGetValue(episodeId, out var v) ? v : (0, false);
    }

    public string? GetDownloadedFile(string episodeId)
    {
        lock (_lock)
            return _state.DownloadedFiles.TryGetValue(episodeId, out var p) && File.Exists(p) ? p : null;
    }

    public long TotalSavedTimeMs { get { lock (_lock) return Math.Max(_state.TotalSavedTimeMs, _state.Subscriptions.Sum(s => s.SavedTimeMs)); } }

    public void AddSavedTimeMs(string feedUrl, long deltaMs)
    {
        if (deltaMs <= 0) return;
        lock (_lock)
        {
            _state.TotalSavedTimeMs += deltaMs;
            if (!string.IsNullOrEmpty(feedUrl))
            {
                var sh = _state.Subscriptions.FirstOrDefault(s => s.FeedUrl == feedUrl);
                if (sh != null) sh.SavedTimeMs += deltaMs;
            }
            Save();
        }
    }

    public void UpdateProgress(string episodeId, long posMs, long durMs)
    {
        if (string.IsNullOrEmpty(episodeId)) return;
        bool comp = IsPlayedAt(posMs, durMs);
        lock (_lock)
        {
            _state.Progress[episodeId] = (posMs, comp);
            foreach (var sh in _state.Subscriptions)
            {
                var ep = sh.Episodes.FirstOrDefault(e => e.Id == episodeId);
                if (ep != null) { ep.ProgressMs = posMs; ep.Completed = comp; }
            }
            Save();
        }
    }

    public void TogglePlayed(PodcastEpisode ep)
    {
        bool next = !ep.Completed;
        ep.Completed = next;
        ep.ProgressMs = next ? ep.DurationMs : 0;
        lock (_lock)
        {
            _state.Progress[ep.Id] = (ep.ProgressMs, ep.Completed);
            Save();
        }
        OnChanged?.Invoke();
    }

    public async Task<List<PodcastShow>> SearchDirectoryAsync(string query, CancellationToken ct = default)
    {
        var list = new List<PodcastShow>();
        try
        {
            var cc = string.IsNullOrEmpty(AppSettings.Current.Region) ? "US" : AppSettings.Current.Region;
            var url = string.IsNullOrWhiteSpace(query)
                ? $"https://itunes.apple.com/search?term=podcast&entity=podcast&limit=24&country={cc}"
                : $"https://itunes.apple.com/search?term={Uri.EscapeDataString(query)}&entity=podcast&limit=24";
            var json = await HttpHelper.Client.GetStringAsync(url, ct);
            using var doc = JsonDocument.Parse(json);
            if (doc.RootElement.TryGetProperty("results", out var res))
            {
                foreach (var item in res.EnumerateArray())
                {
                    var feed = item.TryGetProperty("feedUrl", out var f) ? (f.GetString() ?? "") : "";
                    if (string.IsNullOrEmpty(feed)) continue;
                    var art = item.TryGetProperty("artworkUrl600", out var a6) ? a6.GetString()
                        : item.TryGetProperty("artworkUrl100", out var a1) ? a1.GetString() : "";
                    list.Add(new PodcastShow
                    {
                        Id = feed,
                        FeedUrl = feed,
                        Name = item.TryGetProperty("collectionName", out var cn) ? (cn.GetString() ?? "") : "",
                        Publisher = item.TryGetProperty("artistName", out var an) ? (an.GetString() ?? "") : "",
                        Images = string.IsNullOrEmpty(art) ? [] : [new MediaImage { Url = art!, Width = 600, Height = 600 }]
                    });
                }
            }
        }
        catch (Exception ex) { AppLogger.Warn("Podcasts", $"Directory search error: {ex.Message}"); }
        return list;
    }

    public async Task<List<PodcastShow>> GetTopChartsAsync(CancellationToken ct = default)
    {
        var list = new List<PodcastShow>();
        try
        {
            var cc = (string.IsNullOrEmpty(AppSettings.Current.Region) ? "us" : AppSettings.Current.Region).ToLowerInvariant();
            var url = $"https://rss.applemarketingtools.com/api/v2/{cc}/podcasts/top/24/podcasts.json";
            var json = await HttpHelper.Client.GetStringAsync(url, ct);
            using var doc = JsonDocument.Parse(json);
            if (doc.RootElement.TryGetProperty("feed", out var f) && f.TryGetProperty("results", out var res))
            {
                foreach (var item in res.EnumerateArray())
                {
                    var aid = item.TryGetProperty("id", out var idEl) ? (idEl.GetString() ?? "") : "";
                    var art = item.TryGetProperty("artworkUrl100", out var arEl) ? (arEl.GetString() ?? "").Replace("100x100bb", "600x600bb") : "";
                    if (string.IsNullOrEmpty(aid)) continue;
                    list.Add(new PodcastShow
                    {
                        Id = $"apple:{aid}",
                        FeedUrl = $"apple:{aid}",
                        Name = item.TryGetProperty("name", out var nEl) ? (nEl.GetString() ?? "") : "",
                        Publisher = item.TryGetProperty("artistName", out var anEl) ? (anEl.GetString() ?? "") : "",
                        Images = string.IsNullOrEmpty(art) ? [] : [new MediaImage { Url = art, Width = 600, Height = 600 }]
                    });
                }
            }
        }
        catch { }
        return list.Count > 0 ? list : await SearchDirectoryAsync("", ct);
    }

    public async Task<string?> LookupFeedByAppleIdAsync(string appleId, CancellationToken ct = default)
    {
        var id = appleId.Replace("apple:", "", StringComparison.OrdinalIgnoreCase);
        try
        {
            var json = await HttpHelper.Client.GetStringAsync($"https://itunes.apple.com/lookup?id={Uri.EscapeDataString(id)}&entity=podcast", ct);
            using var doc = JsonDocument.Parse(json);
            if (doc.RootElement.TryGetProperty("results", out var res) && res.GetArrayLength() > 0)
                return res[0].TryGetProperty("feedUrl", out var f) ? f.GetString() : null;
        }
        catch { }
        return null;
    }

    public async Task<PodcastShow?> MatchSpotifyShowAsync(string name, string publisher, CancellationToken ct = default)
    {
        var cands = await SearchDirectoryAsync($"{name} {publisher}".Trim(), ct);
        PodcastShow? best = null;
        int bestScore = 0;
        var aTitle = LyricsWordSources.FoldTitle(name, true);
        var aPub = LyricsWordSources.FoldTitle(publisher, false);
        foreach (var c in cands)
        {
            var bTitle = LyricsWordSources.FoldTitle(c.Name, true);
            int s = 0;
            if (aTitle == bTitle) s = 100;
            else if (bTitle.Contains(aTitle) || aTitle.Contains(bTitle)) s = 78;
            if (!string.IsNullOrEmpty(aPub))
            {
                var bPub = LyricsWordSources.FoldTitle(c.Publisher, false);
                if (!string.IsNullOrEmpty(bPub) && !bPub.Contains(aPub) && !aPub.Contains(bPub)) s -= 25;
            }
            if (s >= 70 && s > bestScore) { bestScore = s; best = c; }
        }
        return best;
    }

    public async Task<PodcastShow?> FetchFeedAsync(string feedUrlOrApple, bool forceRefresh = false, CancellationToken ct = default)
    {
        try
        {
            var feedUrl = feedUrlOrApple;
            if (feedUrl.StartsWith("apple:", StringComparison.OrdinalIgnoreCase))
            {
                var resolved = await LookupFeedByAppleIdAsync(feedUrl, ct);
                if (string.IsNullOrEmpty(resolved)) return null;
                feedUrl = resolved;
            }

            string? xml = null;
            var cachePath = Path.Combine(AppPaths.PodcastCacheDir, SafeKey(feedUrl) + ".xml");
            if (!forceRefresh && File.Exists(cachePath) && DateTime.UtcNow - File.GetLastWriteTimeUtc(cachePath) < TimeSpan.FromMinutes(30))
                xml = await File.ReadAllTextAsync(cachePath, ct);

            if (string.IsNullOrEmpty(xml))
            {
                using var req = new HttpRequestMessage(HttpMethod.Get, feedUrl);
                req.Headers.TryAddWithoutValidation("User-Agent", "OmniTune/0.2.0 (+https://github.com/soupashh-ship-it/OmniTune-Windows)");
                using var resp = await HttpHelper.Client.SendAsync(req, ct);
                resp.EnsureSuccessStatusCode();
                xml = await resp.Content.ReadAsStringAsync(ct);
                try { Directory.CreateDirectory(AppPaths.PodcastCacheDir); await File.WriteAllTextAsync(cachePath, xml, ct); } catch { }
            }

            var doc = XDocument.Parse(xml);
            var channel = doc.Root?.Element("channel");
            if (channel == null) return null;

            XNamespace itunes = "http://www.itunes.com/dtds/podcast-1.0.dtd";
            XNamespace psc = "http://podlove.org/simple-chapters";
            XNamespace podcastNs = "https://podcastindex.org/namespace/1.0";
            XNamespace contentNs = "http://purl.org/rss/1.0/modules/content/";

            var existing = Subscriptions.FirstOrDefault(s => s.FeedUrl == feedUrl);
            var showImg = channel.Element(itunes + "image")?.Attribute("href")?.Value
                ?? channel.Element("image")?.Element("url")?.Value ?? "";

            var show = existing ?? new PodcastShow { Id = feedUrl, FeedUrl = feedUrl };
            show.Name = channel.Element("title")?.Value ?? show.Name;
            show.Publisher = channel.Element(itunes + "author")?.Value ?? show.Publisher;
            show.Description = HtmlToText(channel.Element("description")?.Value ?? "");
            if (!string.IsNullOrEmpty(showImg))
                show.Images = [new MediaImage { Url = showImg, Width = 600, Height = 600 }];

            var episodes = new List<PodcastEpisode>();
            var seenGuids = new HashSet<string>(StringComparer.Ordinal);
            foreach (var item in channel.Elements("item").Take(300))
            {
                var enc = item.Element("enclosure");
                var audioUrl = enc?.Attribute("url")?.Value ?? "";
                if (string.IsNullOrEmpty(audioUrl)) continue;
                var guid = item.Element("guid")?.Value ?? audioUrl;
                var epId = EpisodeId(feedUrl, guid);
                if (!seenGuids.Add(epId)) continue;

                var epImg = item.Element(itunes + "image")?.Attribute("href")?.Value ?? showImg;
                var durText = item.Element(itunes + "duration")?.Value ?? "";
                int durMs = ParseItunesDurationMs(durText);
                DateTimeOffset.TryParse(item.Element("pubDate")?.Value, out var pubDate);

                var chapters = new List<PodcastChapter>();
                var chNode = item.Element(psc + "chapters");
                if (chNode != null)
                {
                    foreach (var ch in chNode.Elements(psc + "chapter"))
                    {
                        chapters.Add(new PodcastChapter
                        {
                            Title = ch.Attribute("title")?.Value ?? "",
                            StartMs = ParseChapterTimeMs(ch.Attribute("start")?.Value ?? "0"),
                            ImageUrl = ch.Attribute("image")?.Value,
                            Url = ch.Attribute("href")?.Value
                        });
                    }
                    PodcastExtras.FinishChapters(chapters, durMs);
                }

                var chaptersUrl = item.Elements(podcastNs + "chapters").FirstOrDefault()?.Attribute("url")?.Value;
                var transcripts = item.Elements(podcastNs + "transcript")
                    .Take(4)
                    .Select(te => new TranscriptLink
                    {
                        Url = te.Attribute("url")?.Value ?? "",
                        MimeType = te.Attribute("type")?.Value ?? "",
                        Language = te.Attribute("language")?.Value ?? ""
                    })
                    .Where(t => !string.IsNullOrEmpty(t.Url))
                    .ToList();

                int.TryParse(item.Element(itunes + "season")?.Value, out int seasonNum);
                int.TryParse(item.Element(itunes + "episode")?.Value, out int epNum);
                var rawDesc = item.Element(contentNs + "encoded")?.Value ?? item.Element("description")?.Value ?? "";
                var prog = GetProgress(epId);
                var localFile = GetDownloadedFile(epId);

                episodes.Add(new PodcastEpisode
                {
                    Id = epId,
                    ShowId = feedUrl,
                    ShowName = show.Name,
                    Title = item.Element("title")?.Value ?? "Episode",
                    Description = HtmlToText(rawDesc),
                    AudioUrl = audioUrl,
                    MimeType = enc?.Attribute("type")?.Value ?? "",
                    PublishedAt = pubDate.ToUnixTimeSeconds(),
                    SeasonNumber = seasonNum,
                    EpisodeNumber = epNum,
                    ExplicitContent = string.Equals(item.Element(itunes + "explicit")?.Value, "yes", StringComparison.OrdinalIgnoreCase) ||
                                      string.Equals(item.Element(itunes + "explicit")?.Value, "true", StringComparison.OrdinalIgnoreCase),
                    DurationMs = durMs,
                    ProgressMs = prog.PosMs,
                    Completed = prog.Completed,
                    LocalFile = localFile,
                    Images = string.IsNullOrEmpty(epImg) ? show.Images : [new MediaImage { Url = epImg }],
                    Chapters = chapters,
                    ChaptersUrl = chaptersUrl,
                    TranscriptUrl = transcripts.FirstOrDefault()?.Url,
                    Transcripts = transcripts
                });
            }
            show.Episodes = episodes.OrderByDescending(e => e.PublishedAt).ToList();
            if (existing != null) Save();
            return show;
        }
        catch (Exception ex)
        {
            AppLogger.Warn("Podcasts", $"Feed parse failed {feedUrlOrApple}: {ex.Message}");
            return null;
        }
    }

    public async Task<string?> DownloadEpisodeAsync(PodcastEpisode ep, IProgress<double>? progress = null, CancellationToken ct = default)
    {
        try
        {
            var root = string.IsNullOrWhiteSpace(AppSettings.Current.DownloadsDir) ? AppPaths.DefaultDownloadsDir : AppSettings.Current.DownloadsDir;
            var datePrefix = ep.PublishedAt > 0 ? DateTimeOffset.FromUnixTimeSeconds(ep.PublishedAt).ToString("yyyy-MM-dd ") : "";
            var ext = ep.MimeType.Contains("mp4") || ep.AudioUrl.Contains(".m4a", StringComparison.OrdinalIgnoreCase) ? ".m4a" : ".mp3";
            var destDir = Path.Combine(root, "Podcasts", Sanitize(ep.ShowName));
            Directory.CreateDirectory(destDir);
            var target = Path.Combine(destDir, Sanitize(datePrefix + ep.Title) + ext);

            await global::OmniTune.Audio.AudioEngine.DownloadStreamAsync(ep.AudioUrl, target, (done, total) =>
            {
                if (total > 0) progress?.Report(Math.Clamp((double)done / total, 0, 1.0));
            }, ct);

            lock (_lock)
            {
                ep.LocalFile = target;
                _state.DownloadedFiles[ep.Id] = target;
                Save();
            }
            OnChanged?.Invoke();
            return target;
        }
        catch { return null; }
    }

    public void DeleteEpisodeDownload(PodcastEpisode ep)
    {
        lock (_lock)
        {
            if (_state.DownloadedFiles.TryGetValue(ep.Id, out var path) && File.Exists(path))
            {
                try { File.Delete(path); } catch { }
            }
            _state.DownloadedFiles.Remove(ep.Id);
            ep.LocalFile = null;
            Save();
        }
        OnChanged?.Invoke();
    }

    public async Task<int> ImportOpmlAsync(string path, CancellationToken ct = default)
    {
        int count = 0;
        var xml = await File.ReadAllTextAsync(path, ct);
        var doc = XDocument.Parse(xml);
        foreach (var outline in doc.Descendants("outline"))
        {
            var feed = outline.Attribute("xmlUrl")?.Value;
            if (string.IsNullOrWhiteSpace(feed)) continue;
            var show = await FetchFeedAsync(feed, ct: ct);
            if (show != null)
            {
                Subscribe(show);
                count++;
            }
        }
        return count;
    }

    public void ExportOpml(string path)
    {
        var outlines = Subscriptions.Select(s =>
            new XElement("outline",
                new XAttribute("type", "rss"),
                new XAttribute("text", s.Name),
                new XAttribute("title", s.Name),
                new XAttribute("xmlUrl", s.FeedUrl))).ToArray();
        var doc = new XDocument(new XElement("opml", new XAttribute("version", "2.0"),
            new XElement("head", new XElement("title", "OmniTune Podcasts")),
            new XElement("body", outlines)));
        doc.Save(path);
    }

    public List<PodcastEpisode> GetNewEpisodesAcrossSubscriptions() =>
        Subscriptions.SelectMany(s => s.Episodes)
            .OrderByDescending(e => e.PublishedAt)
            .Take(60)
            .ToList();

    public List<PodcastEpisode> GetDownloadedEpisodes() =>
        Subscriptions.SelectMany(s => s.Episodes)
            .Where(e => !string.IsNullOrEmpty(e.LocalFile) && File.Exists(e.LocalFile))
            .ToList();

    public void Subscribe(PodcastShow show)
    {
        lock (_lock)
        {
            if (Subscriptions.Any(s => s.FeedUrl == show.FeedUrl)) return;
            show.Subscribed = true;
            Subscriptions.Add(show);
            Save();
        }
        OnChanged?.Invoke();
    }

    public void Unsubscribe(string feedUrl)
    {
        lock (_lock)
        {
            Subscriptions.RemoveAll(s => s.FeedUrl == feedUrl);
            Save();
        }
        OnChanged?.Invoke();
    }

    public void Save()
    {
        lock (_lock) SafeStorage.WriteJson(AppPaths.PodcastsStateFile, _state);
    }

    private static string EpisodeId(string feedUrl, string guid)
    {
        var bytes = SHA256.HashData(Encoding.UTF8.GetBytes($"{feedUrl}\n{guid}"));
        return "podcast:" + Convert.ToHexString(bytes).ToLowerInvariant()[..16];
    }

    private static string SafeKey(string s) =>
        Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(s))).ToLowerInvariant()[..24];

    private static string Sanitize(string name)
    {
        foreach (var c in Path.GetInvalidFileNameChars()) name = name.Replace(c, '_');
        var s = string.IsNullOrWhiteSpace(name) ? "Unknown" : name.Trim().TrimEnd('.');
        return s.Length > 100 ? s[..100] : s;
    }

    private static string HtmlToText(string html)
    {
        if (string.IsNullOrWhiteSpace(html)) return "";
        var t = Regex.Replace(html, @"<\s*(br|p|div|li|/p|/div|/li)\b[^>]*>", "\n", RegexOptions.IgnoreCase);
        t = Regex.Replace(t, "<.*?>", " ");
        t = WebUtility.HtmlDecode(t);
        t = Regex.Replace(t, @"\n{3,}", "\n\n");
        return t.Trim();
    }

    private static int ParseItunesDurationMs(string s)
    {
        if (double.TryParse(s, out var secs)) return (int)(secs * 1000);
        var p = s.Split(':');
        if (p.Length == 2 && int.TryParse(p[0], out var m) && int.TryParse(p[1], out var sec))
            return (m * 60 + sec) * 1000;
        if (p.Length == 3 && int.TryParse(p[0], out var h) && int.TryParse(p[1], out var m2) && int.TryParse(p[2], out var sec2))
            return (h * 3600 + m2 * 60 + sec2) * 1000;
        return 0;
    }

    private static long ParseChapterTimeMs(string s) =>
        TimeSpan.TryParse(s, out var ts) ? (long)ts.TotalMilliseconds : 0;
}
