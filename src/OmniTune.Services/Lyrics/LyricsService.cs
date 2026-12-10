using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Net.Http;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;
using System.Threading;
using System.Threading.Tasks;
using OmniTune.Core;
using OmniTune.Core.Models;

namespace OmniTune.Services.Lyrics;

public sealed class LyricsService
{
    public Func<string, CancellationToken, Task<string?>>? SpotifyLyricsLookup { get; set; }

    private static readonly SemaphoreSlim[] CacheLocks = Enumerable.Range(0, 32).Select(_ => new SemaphoreSlim(1, 1)).ToArray();
    private long _spotifyPausedUntilMs;

    private static string CacheKeyFor(Track t) => string.IsNullOrEmpty(t.Id) ? $"{t.ArtistLine}-{t.Name}" : t.Id;

    private static int AnswerRank(LyricsData l)
    {
        if (l.Instrumental || l.HasWordTiming) return 3;
        return l.Synced ? 2 : 1;
    }

    public async Task<LyricsData?> FetchBestAsync(Track track, CancellationToken ct = default)
    {
        var key = CacheKeyFor(track);
        var choice = LyricsStore.Instance.GetChoice(key);

        LyricsData? chosen = choice.Kind switch
        {
            LyricsChoiceKind.None => null,
            LyricsChoiceKind.Lrclib => await FetchLrclibRecordAsync(choice.LrclibId, ct),
            LyricsChoiceKind.File => LyricsLocalReader.ReadLyricsFile(LyricsStore.Instance.ResolveChoiceFilePath(choice) ?? ""),
            LyricsChoiceKind.Spotify => await FetchSpotifyChosenAsync(track, key, ct),
            LyricsChoiceKind.Source => await FetchSourceChosenAsync(track, key, choice.Source, ct),
            _ => null
        };

        if (choice.Kind == LyricsChoiceKind.None) return null;
        if (chosen != null)
        {
            FinalizeLoadedLyrics(chosen, key);
            return chosen;
        }

        // Local sidecar / embedded tags
        LyricsData? local = null;
        if (!string.IsNullOrEmpty(track.LocalPath))
        {
            local = LyricsLocalReader.ReadLocalForAudio(track.LocalPath);
            if (local != null && local.Synced)
            {
                FinalizeLoadedLyrics(local, key);
                return local;
            }
        }
        if (string.IsNullOrWhiteSpace(track.Name))
        {
            if (local != null) FinalizeLoadedLyrics(local, key);
            return local;
        }

        var online = await FetchOnlineChainAsync(track, key, ct);
        LyricsData? winner = (online != null && (online.Synced || online.Instrumental)) ? online : (local ?? online);
        if (winner != null) FinalizeLoadedLyrics(winner, key);
        return winner;
    }

    public async Task<List<LyricsData>> FetchCandidatesAsync(Track track, CancellationToken ct = default)
    {
        var list = new List<LyricsData>();
        var best = await FetchBestAsync(track, ct);
        if (best != null) list.Add(best);
        return list;
    }

    private static void FinalizeLoadedLyrics(LyricsData data, string cacheKey)
    {
        data.OffsetMs = LyricsStore.Instance.GetOffsetMs(cacheKey);
        if (string.IsNullOrEmpty(data.PlainText))
            data.PlainText = string.Join(Environment.NewLine, data.Lines.Select(l => l.Text));
        if (AppSettings.Current.LyricsRomanize)
        {
            var rom = LyricsRomanizer.RomanizeLyrics(data, cacheKey);
            for (int i = 0; i < data.Lines.Count && i < rom.Lines.Count; i++)
                if (!string.IsNullOrEmpty(rom.Lines[i])) data.Lines[i].Romanization = rom.Lines[i];
        }
    }

    private async Task<LyricsData?> FetchOnlineChainAsync(Track track, string cacheKey, CancellationToken ct)
    {
        var order = LyricsWordSources.EnabledSources(AppSettings.Current.LyricsSources);
        var sem = CacheLocks[Math.Abs(cacheKey.GetHashCode()) % CacheLocks.Length];
        await sem.WaitAsync(ct);
        try
        {
            var entry = LyricsStore.ReadCache(cacheKey) ?? new LyricsCacheEntry();
            if (entry.Found && entry.Lyrics != null)
            {
                var src = string.IsNullOrEmpty(entry.Lyrics.Source) ? LyricsWordSources.SourceLrclib : entry.Lyrics.Source;
                if (!order.Contains(src, StringComparer.OrdinalIgnoreCase))
                    entry = new LyricsCacheEntry();
                else if (!entry.TriedBy(src))
                    entry.Tried.Add(src);
            }

            LyricsData? best = entry.Found ? entry.Lyrics : null;
            int bestRank = best != null ? AnswerRank(best) : 0;
            bool changed = false;

            foreach (var id in order)
            {
                if (bestRank >= 3) break;
                if (bestRank == 2 && !LyricsWordSources.IsWordSource(id)) continue;
                if (entry.TriedBy(id)) continue;
                if (id == LyricsWordSources.SourceSpotify && (SpotifyLyricsLookup == null || !track.Id.StartsWith("spotify:track:", StringComparison.Ordinal)))
                    continue;

                var r = await AskProviderAsync(id, track, ct);
                if (r.Status != LyricsFetchStatus.Failed)
                {
                    entry.Tried.Add(id);
                    changed = true;
                }
                if (r.Status == LyricsFetchStatus.Found && r.Lyrics != null && (r.Lyrics.Lines.Count > 0 || r.Lyrics.Instrumental))
                {
                    if (string.IsNullOrEmpty(r.Lyrics.Source)) r.Lyrics.Source = id;
                    int rank = AnswerRank(r.Lyrics);
                    if (rank > bestRank)
                    {
                        best = r.Lyrics;
                        bestRank = rank;
                    }
                }
            }

            if (changed)
            {
                entry.Found = best != null;
                entry.Lyrics = best;
                LyricsStore.WriteCache(cacheKey, entry);
            }
            return best;
        }
        finally
        {
            sem.Release();
        }
    }

    private async Task<LyricsProviderResult> AskProviderAsync(string id, Track track, CancellationToken ct)
    {
        if (id == LyricsWordSources.SourceLrclib) return await FetchLrclibProviderAsync(track, ct);
        if (id == LyricsWordSources.SourceSpotify) return await FetchSpotifyProviderAsync(track, ct);
        if (LyricsWordSources.IsWordSource(id)) return await LyricsWordSources.AskWordSourceAsync(id, track, ct);
        return new(LyricsFetchStatus.NotFound, null);
    }

    private async Task<LyricsProviderResult> FetchSpotifyProviderAsync(Track track, CancellationToken ct)
    {
        long now = Environment.TickCount64;
        if (now < Interlocked.Read(ref _spotifyPausedUntilMs)) return new(LyricsFetchStatus.Failed, null);
        if (SpotifyLyricsLookup == null) return new(LyricsFetchStatus.Failed, null);
        try
        {
            var raw = await SpotifyLyricsLookup(track.Id, ct);
            if (string.IsNullOrEmpty(raw)) return new(LyricsFetchStatus.NotFound, null);
            var parsed = ParseSpotifyColorLyrics(raw);
            return parsed != null ? new(LyricsFetchStatus.Found, parsed) : new(LyricsFetchStatus.NotFound, null);
        }
        catch (HttpRequestException ex) when (ex.StatusCode is System.Net.HttpStatusCode.TooManyRequests or System.Net.HttpStatusCode.Forbidden)
        {
            Interlocked.Exchange(ref _spotifyPausedUntilMs, now + (ex.StatusCode == System.Net.HttpStatusCode.TooManyRequests ? 10 : 30) * 60_000L);
            return new(LyricsFetchStatus.Failed, null);
        }
        catch { return new(LyricsFetchStatus.Failed, null); }
    }

    private async Task<LyricsData?> FetchSpotifyChosenAsync(Track track, string key, CancellationToken ct)
    {
        if (SpotifyLyricsLookup == null || !track.Id.StartsWith("spotify:track:", StringComparison.Ordinal)) return null;
        var cached = LyricsStore.ReadCache($"{key}~spotify");
        if (cached != null) return cached.Found ? cached.Lyrics : null;
        var r = await FetchSpotifyProviderAsync(track, ct);
        if (r.Status == LyricsFetchStatus.Failed) return null;
        LyricsStore.WriteCache($"{key}~spotify", new LyricsCacheEntry
        {
            Found = r.Status == LyricsFetchStatus.Found && r.Lyrics != null,
            Lyrics = r.Lyrics,
            Tried = [LyricsWordSources.SourceSpotify]
        });
        return r.Lyrics;
    }

    private static async Task<LyricsData?> FetchSourceChosenAsync(Track track, string key, string source, CancellationToken ct)
    {
        if (!LyricsWordSources.IsWordSource(source)) return null;
        var cached = LyricsStore.ReadCache($"{key}~{source}");
        if (cached is { Found: true, Lyrics: not null }) return cached.Lyrics;
        var r = await LyricsWordSources.AskWordSourceAsync(source, track, ct);
        if (r.Status == LyricsFetchStatus.Found && r.Lyrics != null)
        {
            r.Lyrics.Source = source;
            LyricsStore.WriteCache($"{key}~{source}", new LyricsCacheEntry { Found = true, Lyrics = r.Lyrics, Tried = [source] });
            return r.Lyrics;
        }
        return null;
    }

    // ---- LRCLIB exact + search + record lookup + Picker Multi-Source Search ---------------------------------

    private static async Task<LyricsProviderResult> FetchLrclibProviderAsync(Track track, CancellationToken ct)
    {
        try
        {
            int durSec = track.DurationMs > 0 ? track.DurationMs / 1000 : 0;
            var getUrl = $"https://lrclib.net/api/get?track_name={Uri.EscapeDataString(track.Name)}&artist_name={Uri.EscapeDataString(track.ArtistLine)}" +
                         (!string.IsNullOrEmpty(track.Album.Name) ? $"&album_name={Uri.EscapeDataString(track.Album.Name)}" : "") +
                         (durSec > 0 ? $"&duration={durSec}" : "");
            using var req = new HttpRequestMessage(HttpMethod.Get, getUrl);
            req.Headers.TryAddWithoutValidation("User-Agent", LyricsWordSources.LrclibUserAgent);
            using var resp = await HttpHelper.Client.SendAsync(req, ct);
            if (resp.IsSuccessStatusCode)
            {
                using var doc = JsonDocument.Parse(await resp.Content.ReadAsStringAsync(ct));
                var l = FromLrclibRecord(doc.RootElement);
                if (l != null) return new(LyricsFetchStatus.Found, l);
            }
            else if ((int)resp.StatusCode is not (404 or 400))
            {
                return new(LyricsFetchStatus.Failed, null);
            }

            var searchUrl = $"https://lrclib.net/api/search?track_name={Uri.EscapeDataString(track.Name)}" +
                            (!string.IsNullOrEmpty(track.ArtistLine) ? $"&artist_name={Uri.EscapeDataString(track.ArtistLine)}" : "");
            using var sReq = new HttpRequestMessage(HttpMethod.Get, searchUrl);
            sReq.Headers.TryAddWithoutValidation("User-Agent", LyricsWordSources.LrclibUserAgent);
            using var sResp = await HttpHelper.Client.SendAsync(sReq, ct);
            if ((int)sResp.StatusCode == 404) return new(LyricsFetchStatus.NotFound, null);
            if (!sResp.IsSuccessStatusCode) return new(LyricsFetchStatus.Failed, null);

            using var sDoc = JsonDocument.Parse(await sResp.Content.ReadAsStringAsync(ct));
            var picked = PickFromLrclibSearch(sDoc.RootElement, durSec);
            return picked != null ? new(LyricsFetchStatus.Found, picked) : new(LyricsFetchStatus.NotFound, null);
        }
        catch { return new(LyricsFetchStatus.Failed, null); }
    }

    private static async Task<LyricsData?> FetchLrclibRecordAsync(long id, CancellationToken ct)
    {
        if (id <= 0) return null;
        var cached = LyricsStore.ReadCache($"lrclib-{id}");
        if (cached is { Found: true, Lyrics: not null }) return cached.Lyrics;
        try
        {
            using var req = new HttpRequestMessage(HttpMethod.Get, $"https://lrclib.net/api/get/{id}");
            req.Headers.TryAddWithoutValidation("User-Agent", LyricsWordSources.LrclibUserAgent);
            using var resp = await HttpHelper.Client.SendAsync(req, ct);
            if (!resp.IsSuccessStatusCode) return null;
            using var doc = JsonDocument.Parse(await resp.Content.ReadAsStringAsync(ct));
            var l = FromLrclibRecord(doc.RootElement);
            if (l != null) LyricsStore.WriteCache($"lrclib-{id}", new LyricsCacheEntry { Found = true, Lyrics = l, Tried = [LyricsWordSources.SourceLrclib] });
            return l;
        }
        catch { return null; }
    }

    public async Task<List<LyricsSearchHit>> SearchPickerHitsAsync(Track track, string queryText, CancellationToken ct = default)
    {
        var q = string.IsNullOrWhiteSpace(queryText) ? $"{track.ArtistLine} {track.Name}".Trim() : queryText.Trim();
        var lrclibTask = SearchLrclibHitsAsync(q, track.DurationMs > 0 ? track.DurationMs / 1000 : 0, ct);

        var enabledWord = LyricsWordSources.EnabledSources(AppSettings.Current.LyricsSources)
            .Where(LyricsWordSources.IsWordSource)
            .ToList();
        var wordTasks = enabledWord.Select(src => LyricsWordSources.SearchWordSourceAsync(src, track, queryText.Trim(), ct)).ToList();

        await Task.WhenAll(new Task[] { lrclibTask }.Concat(wordTasks));

        var all = new List<LyricsSearchHit>();
        foreach (var wt in wordTasks) all.AddRange(wt.Result);
        all.AddRange(lrclibTask.Result);
        return all;
    }

    private static async Task<List<LyricsSearchHit>> SearchLrclibHitsAsync(string q, int durSec, CancellationToken ct)
    {
        var hits = new List<LyricsSearchHit>();
        if (string.IsNullOrWhiteSpace(q)) return hits;
        try
        {
            using var req = new HttpRequestMessage(HttpMethod.Get, $"https://lrclib.net/api/search?q={Uri.EscapeDataString(q)}");
            req.Headers.TryAddWithoutValidation("User-Agent", LyricsWordSources.LrclibUserAgent);
            using var resp = await HttpHelper.Client.SendAsync(req, ct);
            if (!resp.IsSuccessStatusCode) return hits;
            using var doc = JsonDocument.Parse(await resp.Content.ReadAsStringAsync(ct));
            if (doc.RootElement.ValueKind != JsonValueKind.Array) return hits;
            foreach (var r in doc.RootElement.EnumerateArray())
            {
                var l = FromLrclibRecord(r);
                if (l == null || l.LrclibId <= 0) continue;
                double d = r.TryGetProperty("duration", out var dEl) && dEl.TryGetDouble(out var dv) ? dv : 0;
                hits.Add(new LyricsSearchHit
                {
                    Id = l.LrclibId,
                    Title = r.TryGetProperty("trackName", out var tn) ? (tn.GetString() ?? "") : "",
                    Artist = r.TryGetProperty("artistName", out var an) ? (an.GetString() ?? "") : "",
                    Album = r.TryGetProperty("albumName", out var al) ? (al.GetString() ?? "") : "",
                    DurationSec = d > 0 ? (int)Math.Round(d) : 0,
                    Synced = l.Synced,
                    Instrumental = l.Instrumental,
                    Lyrics = l
                });
            }
            if (durSec > 0)
            {
                hits = hits.OrderByDescending(h => h.DurationSec > 0 && Math.Abs(h.DurationSec - durSec) <= 5)
                    .ThenByDescending(h => h.Synced)
                    .ThenBy(h => h.DurationSec > 0 ? Math.Abs(h.DurationSec - durSec) : int.MaxValue)
                    .ToList();
            }
        }
        catch { }
        return hits;
    }

    private static LyricsData? FromLrclibRecord(JsonElement r)
    {
        if (r.ValueKind != JsonValueKind.Object) return null;
        long id = r.TryGetProperty("id", out var iEl) && iEl.TryGetInt64(out var iv) ? iv : 0;
        if (r.TryGetProperty("instrumental", out var inst) && inst.ValueKind == JsonValueKind.True)
            return new LyricsData { Source = LyricsWordSources.SourceLrclib, LrclibId = id, Instrumental = true };

        var synced = r.TryGetProperty("syncedLyrics", out var sl) && sl.ValueKind == JsonValueKind.String ? sl.GetString() : null;
        if (!string.IsNullOrWhiteSpace(synced))
        {
            var l = ParseLrc(synced!, LyricsWordSources.SourceLrclib);
            l.LrclibId = id;
            if (LyricsWordSources.IsPlausible(l)) return l;
        }
        var plain = r.TryGetProperty("plainLyrics", out var pl) && pl.ValueKind == JsonValueKind.String ? pl.GetString() : null;
        if (!string.IsNullOrWhiteSpace(plain))
        {
            var l = PlainToLyrics(plain!, LyricsWordSources.SourceLrclib);
            l.LrclibId = id;
            if (LyricsWordSources.IsPlausible(l)) return l;
        }
        return null;
    }

    private static LyricsData? PickFromLrclibSearch(JsonElement arr, int durationSec)
    {
        if (arr.ValueKind != JsonValueKind.Array) return null;
        LyricsData? bestSynced = null, bestOther = null;
        double bestSyncedDiff = 1e9, bestOtherDiff = 1e9;
        foreach (var r in arr.EnumerateArray())
        {
            double diff = 0;
            if (durationSec > 0)
            {
                double d = r.TryGetProperty("duration", out var dEl) && dEl.TryGetDouble(out var dv) ? dv : -1;
                if (d < 0) continue;
                diff = Math.Abs(d - durationSec);
                if (diff > 5) continue;
            }
            var parsed = FromLrclibRecord(r);
            if (parsed == null) continue;
            if (parsed.Synced && diff < bestSyncedDiff) { bestSynced = parsed; bestSyncedDiff = diff; }
            else if (!parsed.Synced && diff < bestOtherDiff) { bestOther = parsed; bestOtherDiff = diff; }
        }
        return bestSynced ?? bestOther;
    }

    // ---- Spotify color-lyrics parser (with alternatives translations & ♪ instrumental gap) -----------------

    public static LyricsData? ParseSpotifyColorLyrics(string json)
    {
        try
        {
            using var doc = JsonDocument.Parse(json);
            if (!doc.RootElement.TryGetProperty("lyrics", out var lyr) ||
                !lyr.TryGetProperty("lines", out var linesArr)) return null;

            var syncType = lyr.TryGetProperty("syncType", out var st) ? (st.GetString() ?? "") : "";
            bool synced = syncType is "LINE_SYNCED" or "SYLLABLE_SYNCED";
            var lang = lyr.TryGetProperty("language", out var lg) && lg.ValueKind == JsonValueKind.String ? (lg.GetString() ?? "") : "";
            if (lang == "und") lang = "";

            var kept = new List<(LyricLine Line, int OrigIdx)>();
            int idx = 0;
            foreach (var line in linesArr.EnumerateArray())
            {
                long ms = -1;
                if (synced && line.TryGetProperty("startTimeMs", out var msProp))
                {
                    if (msProp.ValueKind == JsonValueKind.String) long.TryParse(msProp.GetString(), out ms);
                    else if (msProp.ValueKind == JsonValueKind.Number) ms = msProp.GetInt64();
                    if (ms < 0) { idx++; continue; }
                }
                var words = line.TryGetProperty("words", out var wp) && wp.ValueKind == JsonValueKind.String ? (wp.GetString() ?? "").Trim() : "";
                if (words == "♪") words = "";
                kept.Add((new LyricLine { TimeMs = ms, Text = words }, idx));
                idx++;
            }

            if (synced)
                kept = kept.OrderBy(x => x.Line.TimeMs).ToList();
            else
            {
                while (kept.Count > 0 && string.IsNullOrEmpty(kept[^1].Line.Text)) kept.RemoveAt(kept.Count - 1);
                while (kept.Count > 0 && string.IsNullOrEmpty(kept[0].Line.Text)) kept.RemoveAt(0);
            }
            if (!kept.Any(k => !string.IsNullOrEmpty(k.Line.Text))) return null;

            var data = new LyricsData
            {
                Source = LyricsWordSources.SourceSpotify,
                Synced = synced,
                Language = lang,
                Lines = kept.Select(k => k.Line).ToList()
            };

            if (lyr.TryGetProperty("alternatives", out var alts) && alts.ValueKind == JsonValueKind.Array)
            {
                foreach (var a in alts.EnumerateArray())
                {
                    var aLang = a.TryGetProperty("language", out var al) && al.ValueKind == JsonValueKind.String ? (al.GetString() ?? "") : "";
                    if (string.IsNullOrEmpty(aLang) || !a.TryGetProperty("lines", out var aLines) || aLines.ValueKind != JsonValueKind.Array) continue;
                    int arrLen = aLines.GetArrayLength();
                    var list = new List<string>(kept.Count);
                    bool any = false;
                    foreach (var (line, orig) in kept)
                    {
                        var val = !string.IsNullOrEmpty(line.Text) && orig < arrLen && aLines[orig].ValueKind == JsonValueKind.String
                            ? (aLines[orig].GetString() ?? "").Trim() : "";
                        if (val == "♪") val = "";
                        any |= !string.IsNullOrEmpty(val);
                        list.Add(val);
                    }
                    if (any) data.Translations[aLang] = list;
                }
            }

            data.PlainText = string.Join(Environment.NewLine, data.Lines.Select(l => l.Text));
            return data;
        }
        catch { return null; }
    }

    public async Task<List<(string Title, string Artist, string Snippet)>> SearchByLyricLineAsync(string snippet, CancellationToken ct = default)
    {
        var hits = new List<(string Title, string Artist, string Snippet)>();
        var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);

        void AddHit(string t, string a, string s)
        {
            if (string.IsNullOrWhiteSpace(t)) return;
            var key = $"{t.Trim()}|{a.Trim()}";
            if (seen.Add(key)) hits.Add((t.Trim(), a.Trim(), s.Trim()));
        }

        // 1. Genius Lyric Search API (ShadeTube primary)
        try
        {
            using var gReq = new HttpRequestMessage(HttpMethod.Get, $"https://genius.com/api/search/lyric?q={Uri.EscapeDataString(snippet)}&per_page=8");
            using var gResp = await HttpHelper.Client.SendAsync(gReq, ct);
            if (gResp.IsSuccessStatusCode)
            {
                using var doc = JsonDocument.Parse(await gResp.Content.ReadAsStringAsync(ct));
                if (doc.RootElement.TryGetProperty("response", out var respEl) &&
                    respEl.TryGetProperty("sections", out var secs))
                {
                    foreach (var sec in secs.EnumerateArray())
                    {
                        if (!sec.TryGetProperty("hits", out var arr)) continue;
                        foreach (var h in arr.EnumerateArray())
                        {
                            if (!h.TryGetProperty("result", out var resEl)) continue;
                            var t = resEl.TryGetProperty("title", out var tp) ? (tp.GetString() ?? "") : "";
                            var a = resEl.TryGetProperty("primary_artist", out var pa) && pa.TryGetProperty("name", out var pan)
                                ? (pan.GetString() ?? "")
                                : "";
                            var snip = snippet;
                            if (h.TryGetProperty("highlights", out var hl) && hl.ValueKind == JsonValueKind.Array && hl.GetArrayLength() > 0 &&
                                hl[0].TryGetProperty("value", out var hv))
                                snip = hv.GetString() ?? snippet;
                            AddHit(t, a, snip);
                        }
                    }
                }
            }
        }
        catch { }

        // 2. LRCLIB lyric line fallback
        try
        {
            using var req = new HttpRequestMessage(HttpMethod.Get, $"https://lrclib.net/api/search?q={Uri.EscapeDataString(snippet)}");
            req.Headers.TryAddWithoutValidation("User-Agent", LyricsWordSources.LrclibUserAgent);
            using var resp = await HttpHelper.Client.SendAsync(req, ct);
            if (resp.IsSuccessStatusCode)
            {
                using var doc = JsonDocument.Parse(await resp.Content.ReadAsStringAsync(ct));
                foreach (var item in doc.RootElement.EnumerateArray().Take(15))
                {
                    var track = item.TryGetProperty("trackName", out var tn) ? (tn.GetString() ?? "") : "";
                    var artist = item.TryGetProperty("artistName", out var an) ? (an.GetString() ?? "") : "";
                    var plain = item.TryGetProperty("plainLyrics", out var pl) ? (pl.GetString() ?? "") : "";
                    var line = plain.Split('\n').FirstOrDefault(l => l.Contains(snippet, StringComparison.OrdinalIgnoreCase)) ?? snippet;
                    AddHit(track, artist, line);
                }
            }
        }
        catch { }
        return hits;
    }

    // ---- Enhanced LRC Parser & Exporter (multi-timestamp, [offset:], word end-marks, [ti:]/[ar:]/[al:]) -----

    public static LyricsData PlainToLyrics(string text, string source = LyricsWordSources.SourceLrclib)
    {
        var lines = text.TrimStart('\uFEFF').Split(['\r', '\n'])
            .Select(l => new LyricLine { TimeMs = -1, Text = l.Trim() })
            .ToList();
        while (lines.Count > 0 && string.IsNullOrEmpty(lines[^1].Text)) lines.RemoveAt(lines.Count - 1);
        while (lines.Count > 0 && string.IsNullOrEmpty(lines[0].Text)) lines.RemoveAt(0);
        return new LyricsData
        {
            Source = source,
            Synced = false,
            Lines = lines,
            PlainText = string.Join(Environment.NewLine, lines.Select(l => l.Text))
        };
    }

    public static LyricsData ParseLrc(string text, string source = LyricsWordSources.SourceLrclib)
    {
        text = (text ?? "").TrimStart('\uFEFF');
        var data = new LyricsData { Source = source };
        var untimed = new List<string>();
        int offsetMs = 0;

        foreach (var raw in text.Split(["\r\n", "\n", "\r"], StringSplitOptions.None))
        {
            var line = raw.Trim();
            var times = new List<long>();
            bool metadata = false;

            while (line.Length > 0 && line[0] == '[')
            {
                int close = line.IndexOf(']');
                if (close <= 1) break;
                var tag = line[1..close].Trim();
                long t = TryParseTimestampMs(tag);
                if (t >= 0)
                {
                    times.Add(t);
                }
                else if (times.Count == 0)
                {
                    int colon = tag.IndexOf(':');
                    if (colon < 0) break; // "[Chorus]" -> lyrics text
                    var k = tag[..colon].Trim().ToLowerInvariant();
                    if (k == "offset" && int.TryParse(tag[(colon + 1)..].Trim(), NumberStyles.Integer, CultureInfo.InvariantCulture, out var off))
                        offsetMs = off;
                    metadata = true;
                }
                else break;
                line = line[(close + 1)..];
            }

            if (times.Count > 0)
            {
                var body = line.Trim();
                string? singer = null;
                var voice = LyricVoice.One;
                if (body.StartsWith("v1:", StringComparison.OrdinalIgnoreCase)) { singer = "v1"; body = body[3..].Trim(); }
                else if (body.StartsWith("v2:", StringComparison.OrdinalIgnoreCase)) { singer = "v2"; voice = LyricVoice.Two; body = body[3..].Trim(); }
                else if (body.StartsWith("both:", StringComparison.OrdinalIgnoreCase)) { singer = "both"; voice = LyricVoice.Both; body = body[5..].Trim(); }

                var parsedWords = ParseEnhancedWords(body, times[0], out var cleanText);
                for (int i = 0; i < times.Count; i++)
                {
                    data.Lines.Add(new LyricLine
                    {
                        TimeMs = times[i],
                        Text = cleanText,
                        Singer = singer,
                        Voice = voice,
                        Words = i == 0 ? parsedWords : []
                    });
                }
            }
            else if (!metadata)
            {
                untimed.Add(line);
            }
        }

        if (data.Lines.Count == 0)
            return PlainToLyrics(string.Join('\n', untimed), source);

        if (offsetMs != 0)
        {
            foreach (var l in data.Lines)
            {
                l.TimeMs = Math.Max(0, l.TimeMs - offsetMs);
                foreach (var w in l.Words) w.StartMs = Math.Max(0, w.StartMs - offsetMs);
            }
        }

        data.Lines = data.Lines.OrderBy(l => l.TimeMs).ToList();
        for (int i = 0; i < data.Lines.Count - 1; i++)
            data.Lines[i].EndMs = data.Lines[i + 1].TimeMs;
        if (data.Lines.Count > 0) data.Lines[^1].EndMs = data.Lines[^1].TimeMs + 5000;
        data.Synced = data.Lines.Count > 0;
        data.WordSynced = data.HasWordTiming;
        data.PlainText = string.Join(Environment.NewLine, data.Lines.Select(l => l.Text));
        return data;
    }

    private static List<LyricWord> ParseEnhancedWords(string body, long lineMs, out string cleanText)
    {
        var pieces = new List<LyricWord> { new() { StartMs = lineMs, EndMs = -1, Text = "" } };
        bool timed = false;
        for (int i = 0; i < body.Length; i++)
        {
            if (body[i] == '<')
            {
                int close = body.IndexOf('>', i + 1);
                if (close > i + 1)
                {
                    long t = TryParseTimestampMs(body[(i + 1)..close]);
                    if (t >= 0)
                    {
                        timed = true;
                        pieces.Add(new LyricWord { StartMs = t, EndMs = -1, Text = "" });
                        i = close;
                        continue;
                    }
                }
            }
            pieces[^1].Text += body[i];
        }

        if (timed)
        {
            for (int i = 1; i < pieces.Count; i++)
            {
                if (!string.IsNullOrWhiteSpace(pieces[i].Text)) continue;
                int j = i;
                while (j > 0 && string.IsNullOrWhiteSpace(pieces[j - 1].Text)) j--;
                if (j == 0) continue;
                if (pieces[j - 1].EndMs < 0 && pieces[i].StartMs >= pieces[j - 1].StartMs)
                    pieces[j - 1].EndMs = pieces[i].StartMs;
                if (i + 1 < pieces.Count)
                {
                    pieces[j - 1].Text += pieces[i].Text;
                    pieces[i].Text = "";
                }
            }
        }

        while (pieces.Count > 0 && string.IsNullOrWhiteSpace(pieces[0].Text)) pieces.RemoveAt(0);
        while (pieces.Count > 0 && string.IsNullOrWhiteSpace(pieces[^1].Text)) pieces.RemoveAt(pieces.Count - 1);
        if (pieces.Count > 0)
        {
            pieces[0].Text = pieces[0].Text.TrimStart(' ', '\t');
            pieces[^1].Text = pieces[^1].Text.TrimEnd(' ', '\t', '\r');
        }
        pieces.RemoveAll(p => p.Text.Length == 0);
        cleanText = string.Concat(pieces.Select(p => p.Text));
        return timed && pieces.Count > 1 ? pieces : [];
    }

    public static string ExportToLrc(LyricsData data, string? title = null, string? artist = null, string? album = null)
    {
        var sb = new StringBuilder();
        void AddTag(string k, string? v)
        {
            if (string.IsNullOrWhiteSpace(v)) return;
            sb.AppendLine($"[{k}:{v.Replace('\n', ' ').Replace(']', ')')}]");
        }
        AddTag("ti", title);
        AddTag("ar", artist);
        AddTag("al", album);
        if (sb.Length > 0) sb.AppendLine("[by:OmniTune]");

        foreach (var l in data.Lines)
        {
            if (!data.Synced || l.TimeMs < 0)
            {
                sb.AppendLine(l.Text);
                continue;
            }
            sb.Append($"[{FormatStamp(l.TimeMs)}]");
            if (l.Words.Count == 0)
            {
                sb.AppendLine(l.Text);
            }
            else
            {
                foreach (var w in l.Words)
                    sb.Append($"<{FormatStamp(w.StartMs)}>{w.Text}");
                if (l.Words[^1].EndMs > l.Words[^1].StartMs)
                    sb.Append($"<{FormatStamp(l.Words[^1].EndMs)}>");
                sb.AppendLine();
            }
        }
        return sb.ToString();
    }

    private static string FormatStamp(long ms)
    {
        ms = Math.Max(0, ms);
        return $"{ms / 60000:D2}:{ms / 1000 % 60:D2}.{ms % 1000 / 10:D2}";
    }

    private static long TryParseTimestampMs(string t)
    {
        if (string.IsNullOrWhiteSpace(t)) return -1;
        var m = Regex.Match(t.Trim(), @"^(\d{1,4}):(\d{1,2})(?:[\.:](\d{1,3}))?$");
        if (!m.Success) return -1;
        long mins = long.Parse(m.Groups[1].Value);
        long secs = long.Parse(m.Groups[2].Value);
        if (secs > 59) return -1;
        long frac = 0;
        var f = m.Groups[3].Value;
        if (f.Length > 0)
        {
            frac = long.Parse(f);
            if (f.Length == 1) frac *= 100;
            else if (f.Length == 2) frac *= 10;
        }
        return (mins * 60 + secs) * 1000 + frac;
    }
}
