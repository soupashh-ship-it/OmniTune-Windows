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

namespace OmniTune.Services.Podcasts;

public static class PodcastExtras
{
    public static List<PodcastChapter> ParseChaptersJson(string json)
    {
        var outList = new List<PodcastChapter>();
        if (string.IsNullOrWhiteSpace(json)) return outList;
        try
        {
            using var doc = JsonDocument.Parse(json);
            if (!doc.RootElement.TryGetProperty("chapters", out var arr) || arr.ValueKind != JsonValueKind.Array) return outList;
            foreach (var c in arr.EnumerateArray())
            {
                if (c.ValueKind != JsonValueKind.Object) continue;
                if (c.TryGetProperty("toc", out var tocEl) && tocEl.ValueKind == JsonValueKind.False) continue;
                if (!c.TryGetProperty("startTime", out var stEl) || stEl.ValueKind != JsonValueKind.Number) continue;
                long startMs = (long)Math.Round(stEl.GetDouble() * 1000.0);
                long endMs = c.TryGetProperty("endTime", out var enEl) && enEl.ValueKind == JsonValueKind.Number
                    ? (long)Math.Round(enEl.GetDouble() * 1000.0) : -1;
                var img = Str(c, "img");
                var url = Str(c, "url");
                outList.Add(new PodcastChapter
                {
                    StartMs = startMs,
                    EndMs = endMs,
                    Title = Str(c, "title"),
                    ImageUrl = IsHttp(img) ? img : null,
                    Url = IsHttp(url) ? url : null
                });
            }
        }
        catch { }
        return outList;
    }

    public static List<PodcastChapter> ParseId3Chapters(ReadOnlySpan<byte> tag)
    {
        var list = new List<PodcastChapter>();
        if (tag.Length < 10 || tag[0] != (byte)'I' || tag[1] != (byte)'D' || tag[2] != (byte)'3') return list;
        int ver = tag[3];
        if (ver is < 3 or > 4) return list;
        byte flags = tag[5];
        int totalSize = Math.Min(tag.Length - 10, Synchsafe(tag, 6));
        var body = tag.Slice(10, totalSize);
        int pos = 0;
        if ((flags & 0x40) != 0 && body.Length >= 4)
        {
            int ext = ver == 4 ? Synchsafe(body, 0) : Be32(body, 0) + 4;
            pos += Math.Min(ext, body.Length);
        }

        var ctocOrder = new List<string>();
        var chapById = new Dictionary<string, PodcastChapter>(StringComparer.Ordinal);
        while (pos + 10 <= body.Length)
        {
            if (body[pos] == 0) break;
            var fid = Encoding.ASCII.GetString(body.Slice(pos, 4));
            int fSize = ver == 4 ? Synchsafe(body, pos + 4) : Be32(body, pos + 4);
            pos += 10;
            if (fSize <= 0 || pos + fSize > body.Length) break;
            var fData = body.Slice(pos, fSize);
            pos += fSize;

            if (fid == "CHAP")
            {
                int p = 0;
                var elemId = ReadNullTerminatedAscii(fData, ref p);
                if (p + 16 > fData.Length) continue;
                long startMs = (uint)Be32(fData, p);
                long endMs = (uint)Be32(fData, p + 4);
                p += 16; // start, end, startOff, endOff
                string title = "";
                string? url = null;
                while (p + 10 <= fData.Length)
                {
                    if (fData[p] == 0) break;
                    var subId = Encoding.ASCII.GetString(fData.Slice(p, 4));
                    int subSize = ver == 4 ? Synchsafe(fData, p + 4) : Be32(fData, p + 4);
                    p += 10;
                    if (subSize <= 0 || p + subSize > fData.Length) break;
                    var subData = fData.Slice(p, subSize);
                    p += subSize;
                    if (subId == "TIT2" && subData.Length > 1 && string.IsNullOrEmpty(title))
                        title = DecodeTextFrame(subData);
                    else if (subId == "WXXX" && subData.Length > 2 && url == null)
                    {
                        var rawUrl = DecodeTextFrame(subData);
                        if (IsHttp(rawUrl)) url = rawUrl;
                    }
                }
                var ch = new PodcastChapter { StartMs = startMs, EndMs = endMs == 0xFFFFFFFF ? -1 : endMs, Title = title, Url = url };
                list.Add(ch);
                if (!string.IsNullOrEmpty(elemId)) chapById[elemId] = ch;
            }
            else if (fid == "CTOC" && ctocOrder.Count == 0 && fData.Length > 4)
            {
                int p = 0;
                _ = ReadNullTerminatedAscii(fData, ref p);
                if (p + 2 <= fData.Length)
                {
                    byte cFlags = fData[p];
                    byte count = fData[p + 1];
                    p += 2;
                    if ((cFlags & 0x03) == 0x03) // top-level + ordered
                    {
                        for (int i = 0; i < count && p < fData.Length; i++)
                            ctocOrder.Add(ReadNullTerminatedAscii(fData, ref p));
                    }
                }
            }
        }

        if (ctocOrder.Count > 0)
        {
            var ordered = ctocOrder.Where(chapById.ContainsKey).Select(k => chapById[k]).ToList();
            if (ordered.Count > 0) return ordered;
        }
        return list;
    }

    public static List<PodcastChapter> ParseMp4Chapters(ReadOnlySpan<byte> data)
    {
        var list = new List<PodcastChapter>();
        // Locate "chpl" atom (Nero chapter list under moov/udta)
        for (int i = 4; i + 12 <= data.Length; i++)
        {
            if (data[i] == (byte)'c' && data[i + 1] == (byte)'h' && data[i + 2] == (byte)'p' && data[i + 3] == (byte)'l')
            {
                int boxSize = Be32(data, i - 4);
                int boxEnd = Math.Min(data.Length, (i - 4) + boxSize);
                int p = i + 4 + 5; // version(1)+flags(3)+reserved(1)
                if (p >= boxEnd) continue;
                int count = data[p++];
                for (int c = 0; c < count && p + 9 <= boxEnd; c++)
                {
                    ulong t100ns = ((ulong)Be32(data, p) << 32) | (uint)Be32(data, p + 4);
                    long ms = (long)(t100ns / 10000UL);
                    int len = data[p + 8];
                    p += 9;
                    if (p + len > boxEnd) break;
                    var title = Encoding.UTF8.GetString(data.Slice(p, len)).Trim();
                    p += len;
                    list.Add(new PodcastChapter { StartMs = ms, EndMs = -1, Title = title });
                }
                if (list.Count > 0) return list;
            }
        }
        return list;
    }

    public static void FinishChapters(List<PodcastChapter> chapters, long durationMs)
    {
        chapters.RemoveAll(c => c.StartMs < 0);
        chapters.Sort((a, b) => a.StartMs.CompareTo(b.StartMs));
        for (int i = chapters.Count - 1; i > 0; i--)
            if (chapters[i].StartMs == chapters[i - 1].StartMs) chapters.RemoveAt(i);
        for (int i = 0; i < chapters.Count - 1; i++)
            chapters[i].EndMs = chapters[i + 1].StartMs;
        if (chapters.Count > 0 && chapters[^1].EndMs < 0)
            chapters[^1].EndMs = durationMs > 0 ? durationMs : chapters[^1].StartMs + 60000;
        if (chapters.Count == 1 && chapters[0].StartMs == 0 && (durationMs <= 0 || chapters[0].EndMs >= durationMs - 2000))
            chapters.Clear();
    }

    public static async Task<List<PodcastChapter>> LoadChaptersForEpisodeAsync(PodcastEpisode ep, CancellationToken ct = default)
    {
        var result = ep.Chapters.Select(c => new PodcastChapter
        {
            StartMs = c.StartMs,
            EndMs = c.EndMs,
            Title = c.Title,
            ImageUrl = c.ImageUrl,
            Url = c.Url
        }).ToList();

        if (result.Count == 0 && !string.IsNullOrEmpty(ep.ChaptersUrl) && IsHttp(ep.ChaptersUrl))
        {
            try
            {
                var json = await HttpHelper.Client.GetStringAsync(ep.ChaptersUrl, ct);
                result = ParseChaptersJson(json);
            }
            catch { }
        }

        if (result.Count == 0 && !string.IsNullOrEmpty(ep.LocalFile) && File.Exists(ep.LocalFile))
        {
            try
            {
                using var fs = new FileStream(ep.LocalFile, FileMode.Open, FileAccess.Read, FileShare.ReadWrite);
                var buf = new byte[(int)Math.Min(fs.Length, 512 * 1024)];
                int read = fs.Read(buf, 0, buf.Length);
                if (read > 16)
                {
                    result = ParseId3Chapters(buf.AsSpan(0, read));
                    if (result.Count == 0) result = ParseMp4Chapters(buf.AsSpan(0, read));
                }
            }
            catch { }
        }

        FinishChapters(result, ep.DurationMs);
        return result;
    }

    // ---- Transcripts (SRT, VTT, JSON Podcasting 2.0, HTML -> synced LyricsData) ----------------------------

    public static async Task<LyricsData?> FetchTranscriptAsLyricsAsync(PodcastEpisode ep, CancellationToken ct = default)
    {
        var links = new List<TranscriptLink>(ep.Transcripts);
        if (links.Count == 0 && !string.IsNullOrEmpty(ep.TranscriptUrl))
            links.Add(new TranscriptLink { Url = ep.TranscriptUrl });

        var ordered = links
            .Where(l => IsHttp(l.Url))
            .OrderByDescending(l => TranscriptPref(l.MimeType, l.Url))
            .ToList();

        foreach (var l in ordered)
        {
            try
            {
                var text = await HttpHelper.Client.GetStringAsync(l.Url, ct);
                var lyr = ParseTranscriptToLyrics(text, l.MimeType, l.Url);
                if (lyr != null && lyr.Lines.Count > 0) return lyr;
            }
            catch { }
        }
        return null;
    }

    public static LyricsData? ParseTranscriptToLyrics(string text, string? mimeType, string? url)
    {
        if (string.IsNullOrWhiteSpace(text)) return null;
        var kind = DetectTranscriptKind(mimeType, url);
        var cues = new List<TranscriptCue>();

        if (kind == "vtt")
        {
            cues = ParseSrtOrVtt(text);
        }
        else if (kind == "srt")
        {
            cues = ParseSrtOrVtt(text);
        }
        else if (kind == "json")
        {
            try
            {
                using var doc = JsonDocument.Parse(text);
                if (doc.RootElement.TryGetProperty("segments", out var segs) && segs.ValueKind == JsonValueKind.Array)
                {
                    foreach (var s in segs.EnumerateArray())
                    {
                        long st = s.TryGetProperty("startTime", out var stEl) && stEl.ValueKind == JsonValueKind.Number ? (long)(stEl.GetDouble() * 1000) : -1;
                        long en = s.TryGetProperty("endTime", out var enEl) && enEl.ValueKind == JsonValueKind.Number ? (long)(enEl.GetDouble() * 1000) : -1;
                        var spk = Str(s, "speaker");
                        var body = Str(s, "body").Trim();
                        if (string.IsNullOrEmpty(body)) continue;
                        if (cues.Count > 0 && cues[^1].Speaker == spk && cues[^1].Text.Length < 90 &&
                            st >= 0 && cues[^1].EndMs >= 0 && st - cues[^1].EndMs < 1500)
                        {
                            cues[^1].Text += " " + body;
                            if (en > cues[^1].EndMs) cues[^1].EndMs = en;
                        }
                        else cues.Add(new TranscriptCue { StartMs = st, EndMs = en, Speaker = spk, Text = body });
                    }
                }
            }
            catch { }
        }
        else
        {
            foreach (var raw in text.Split(['\r', '\n'], StringSplitOptions.RemoveEmptyEntries))
            {
                var plain = Regex.Replace(raw, "<[^>]+>", " ").Trim();
                if (!string.IsNullOrWhiteSpace(plain)) cues.Add(new TranscriptCue { StartMs = -1, Text = plain });
            }
        }

        if (cues.Count == 0) return null;
        bool synced = cues.Any(c => c.StartMs >= 0);
        string lastSpeaker = "";
        var lines = new List<LyricLine>();
        foreach (var c in cues.OrderBy(x => x.StartMs))
        {
            var txt = c.Text;
            if (!string.IsNullOrEmpty(c.Speaker) && c.Speaker != lastSpeaker)
            {
                txt = $"{c.Speaker}: {txt}";
                lastSpeaker = c.Speaker;
            }
            lines.Add(new LyricLine { TimeMs = c.StartMs, EndMs = c.EndMs, Text = txt });
        }

        return new LyricsData
        {
            Source = "Podcast Transcript",
            Synced = synced,
            Lines = lines,
            PlainText = string.Join(Environment.NewLine, lines.Select(l => l.Text))
        };
    }

    private static List<TranscriptCue> ParseSrtOrVtt(string text)
    {
        var cues = new List<TranscriptCue>();
        var blocks = Regex.Split(text.TrimStart('\uFEFF'), @"\r?\n\r?\n+");
        var tsRe = new Regex(@"(?:(\d+):)?(\d{2}):(\d{2})[,\.](\d{3})\s*-->\s*(?:(\d+):)?(\d{2}):(\d{2})[,\.](\d{3})");
        foreach (var blk in blocks)
        {
            var lines = blk.Split(['\r', '\n'], StringSplitOptions.RemoveEmptyEntries);
            int tsIdx = -1;
            Match? m = null;
            for (int i = 0; i < lines.Length; i++)
            {
                var cm = tsRe.Match(lines[i]);
                if (cm.Success) { tsIdx = i; m = cm; break; }
            }
            if (tsIdx < 0 || m == null) continue;

            long ParseTs(int off)
            {
                long h = m.Groups[off].Success ? long.Parse(m.Groups[off].Value) : 0;
                long min = long.Parse(m.Groups[off + 1].Value);
                long sec = long.Parse(m.Groups[off + 2].Value);
                long ms = long.Parse(m.Groups[off + 3].Value);
                return ((h * 3600) + (min * 60) + sec) * 1000 + ms;
            }
            long startMs = ParseTs(1);
            long endMs = ParseTs(5);
            var rawBody = string.Join(" ", lines.Skip(tsIdx + 1));
            string spk = "";
            var vMatch = Regex.Match(rawBody, @"<v\s+([^>]+)>");
            if (vMatch.Success) spk = vMatch.Groups[1].Value.Trim();
            var clean = Regex.Replace(rawBody, @"<[^>]+>", "").Trim();
            if (!string.IsNullOrEmpty(clean))
                cues.Add(new TranscriptCue { StartMs = startMs, EndMs = endMs, Speaker = spk, Text = clean });
        }
        return cues;
    }

    private static string DetectTranscriptKind(string? mime, string? url)
    {
        var m = (mime ?? "").ToLowerInvariant();
        var u = (url ?? "").ToLowerInvariant();
        if (m.Contains("vtt") || u.EndsWith(".vtt")) return "vtt";
        if (m.Contains("subrip") || m.Contains("srt") || u.EndsWith(".srt")) return "srt";
        if (m.Contains("json") || u.EndsWith(".json")) return "json";
        return "text";
    }

    private static int TranscriptPref(string mime, string url) => DetectTranscriptKind(mime, url) switch
    {
        "vtt" => 4,
        "srt" => 3,
        "json" => 2,
        _ => 1
    };

    private static bool IsHttp(string? u) =>
        !string.IsNullOrEmpty(u) && (u.StartsWith("https://", StringComparison.OrdinalIgnoreCase) || u.StartsWith("http://", StringComparison.OrdinalIgnoreCase));

    private static string Str(JsonElement el, string prop) =>
        el.TryGetProperty(prop, out var v) && v.ValueKind == JsonValueKind.String ? (v.GetString() ?? "") : "";

    private static int Synchsafe(ReadOnlySpan<byte> p, int i) =>
        ((p[i] & 0x7F) << 21) | ((p[i + 1] & 0x7F) << 14) | ((p[i + 2] & 0x7F) << 7) | (p[i + 3] & 0x7F);

    private static int Be32(ReadOnlySpan<byte> p, int i) =>
        (p[i] << 24) | (p[i + 1] << 16) | (p[i + 2] << 8) | p[i + 3];

    private static string ReadNullTerminatedAscii(ReadOnlySpan<byte> s, ref int p)
    {
        int start = p;
        while (p < s.Length && s[p] != 0) p++;
        var res = Encoding.ASCII.GetString(s.Slice(start, p - start));
        if (p < s.Length) p++;
        return res;
    }

    private static string DecodeTextFrame(ReadOnlySpan<byte> d)
    {
        byte enc = d[0];
        var slice = d[1..];
        string txt = enc switch
        {
            0 => Encoding.Latin1.GetString(slice),
            1 when slice.Length >= 2 && slice[0] == 0xFE && slice[1] == 0xFF => Encoding.BigEndianUnicode.GetString(slice[2..]),
            1 when slice.Length >= 2 && slice[0] == 0xFF && slice[1] == 0xFE => Encoding.Unicode.GetString(slice[2..]),
            1 => Encoding.Unicode.GetString(slice),
            2 => Encoding.BigEndianUnicode.GetString(slice),
            _ => Encoding.UTF8.GetString(slice)
        };
        return txt.Trim('\0', ' ');
    }
}
