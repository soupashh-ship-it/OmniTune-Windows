using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Net;
using System.Net.Http;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;
using System.Threading;
using System.Threading.Tasks;
using System.Xml.Linq;
using OmniTune.Core;
using OmniTune.Core.Models;

namespace OmniTune.Services.Lyrics;

public sealed class LyricSourceInfo
{
    public string Id { get; init; } = "";
    public string DisplayName { get; init; } = "";
    public bool WordLevel { get; init; }
    public bool DefaultOn { get; init; }
    public string Description { get; init; } = "";
}

public sealed class LyricSourceSetting
{
    public string Id { get; set; } = "";
    public bool Enabled { get; set; } = true;
}

public enum LyricsFetchStatus { Found, NotFound, Failed }

public readonly record struct LyricsProviderResult(LyricsFetchStatus Status, LyricsData? Lyrics);

public static class LyricsWordSources
{
    public const string SourceBetterLyrics = "betterlyrics";
    public const string SourceApple = "apple";
    public const string SourceLrclib = "lrclib";
    public const string SourceSpotify = "spotify";
    public const string SourceKugou = "kugou";
    public const string SourceNetease = "netease";
    public const string SourceFile = "file";
    public const string SourceTag = "tag";
    public const string SourceUserFile = "userfile";

    public const int MatchToleranceSec = 3;
    public const string LrclibUserAgent = "OmniTune/0.14.6 (https://github.com/soupashh-ship-it/OmniTune-Windows)";

    private static readonly byte[] KugouKey =
        [0x40, 0x47, 0x61, 0x77, 0x5e, 0x32, 0x74, 0x47, 0x51, 0x36, 0x31, 0x2d, 0xce, 0xd2, 0x6e, 0x69];

    public static readonly IReadOnlyList<LyricSourceInfo> KnownSources =
    [
        new() { Id = SourceBetterLyrics, DisplayName = "Better Lyrics", WordLevel = true, DefaultOn = true, Description = "Apple Music word-by-word lyrics from Better Lyrics cache. Fast on popular songs." },
        new() { Id = SourceApple, DisplayName = "Apple Music", WordLevel = true, DefaultOn = true, Description = "Apple Music TTML lyrics via Paxsenix proxy across global storefronts." },
        new() { Id = SourceLrclib, DisplayName = "LRCLIB", WordLevel = false, DefaultOn = true, Description = "Community-maintained line-synced and plain lyrics database." },
        new() { Id = SourceSpotify, DisplayName = "Spotify", WordLevel = false, DefaultOn = true, Description = "Spotify's synced lyrics & translations when signed into Spotify." },
        new() { Id = SourceKugou, DisplayName = "KuGou", WordLevel = true, DefaultOn = true, Description = "KuGou KRC syllable-level lyrics. Strong coverage for Asian tracks." },
        new() { Id = SourceNetease, DisplayName = "NetEase Cloud Music", WordLevel = true, DefaultOn = false, Description = "NetEase YRC word-level lyrics. Slower; off by default." }
    ];

    public static bool IsWordSource(string id) =>
        id is SourceBetterLyrics or SourceApple or SourceKugou or SourceNetease;

    public static string SourceLabel(string source) => source switch
    {
        SourceSpotify => "SPOTIFY",
        SourceBetterLyrics => "BETTER LYRICS",
        SourceApple => "APPLE MUSIC",
        SourceKugou => "KUGOU",
        SourceNetease => "NETEASE",
        SourceFile => ".LRC SIDECAR",
        SourceTag => "FILE TAG",
        SourceUserFile => "PICKED FILE",
        _ => "LRCLIB"
    };

    public static string SourceDisplayName(string source) =>
        KnownSources.FirstOrDefault(s => s.Id == source)?.DisplayName ?? source;

    public static List<LyricSourceSetting> ParseSourceOrder(string? setting)
    {
        var outList = new List<LyricSourceSetting>();
        if (!string.IsNullOrWhiteSpace(setting))
        {
            foreach (var raw in setting.Split(',', StringSplitOptions.RemoveEmptyEntries))
            {
                var tok = raw.Trim();
                bool on = !tok.StartsWith('-');
                if (!on) tok = tok[1..].Trim();
                if (KnownSources.All(k => k.Id != tok)) continue;
                if (outList.Any(x => x.Id == tok)) continue;
                outList.Add(new LyricSourceSetting { Id = tok, Enabled = on });
            }
        }
        for (int i = 0; i < KnownSources.Count; i++)
        {
            var k = KnownSources[i];
            if (outList.Any(x => x.Id == k.Id)) continue;
            outList.Insert(Math.Min(i, outList.Count), new LyricSourceSetting { Id = k.Id, Enabled = k.DefaultOn });
        }
        return outList;
    }

    public static string FormatSourceOrder(IEnumerable<LyricSourceSetting> order) =>
        string.Join(',', order.Select(o => o.Enabled ? o.Id : "-" + o.Id));

    public static List<string> EnabledSources(string? setting) =>
        ParseSourceOrder(setting).Where(s => s.Enabled).Select(s => s.Id).ToList();

    public static List<string> DefaultOrder() => EnabledSources(null);

    public static bool IsPlausible(LyricsData? l)
    {
        if (l == null) return false;
        if (l.Instrumental) return true;
        int lines = 0, chars = 0;
        foreach (var x in l.Lines)
        {
            var t = x.Text.Trim();
            if (t.Length == 0) continue;
            lines++;
            chars += t.Length;
        }
        return lines >= 2 || chars >= 24;
    }

    public static string PreviewText(LyricsData? l, int maxLines = 2)
    {
        if (l == null || l.Instrumental) return "";
        var parts = new List<string>();
        foreach (var line in l.Lines)
        {
            var t = line.Text.Trim();
            if (t.Length == 0) continue;
            parts.Add(t);
            if (parts.Count >= maxLines) break;
        }
        return string.Join(" / ", parts);
    }

    // ---- Title Folding & Matching (ShadeTube MatchScore) ----------------------------------------------------

    private static readonly (string Word, int Bit)[] VersionWords =
    [
        ("live", 1), ("remix", 2), ("remixed", 2), ("rmx", 2), ("acoustic", 4), ("unplugged", 4),
        ("instrumental", 8), ("karaoke", 8), ("inst", 8), ("cover", 16), ("sped", 32), ("speed", 32),
        ("nightcore", 32), ("slowed", 64), ("reverb", 64), ("acapella", 128), ("cappella", 128), ("8d", 256)
    ];

    public static string FoldTitle(string? s, bool dropBrackets = true)
    {
        if (string.IsNullOrWhiteSpace(s)) return "";
        var work = s;
        if (dropBrackets)
        {
            var sbB = new StringBuilder(work.Length);
            int depth = 0;
            foreach (char c in work)
            {
                if (c is '(' or '[') { depth++; continue; }
                if (c is ')' or ']' && depth > 0) { depth--; continue; }
                if (depth == 0) sbB.Append(c);
            }
            var rawOut = sbB.ToString();
            int dash = rawOut.IndexOf(" - ", StringComparison.Ordinal);
            if (dash > 0) rawOut = rawOut[..dash];
            work = rawOut;
        }

        // Fold Turkish İ/ı + remove combining diacritics
        work = work.Replace('İ', 'i').Replace('ı', 'i').ToLowerInvariant().Normalize(NormalizationForm.FormD);
        var sb = new StringBuilder(work.Length);
        bool space = false;
        void Put(string piece)
        {
            if (space && sb.Length > 0) sb.Append(' ');
            space = false;
            sb.Append(piece);
        }

        foreach (char c in work)
        {
            if (CharUnicodeInfo.GetUnicodeCategory(c) == UnicodeCategory.NonSpacingMark) continue;
            if (c is '\'' or '\u2019' or '\u2018' or '\u02BC') continue;
            if (c == '&')
            {
                space = true;
                Put("and");
                space = true;
            }
            else if (IsWordChar(c))
            {
                if (space && sb.Length > 0) sb.Append(' ');
                space = false;
                sb.Append(c);
            }
            else
            {
                space = true;
            }
        }
        return sb.ToString().Trim();
    }

    private static bool IsWordChar(char c)
    {
        if ((c >= 0x2000 && c <= 0x206F) || (c >= 0x3000 && c <= 0x303F) || (c >= 0xFF00 && c <= 0xFF0F) || c is '\u266A' or '\u266B')
            return false;
        return char.IsLetterOrDigit(c) || c > 0x2FF;
    }

    private static int GetVersionFlags(string title)
    {
        int flags = 0;
        foreach (var w in FoldTitle(title, false).Split(' ', StringSplitOptions.RemoveEmptyEntries))
            foreach (var (vw, bit) in VersionWords)
                if (w == vw) flags |= bit;
        return flags;
    }

    private static string DropThe(string s) => s.StartsWith("the ", StringComparison.Ordinal) ? s[4..] : s;
    private static bool WordPrefix(string shorter, string longer) =>
        shorter.Length > 0 && shorter.Length <= longer.Length &&
        longer.StartsWith(shorter, StringComparison.Ordinal) &&
        (longer.Length == shorter.Length || longer[shorter.Length] == ' ');

    private static bool WordContains(string hay, string needle)
    {
        if (string.IsNullOrEmpty(needle)) return false;
        int at = 0;
        while ((at = hay.IndexOf(needle, at, StringComparison.Ordinal)) >= 0)
        {
            bool startOk = at == 0 || hay[at - 1] == ' ';
            int e = at + needle.Length;
            if (startOk && (e == hay.Length || hay[e] == ' ')) return true;
            at++;
        }
        return false;
    }

    private static bool HasAsciiLetter(string s) => s.Any(c => c is (>= 'a' and <= 'z') or (>= 'A' and <= 'Z'));

    public static int MatchScore(Track q, string cTitle, string cArtist, int cDurationMs)
    {
        var a = FoldTitle(q.Name, true);
        if (string.IsNullOrEmpty(a)) a = FoldTitle(q.Name, false);
        var b = FoldTitle(cTitle, true);
        if (string.IsNullOrEmpty(b)) b = FoldTitle(cTitle, false);
        if (string.IsNullOrEmpty(a) || string.IsNullOrEmpty(b)) return -1;
        if (GetVersionFlags(q.Name) != GetVersionFlags(cTitle)) return -1;

        int titleScore = -1;
        if (a == b) titleScore = 50;
        else if (WordPrefix(a, b) || WordPrefix(b, a)) titleScore = 35;
        else
        {
            var sa = a.Split(' ', StringSplitOptions.RemoveEmptyEntries).ToHashSet();
            var sbSet = b.Split(' ', StringSplitOptions.RemoveEmptyEntries).ToHashSet();
            int common = sa.Count(w => sbSet.Contains(w));
            if (sa.Count > 0 && sbSet.Count > 0 && 2.0 * common / (sa.Count + sbSet.Count) >= 0.6)
                titleScore = 25;
        }
        if (titleScore < 0) return -1;

        int durScore = 5;
        int qDurSec = q.DurationMs > 0 ? q.DurationMs / 1000 : 0;
        if (qDurSec > 0 && cDurationMs > 0)
        {
            int diff = Math.Abs(qDurSec * 1000 - cDurationMs);
            if (diff <= 1000) durScore = 20;
            else if (diff <= 2000) durScore = 15;
            else if (diff <= MatchToleranceSec * 1000) durScore = 10;
            else return -1;
        }

        var mine = (q.Artists.Count > 0 ? q.Artists.Select(x => x.Name) : [q.ArtistLine])
            .Select(x => DropThe(FoldTitle(x, false)))
            .Where(x => !string.IsNullOrEmpty(x))
            .ToList();
        if (mine.Count == 0) return titleScore + 10 + durScore;

        var theirs = DropThe(FoldTitle(cArtist, false));
        bool weakOk = titleScore == 50 && durScore >= 15;
        if (string.IsNullOrEmpty(theirs)) return weakOk ? titleScore + 10 + durScore : -1;

        var parts = new List<string> { theirs };
        foreach (var sepPart in cArtist.Split([",", "&", ";", "/", "、", " feat. ", " feat ", " ft. ", " featuring ", " x ", " X ", " with ", " vs. "], StringSplitOptions.RemoveEmptyEntries))
        {
            var f = DropThe(FoldTitle(sepPart, false));
            if (!string.IsNullOrEmpty(f)) parts.Add(f);
        }

        foreach (var m in mine)
        {
            if (WordContains(theirs, m)) return titleScore + 30 + durScore;
            if (parts.Any(p => p == m || WordPrefix(p, m) || WordPrefix(m, p)))
                return titleScore + 30 + durScore;
        }

        bool myLatin = mine.Any(HasAsciiLetter);
        if (myLatin != HasAsciiLetter(theirs))
            return weakOk ? titleScore + 10 + durScore : -1;
        return -1;
    }

    // ---- Offline Parsers: TTML, KRC, YRC -------------------------------------------------------------------

    public static LyricsData? ParseTtml(string xml, out int bodyDurationMs)
    {
        bodyDurationMs = 0;
        if (string.IsNullOrWhiteSpace(xml)) return null;
        try
        {
            var doc = XDocument.Parse(xml, LoadOptions.PreserveWhitespace);
            var root = doc.Root;
            if (root == null) return null;

            XNamespace xmlNs = XNamespace.Xml;
            XNamespace itunesNs = "http://music.apple.com/lyric-ttml-internal";
            XNamespace ttmNs = "http://www.w3.org/ns/ttml#metadata";

            string AttrVal(XElement el, XName name) => el.Attribute(name)?.Value ?? el.Attributes().FirstOrDefault(a => a.Name.LocalName == name.LocalName && (string.IsNullOrEmpty(name.NamespaceName) || a.Name.Namespace == name.Namespace))?.Value ?? "";

            var timing = AttrVal(root, itunesNs + "timing");
            if (string.IsNullOrEmpty(timing)) timing = AttrVal(root, "timing");
            if (string.IsNullOrEmpty(timing)) timing = "Word";

            var outData = new LyricsData
            {
                Language = AttrVal(root, xmlNs + "lang"),
                Source = SourceApple
            };

            var agents = new Dictionary<string, LyricVoice>(StringComparer.Ordinal);
            int personIdx = 0;
            foreach (var ag in doc.Descendants().Where(e => e.Name.LocalName == "agent"))
            {
                var id = AttrVal(ag, xmlNs + "id");
                var type = AttrVal(ag, "type");
                if (string.IsNullOrEmpty(id) || agents.ContainsKey(id)) continue;
                if (type == "group") agents[id] = LyricVoice.Both;
                else if (string.IsNullOrEmpty(type) || type == "person") agents[id] = (personIdx++ % 2 == 0) ? LyricVoice.One : LyricVoice.Two;
                else agents[id] = LyricVoice.One;
            }

            LyricVoice VoiceOf(string id)
            {
                if (!string.IsNullOrEmpty(id) && agents.TryGetValue(id, out var v)) return v;
                if (id == "v2") return LyricVoice.Two;
                if (id == "v1000") return LyricVoice.Both;
                return LyricVoice.One;
            }

            var body = doc.Descendants().FirstOrDefault(e => e.Name.LocalName == "body");
            if (body != null) bodyDurationMs = Math.Max(0, ParseTtmlClockMs(AttrVal(body, "dur")));

            // Translations in <head> (<translation xml:lang="..."> <text for="..."> ... </text> </translation>)
            var headTrans = new Dictionary<string, Dictionary<string, string>>(StringComparer.OrdinalIgnoreCase);
            foreach (var trEl in doc.Descendants().Where(e => e.Name.LocalName == "translation"))
            {
                var tLang = AttrVal(trEl, xmlNs + "lang");
                if (string.IsNullOrEmpty(tLang)) continue;
                if (!headTrans.TryGetValue(tLang, out var byKey)) headTrans[tLang] = byKey = new(StringComparer.Ordinal);
                foreach (var tx in trEl.Descendants().Where(e => e.Name.LocalName == "text"))
                {
                    var key = AttrVal(tx, "for");
                    if (string.IsNullOrEmpty(key)) continue;
                    var textSb = new StringBuilder();
                    void CollectTrans(XNode n, bool skipBg)
                    {
                        if (n is XText xt && !skipBg) textSb.Append(xt.Value);
                        else if (n is XElement xe)
                        {
                            bool isBg = skipBg || AttrVal(xe, ttmNs + "role") == "x-bg";
                            foreach (var ch in xe.Nodes()) CollectTrans(ch, isBg);
                        }
                    }
                    foreach (var ch in tx.Nodes()) CollectTrans(ch, false);
                    byKey[key] = CollapseWhitespace(textSb.ToString()).Trim();
                }
            }

            var lineItems = new List<(LyricLine Line, string Key)>();
            foreach (var div in doc.Descendants().Where(e => e.Name.LocalName == "div"))
            {
                var divAgent = AttrVal(div, ttmNs + "agent");
                foreach (var p in div.Elements().Where(e => e.Name.LocalName == "p"))
                {
                    var agentId = AttrVal(p, ttmNs + "agent");
                    if (string.IsNullOrEmpty(agentId)) agentId = divAgent;
                    var voice = VoiceOf(agentId);
                    var key = AttrVal(p, itunesNs + "key");
                    var line = new LyricLine
                    {
                        TimeMs = ParseTtmlClockMs(AttrVal(p, "begin")),
                        EndMs = ParseTtmlClockMs(AttrVal(p, "end")),
                        Voice = voice,
                        Singer = voice == LyricVoice.Two ? "v2" : voice == LyricVoice.Both ? "both" : "v1"
                    };

                    var loose = new StringBuilder();
                    var bgLoose = new StringBuilder();

                    void Walk(XNode node, bool inBg, LyricWord? activeWord, bool activeIsBg)
                    {
                        if (node is XText xt)
                        {
                            var val = WebUtility.HtmlDecode(xt.Value);
                            if (activeWord != null) activeWord.Text += val;
                            else if (inBg)
                            {
                                if (string.IsNullOrWhiteSpace(val) && line.BackgroundWords.Count > 0) line.BackgroundWords[^1].Text += " ";
                                else bgLoose.Append(val);
                            }
                            else if (line.Words.Count > 0)
                            {
                                line.Words[^1].Text += string.IsNullOrWhiteSpace(val) ? " " : val;
                            }
                            else
                            {
                                loose.Append(val);
                            }
                            return;
                        }
                        if (node is not XElement xe) return;
                        if (xe.Name.LocalName == "br")
                        {
                            if (activeWord != null) activeWord.Text += " ";
                            else if (inBg) bgLoose.Append(' ');
                            else if (line.Words.Count > 0) line.Words[^1].Text += " ";
                            else loose.Append(' ');
                            return;
                        }
                        if (xe.Name.LocalName == "span")
                        {
                            var role = AttrVal(xe, ttmNs + "role");
                            if (role == "x-bg")
                            {
                                foreach (var c in xe.Nodes()) Walk(c, true, null, false);
                                return;
                            }
                            if (role.StartsWith("x-", StringComparison.Ordinal)) return; // skip x-translation, x-roman
                            var beginAttr = AttrVal(xe, "begin");
                            if (!string.IsNullOrEmpty(beginAttr) && activeWord == null)
                            {
                                var w = new LyricWord
                                {
                                    StartMs = ParseTtmlClockMs(beginAttr),
                                    EndMs = ParseTtmlClockMs(AttrVal(xe, "end")),
                                    IsBackground = inBg
                                };
                                (inBg ? line.BackgroundWords : line.Words).Add(w);
                                foreach (var c in xe.Nodes()) Walk(c, inBg, w, inBg);
                                return;
                            }
                        }
                        foreach (var c in xe.Nodes()) Walk(c, inBg, activeWord, activeIsBg);
                    }

                    foreach (var n in p.Nodes()) Walk(n, false, null, false);

                    TidyWords(line.Words);
                    TidyWords(line.BackgroundWords);
                    StripParens(line.BackgroundWords);

                    line.Text = line.Words.Count > 0
                        ? string.Concat(line.Words.Select(w => w.Text))
                        : CollapseWhitespace(loose.ToString()).Trim();
                    line.BackgroundText = line.BackgroundWords.Count > 0
                        ? string.Concat(line.BackgroundWords.Select(w => w.Text))
                        : StripParens(CollapseWhitespace(bgLoose.ToString()));

                    if (line.TimeMs < 0 && line.Words.Count > 0) line.TimeMs = line.Words[0].StartMs;
                    if (!string.IsNullOrEmpty(line.Text) || !string.IsNullOrEmpty(line.BackgroundText))
                    {
                        if (string.IsNullOrEmpty(line.Text))
                        {
                            line.Text = line.BackgroundText;
                            line.Words = line.BackgroundWords;
                            line.BackgroundText = "";
                            line.BackgroundWords = [];
                        }
                        lineItems.Add((line, key));
                    }
                }
            }

            if (lineItems.Count == 0) return null;

            if (timing.Equals("None", StringComparison.OrdinalIgnoreCase))
            {
                foreach (var (l, _) in lineItems) { l.TimeMs = l.EndMs = -1; l.Words.Clear(); l.BackgroundWords.Clear(); }
                outData.Synced = false;
            }
            else
            {
                if (timing.Equals("Line", StringComparison.OrdinalIgnoreCase))
                    foreach (var (l, _) in lineItems) { l.Words.Clear(); l.BackgroundWords.Clear(); }

                lineItems = lineItems.OrderBy(x => x.Line.TimeMs).ToList();
                outData.Synced = lineItems.All(x => x.Line.TimeMs >= 0);
                if (!outData.Synced)
                    foreach (var (l, _) in lineItems) l.TimeMs = -1;
            }

            outData.Lines = lineItems.Select(x => x.Line).ToList();
            outData.WordSynced = outData.HasWordTiming;
            outData.PlainText = string.Join(Environment.NewLine, outData.Lines.Select(l => l.Text));

            foreach (var (lang, byKey) in headTrans)
            {
                var trList = new List<string>(lineItems.Count);
                bool any = false;
                foreach (var (_, k) in lineItems)
                {
                    var val = !string.IsNullOrEmpty(k) && byKey.TryGetValue(k, out var t) ? t : "";
                    any |= !string.IsNullOrEmpty(val);
                    trList.Add(val);
                }
                if (any)
                {
                    var code = lang.Split('-')[0];
                    outData.Translations[code] = trList;
                }
            }

            return outData;
        }
        catch { return null; }
    }

    public static string? DecryptKrc(byte[] bytes)
    {
        if (bytes.Length < 10 || bytes[0] != (byte)'k' || bytes[1] != (byte)'r' || bytes[2] != (byte)'c' || bytes[3] != (byte)'1')
            return null;
        try
        {
            var xored = new byte[bytes.Length - 4];
            for (int i = 0; i < xored.Length; i++)
                xored[i] = (byte)(bytes[i + 4] ^ KugouKey[i % KugouKey.Length]);
            using var ms = new MemoryStream(xored);
            using var zs = new ZLibStream(ms, CompressionMode.Decompress);
            using var sr = new StreamReader(zs, Encoding.UTF8);
            return sr.ReadToEnd();
        }
        catch { return null; }
    }

    public static LyricsData? ParseKrc(string text) => ParseKrc(text, out _, out _);

    public static LyricsData? ParseKrc(string text, out string title, out string artist)
    {
        title = "";
        artist = "";
        if (string.IsNullOrWhiteSpace(text)) return null;
        text = text.TrimStart('\uFEFF');
        var data = new LyricsData { Source = SourceKugou };
        int offset = 0;

        foreach (var raw in text.Split(['\r', '\n'], StringSplitOptions.RemoveEmptyEntries))
        {
            var l = raw.Trim();
            if (l.Length < 3 || l[0] != '[') continue;
            var line = ParseWordTagLine(l, '<', '>', relative: true);
            if (line != null) { data.Lines.Add(line); continue; }

            int close = l.IndexOf(']');
            int colon = l.IndexOf(':');
            if (close > 0 && colon > 0 && colon < close)
            {
                var k = l[1..colon].Trim();
                var v = WebUtility.HtmlDecode(l[(colon + 1)..close].Trim());
                if (k == "ti") title = v;
                else if (k == "ar") artist = v;
                else if (k == "offset" && int.TryParse(v, out var off)) offset = off;
            }
        }

        if (offset != 0)
        {
            foreach (var l in data.Lines)
            {
                l.TimeMs = Math.Max(0, l.TimeMs - offset);
                if (l.EndMs >= 0) l.EndMs = Math.Max(0, l.EndMs - offset);
                foreach (var w in l.Words)
                {
                    w.StartMs = Math.Max(0, w.StartMs - offset);
                    if (w.EndMs >= 0) w.EndMs = Math.Max(0, w.EndMs - offset);
                }
            }
        }

        DropCredits(data, title, artist);
        if (data.Lines.Count == 0 && !data.Instrumental) return null;
        data.Lines = data.Lines.OrderBy(l => l.TimeMs).ToList();
        data.Synced = data.Lines.Count > 0;
        data.WordSynced = data.HasWordTiming;
        data.PlainText = string.Join(Environment.NewLine, data.Lines.Select(l => l.Text));
        return data;
    }

    public static LyricsData? ParseYrc(string text)
    {
        if (string.IsNullOrWhiteSpace(text)) return null;
        var data = new LyricsData { Source = SourceNetease };
        foreach (var raw in text.Split(['\r', '\n'], StringSplitOptions.RemoveEmptyEntries))
        {
            var l = raw.Trim();
            if (l.Length == 0 || l[0] == '{') continue;
            var line = ParseWordTagLine(l, '(', ')', relative: false);
            if (line != null) data.Lines.Add(line);
        }
        DropCredits(data, "", "");
        if (data.Lines.Count == 0 && !data.Instrumental) return null;
        data.Lines = data.Lines.OrderBy(l => l.TimeMs).ToList();
        data.Synced = data.Lines.Count > 0;
        data.WordSynced = data.HasWordTiming;
        data.PlainText = string.Join(Environment.NewLine, data.Lines.Select(l => l.Text));
        return data;
    }

    private static readonly string[] CjkCredits =
    [
        "作词", "作曲", "编曲", "制作", "词", "曲", "演唱", "原唱", "翻唱", "混音", "母带", "和声",
        "录音", "监制", "出品", "发行", "企划", "统筹", "吉他", "贝斯", "鼓", "键盘", "弦乐", "人声",
        "配唱", "后期", "封面", "文案", "推广", "版权", "作詞", "編曲", "製作", "監製", "歌", "词曲"
    ];

    private static readonly HashSet<string> LatinCredits = new(StringComparer.OrdinalIgnoreCase)
    {
        "lyrics", "lyricist", "lyric", "composer", "composed", "written", "writer", "writers",
        "producer", "produced", "production", "arranger", "arranged", "arrangement", "mix",
        "mixed", "mixing", "master", "mastered", "mastering", "vocal", "vocals", "guitar",
        "bass", "drums", "keyboard", "keyboards", "recorded", "recording", "engineer",
        "programming", "publisher", "published", "music", "words", "op", "sp", "isrc",
        "copyright", "label", "executive", "a&r"
    };

    public static void DropCredits(LyricsData data, string title, string artist)
    {
        bool IsCredit(string txt)
        {
            int c1 = txt.IndexOf(':');
            int c2 = txt.IndexOf('：');
            int colon = c1 >= 0 && c2 >= 0 ? Math.Min(c1, c2) : Math.Max(c1, c2);
            if (colon <= 0 || colon > 40) return false;
            var head = txt[..colon].Trim();
            if (CjkCredits.Any(k => head.Contains(k, StringComparison.Ordinal))) return true;
            return head.Split([' ', '/', '&', ','], StringSplitOptions.RemoveEmptyEntries).Any(w => LatinCredits.Contains(w));
        }

        bool IsTitleLine(string txt)
        {
            if (string.IsNullOrEmpty(title) && string.IsNullOrEmpty(artist)) return false;
            var f = FoldTitle(txt, false);
            var t = FoldTitle(title, false);
            var a = FoldTitle(artist, false);
            if (string.IsNullOrEmpty(f)) return false;
            return f == $"{t} {a}" || f == $"{a} {t}" || (!string.IsNullOrEmpty(t) && f == t && txt.Contains(" - ", StringComparison.Ordinal));
        }

        int first = 0;
        while (first < data.Lines.Count &&
               (string.IsNullOrWhiteSpace(data.Lines[first].Text) || IsCredit(data.Lines[first].Text) ||
                (first < 2 && IsTitleLine(data.Lines[first].Text))))
            first++;
        if (first > 0) data.Lines.RemoveRange(0, first);
        while (data.Lines.Count > 0 && (string.IsNullOrWhiteSpace(data.Lines[^1].Text) || IsCredit(data.Lines[^1].Text)))
            data.Lines.RemoveAt(data.Lines.Count - 1);

        int textLines = 0;
        bool pure = false;
        foreach (var l in data.Lines)
        {
            if (string.IsNullOrWhiteSpace(l.Text)) continue;
            textLines++;
            if (l.Text.Contains("纯音乐", StringComparison.Ordinal)) pure = true;
        }
        if (pure && textLines <= 2)
        {
            data.Lines.Clear();
            data.Instrumental = true;
        }
    }

    // ---- Online Word-Level Requests + Per-Source Pacing ----------------------------------------------------

    private static readonly ConcurrentDictionary<string, DateTime> NextAllowedAt = new(StringComparer.Ordinal);

    private static async Task PaceAsync(string key, int gapMs, CancellationToken ct)
    {
        var now = DateTime.UtcNow;
        var next = NextAllowedAt.AddOrUpdate(key, now.AddMilliseconds(gapMs), (_, prev) =>
            (prev > now ? prev : now).AddMilliseconds(gapMs));
        var delay = next - now - TimeSpan.FromMilliseconds(gapMs);
        if (delay > TimeSpan.Zero) await Task.Delay(delay, ct);
    }

    public static async Task<LyricsProviderResult> AskWordSourceAsync(string sourceId, Track track, CancellationToken ct = default)
    {
        if (string.IsNullOrWhiteSpace(track.Name)) return new(LyricsFetchStatus.NotFound, null);
        try
        {
            return sourceId switch
            {
                SourceBetterLyrics => await FetchBetterLyricsAsync(track, ct),
                SourceApple => await FetchAppleMusicAsync(track, ct),
                SourceKugou => await FetchKugouAsync(track, ct),
                SourceNetease => await FetchNeteaseAsync(track, ct),
                _ => new(LyricsFetchStatus.NotFound, null)
            };
        }
        catch (OperationCanceledException) { throw; }
        catch { return new(LyricsFetchStatus.Failed, null); }
    }

    public static async Task<List<LyricsSearchHit>> SearchWordSourceAsync(string sourceId, Track track, string freeQuery, CancellationToken ct = default)
    {
        var q = (freeQuery ?? "").Trim();
        var hits = new List<LyricsSearchHit>();
        const int maxHits = 2;
        try
        {
            if (sourceId == SourceBetterLyrics)
            {
                if (!string.IsNullOrEmpty(q)) return hits;
                var r = await FetchBetterLyricsAsync(track, ct);
                if (r.Status == LyricsFetchStatus.Found && r.Lyrics != null)
                {
                    hits.Add(new LyricsSearchHit
                    {
                        Title = track.Name,
                        Artist = track.ArtistLine,
                        Album = track.Album.Name,
                        DurationSec = track.DurationMs > 0 ? track.DurationMs / 1000 : 0,
                        Synced = r.Lyrics.Synced,
                        Instrumental = r.Lyrics.Instrumental,
                        Lyrics = r.Lyrics
                    });
                }
            }
            else if (sourceId == SourceApple)
            {
                var term = string.IsNullOrEmpty(q) ? $"{track.Name} {track.ArtistLine}" : q;
                foreach (var sf in Storefronts(term))
                {
                    var songs = await ItunesSearchAsync(term, sf, ct);
                    if (songs == null) continue;
                    var ordered = RankCandidates(songs, q, track.DurationMs, s => MatchScore(track, s.Title, s.Artist, s.DurationMs));
                    foreach (var idx in ordered.Take(maxHits))
                    {
                        var r = await FetchPaxsenixAsync(songs[idx].Id, ct);
                        if (r.Status == LyricsFetchStatus.Found && r.Lyrics != null)
                            hits.Add(HitOf(songs[idx].Title, songs[idx].Artist, songs[idx].Album, songs[idx].DurationMs, r.Lyrics));
                    }
                    if (hits.Count > 0) return hits;
                }
            }
            else if (sourceId == SourceKugou)
            {
                var cands = await KugouSearchAsync(string.IsNullOrEmpty(q) ? $"{track.ArtistLine} - {track.Name}" : q,
                    string.IsNullOrEmpty(q) ? track.DurationMs / 1000 : 0, ct);
                if (cands == null) return hits;
                var ordered = RankCandidates(cands, q, track.DurationMs, c =>
                    Math.Max(MatchScore(track, c.Title, c.Artist, c.DurationMs), MatchScore(track, c.Artist, c.Title, c.DurationMs)));
                foreach (var idx in ordered.Take(maxHits))
                {
                    var k = cands[idx];
                    var r = await KugouDownloadAsync(k, ct);
                    if (r.Status != LyricsFetchStatus.Found || r.Lyrics == null) continue;
                    bool swap = MatchScore(track, k.Artist, k.Title, k.DurationMs) > MatchScore(track, k.Title, k.Artist, k.DurationMs);
                    hits.Add(HitOf(swap ? k.Artist : k.Title, swap ? k.Title : k.Artist, "", k.DurationMs, r.Lyrics));
                }
            }
            else if (sourceId == SourceNetease)
            {
                var songs = await NeteaseSearchAsync(string.IsNullOrEmpty(q) ? $"{track.Name} {track.ArtistLine}" : q, ct);
                if (songs == null) return hits;
                var ordered = RankCandidates(songs, q, track.DurationMs, s => NeteaseScore(track, s));
                foreach (var idx in ordered.Take(maxHits))
                {
                    var r = await NeteaseLyricsAsync(songs[idx], ct);
                    if (r.Status == LyricsFetchStatus.Found && r.Lyrics != null)
                        hits.Add(HitOf(songs[idx].Title, songs[idx].Artist, songs[idx].Album, songs[idx].DurationMs, r.Lyrics));
                }
            }
        }
        catch { }
        return hits;
    }

    private static LyricsSearchHit HitOf(string title, string artist, string album, int durMs, LyricsData l) => new()
    {
        Title = title,
        Artist = artist,
        Album = album,
        DurationSec = durMs > 0 ? (durMs + 500) / 1000 : 0,
        Synced = l.Synced,
        Instrumental = l.Instrumental,
        Lyrics = l
    };

    private static async Task<LyricsProviderResult> FetchBetterLyricsAsync(Track track, CancellationToken ct)
    {
        int durSec = track.DurationMs > 0 ? track.DurationMs / 1000 : 0;
        var qs = $"s={Uri.EscapeDataString(track.Name)}&a={Uri.EscapeDataString(track.ArtistLine)}" +
                 (!string.IsNullOrEmpty(track.Album.Name) ? $"&al={Uri.EscapeDataString(track.Album.Name)}" : "") +
                 (durSec > 0 ? $"&d={durSec}" : "");

        HttpResponseMessage? resp = null;
        foreach (var host in new[] { "https://api.betterlyrics.org", "https://lyrics-api.boidu.dev" })
        {
            await PaceAsync(SourceBetterLyrics, 1000, ct);
            try
            {
                using var req = new HttpRequestMessage(HttpMethod.Get, $"{host}/getLyrics?{qs}");
                req.Headers.TryAddWithoutValidation("Accept", "application/json");
                resp = await HttpHelper.Client.SendAsync(req, ct);
                if ((int)resp.StatusCode > 0 && (int)resp.StatusCode < 500) break;
                resp.Dispose();
                resp = null;
            }
            catch { resp = null; }
        }
        if (resp == null) return new(LyricsFetchStatus.Failed, null);
        using (resp)
        {
            int code = (int)resp.StatusCode;
            if (code is 404 or 401) return new(LyricsFetchStatus.NotFound, null);
            if (code != 200) return new(LyricsFetchStatus.Failed, null);

            var body = await resp.Content.ReadAsStringAsync(ct);
            using var doc = JsonDocument.Parse(body);
            var ttml = doc.RootElement.TryGetProperty("ttml", out var tEl) && tEl.ValueKind == JsonValueKind.String ? tEl.GetString() : null;
            if (string.IsNullOrEmpty(ttml)) return new(LyricsFetchStatus.NotFound, null);
            var parsed = ParseTtml(ttml, out int bodyDurMs);
            if (parsed == null) return new(LyricsFetchStatus.NotFound, null);
            if (durSec > 0 && bodyDurMs > 0 && Math.Abs(bodyDurMs - durSec * 1000) > (MatchToleranceSec + 2) * 1000)
                return new(LyricsFetchStatus.NotFound, null);
            parsed.Source = SourceBetterLyrics;
            return new(LyricsFetchStatus.Found, parsed);
        }
    }

    private sealed record ItunesSong(long Id, string Title, string Artist, string Album, int DurationMs);

    private static async Task<LyricsProviderResult> FetchAppleMusicAsync(Track track, CancellationToken ct)
    {
        bool failed = false;
        var term = $"{track.Name} {track.ArtistLine}".Trim();
        foreach (var sf in Storefronts(term))
        {
            var songs = await ItunesSearchAsync(term, sf, ct);
            if (songs == null) { failed = true; continue; }
            var order = RankCandidates(songs, "", track.DurationMs, s => MatchScore(track, s.Title, s.Artist, s.DurationMs));
            if (order.Count > 0) return await FetchPaxsenixAsync(songs[order[0]].Id, ct);
        }
        return new(failed ? LyricsFetchStatus.Failed : LyricsFetchStatus.NotFound, null);
    }

    private static async Task<List<ItunesSong>?> ItunesSearchAsync(string term, string country, CancellationToken ct)
    {
        await PaceAsync("itunes", 500, ct);
        var url = $"https://itunes.apple.com/search?term={Uri.EscapeDataString(term)}&entity=song&limit=10" +
                  (string.IsNullOrEmpty(country) ? "" : $"&country={country}");
        using var resp = await HttpHelper.Client.GetAsync(url, ct);
        if (!resp.IsSuccessStatusCode) return null;
        using var doc = JsonDocument.Parse(await resp.Content.ReadAsStringAsync(ct));
        var outList = new List<ItunesSong>();
        if (doc.RootElement.TryGetProperty("results", out var res) && res.ValueKind == JsonValueKind.Array)
        {
            foreach (var r in res.EnumerateArray())
            {
                if (Str(r, "kind") != "song") continue;
                long id = r.TryGetProperty("trackId", out var idEl) && idEl.TryGetInt64(out var tid) ? tid : 0;
                int dur = r.TryGetProperty("trackTimeMillis", out var dEl) && dEl.TryGetInt32(out var ms) ? ms : 0;
                if (id > 0) outList.Add(new ItunesSong(id, Str(r, "trackName"), Str(r, "artistName"), Str(r, "collectionName"), dur));
            }
        }
        return outList;
    }

    private static async Task<LyricsProviderResult> FetchPaxsenixAsync(long appleId, CancellationToken ct)
    {
        await PaceAsync(SourceApple, 2000, ct);
        using var resp = await HttpHelper.Client.GetAsync($"https://lyrics.paxsenix.org/apple-music/lyrics?id={appleId}", ct);
        if ((int)resp.StatusCode == 404) return new(LyricsFetchStatus.NotFound, null);
        if (!resp.IsSuccessStatusCode) return new(LyricsFetchStatus.Failed, null);
        using var doc = JsonDocument.Parse(await resp.Content.ReadAsStringAsync(ct));
        var ttml = Str(doc.RootElement, "ttmlContent");
        var parsed = !string.IsNullOrEmpty(ttml) ? ParseTtml(ttml, out _) : null;
        if (parsed == null) return new(LyricsFetchStatus.NotFound, null);
        parsed.Source = SourceApple;
        return new(LyricsFetchStatus.Found, parsed);
    }

    private sealed record KugouCand(string Id, string AccessKey, string Title, string Artist, int DurationMs);

    private static async Task<LyricsProviderResult> FetchKugouAsync(Track track, CancellationToken ct)
    {
        int durSec = track.DurationMs > 0 ? track.DurationMs / 1000 : 0;
        var list = await KugouSearchAsync($"{track.ArtistLine} - {track.Name}", durSec, ct);
        if (list == null) return new(LyricsFetchStatus.Failed, null);
        var order = RankCandidates(list, "", track.DurationMs, k =>
            Math.Max(MatchScore(track, k.Title, k.Artist, k.DurationMs), MatchScore(track, k.Artist, k.Title, k.DurationMs)));
        bool failed = false;
        foreach (var idx in order.Take(2))
        {
            var r = await KugouDownloadAsync(list[idx], ct);
            if (r.Status == LyricsFetchStatus.Found) return r;
            failed |= r.Status == LyricsFetchStatus.Failed;
        }
        return new(failed ? LyricsFetchStatus.Failed : LyricsFetchStatus.NotFound, null);
    }

    private static async Task<List<KugouCand>?> KugouSearchAsync(string keyword, int durationSec, CancellationToken ct)
    {
        await PaceAsync(SourceKugou, 500, ct);
        var url = $"https://lyrics.kugou.com/search?ver=1&man=yes&client=pc&keyword={Uri.EscapeDataString(keyword)}" +
                  (durationSec > 0 ? $"&duration={durationSec * 1000}" : "") + "&hash=";
        using var resp = await HttpHelper.Client.GetAsync(url, ct);
        if (!resp.IsSuccessStatusCode) return null;
        using var doc = JsonDocument.Parse(await resp.Content.ReadAsStringAsync(ct));
        var outList = new List<KugouCand>();
        if (doc.RootElement.TryGetProperty("candidates", out var cands) && cands.ValueKind == JsonValueKind.Array)
        {
            foreach (var r in cands.EnumerateArray())
            {
                var id = Str(r, "id");
                var key = Str(r, "accesskey");
                long d = r.TryGetProperty("duration", out var dEl) && dEl.TryGetInt64(out var dv) ? dv : 0;
                if (d > 0 && d < 10000) d *= 1000;
                if (!string.IsNullOrEmpty(id) && !string.IsNullOrEmpty(key))
                    outList.Add(new KugouCand(id, key, Str(r, "song"), Str(r, "singer"), (int)d));
            }
        }
        return outList;
    }

    private static async Task<LyricsProviderResult> KugouDownloadAsync(KugouCand k, CancellationToken ct)
    {
        await PaceAsync(SourceKugou, 500, ct);
        var url = $"https://lyrics.kugou.com/download?ver=1&client=pc&id={Uri.EscapeDataString(k.Id)}&accesskey={Uri.EscapeDataString(k.AccessKey)}&fmt=krc&charset=utf8";
        using var resp = await HttpHelper.Client.GetAsync(url, ct);
        if ((int)resp.StatusCode == 404) return new(LyricsFetchStatus.NotFound, null);
        if (!resp.IsSuccessStatusCode) return new(LyricsFetchStatus.Failed, null);
        using var doc = JsonDocument.Parse(await resp.Content.ReadAsStringAsync(ct));
        var b64 = Str(doc.RootElement, "content");
        if (string.IsNullOrEmpty(b64)) return new(LyricsFetchStatus.NotFound, null);
        byte[] rawBytes;
        try { rawBytes = Convert.FromBase64String(b64); } catch { return new(LyricsFetchStatus.NotFound, null); }
        var decrypted = DecryptKrc(rawBytes);
        LyricsData? parsed = !string.IsNullOrEmpty(decrypted) ? ParseKrc(decrypted)
            : (Str(doc.RootElement, "fmt") == "lrc" ? LyricsService.ParseLrc(Encoding.UTF8.GetString(rawBytes), SourceKugou) : null);
        if (parsed == null || (parsed.Lines.Count == 0 && !parsed.Instrumental))
            return new(LyricsFetchStatus.NotFound, null);
        parsed.Source = SourceKugou;
        return new(LyricsFetchStatus.Found, parsed);
    }

    private sealed record NeteaseSong(long Id, string Title, string Artist, string Album, int DurationMs, List<string> OtherTitles);

    private static async Task<LyricsProviderResult> FetchNeteaseAsync(Track track, CancellationToken ct)
    {
        var songs = await NeteaseSearchAsync($"{track.Name} {track.ArtistLine}".Trim(), ct);
        if (songs == null) return new(LyricsFetchStatus.Failed, null);
        var order = RankCandidates(songs, "", track.DurationMs, s => NeteaseScore(track, s));
        if (order.Count == 0) return new(LyricsFetchStatus.NotFound, null);
        return await NeteaseLyricsAsync(songs[order[0]], ct);
    }

    private static int NeteaseScore(Track q, NeteaseSong s)
    {
        int best = MatchScore(q, s.Title, s.Artist, s.DurationMs);
        foreach (var ot in s.OtherTitles) best = Math.Max(best, MatchScore(q, ot, s.Artist, s.DurationMs));
        return best;
    }

    private static async Task<List<NeteaseSong>?> NeteaseSearchAsync(string text, CancellationToken ct)
    {
        await PaceAsync(SourceNetease, 1000, ct);
        using var req = new HttpRequestMessage(HttpMethod.Get, $"https://music.163.com/api/cloudsearch/pc?s={Uri.EscapeDataString(text)}&type=1&limit=10&offset=0");
        req.Headers.TryAddWithoutValidation("Referer", "https://music.163.com/");
        using var resp = await HttpHelper.Client.SendAsync(req, ct);
        if (!resp.IsSuccessStatusCode) return null;
        using var doc = JsonDocument.Parse(await resp.Content.ReadAsStringAsync(ct));
        var list = new List<NeteaseSong>();
        if (!doc.RootElement.TryGetProperty("result", out var res) || !res.TryGetProperty("songs", out var songs) || songs.ValueKind != JsonValueKind.Array)
            return list;
        foreach (var s in songs.EnumerateArray())
        {
            long id = s.TryGetProperty("id", out var iEl) && iEl.TryGetInt64(out var sv) ? sv : 0;
            if (id <= 0) continue;
            var title = Str(s, "name");
            var artists = s.TryGetProperty("ar", out var arEl) && arEl.ValueKind == JsonValueKind.Array
                ? string.Join(", ", arEl.EnumerateArray().Select(a => Str(a, "name")).Where(n => !string.IsNullOrEmpty(n)))
                : "";
            var album = s.TryGetProperty("al", out var alEl) && alEl.ValueKind == JsonValueKind.Object ? Str(alEl, "name") : "";
            int dt = s.TryGetProperty("dt", out var dtEl) && dtEl.TryGetInt32(out var dtv) ? dtv : 0;
            var others = new List<string>();
            foreach (var k in new[] { "alia", "tns" })
                if (s.TryGetProperty(k, out var oEl) && oEl.ValueKind == JsonValueKind.Array)
                    foreach (var x in oEl.EnumerateArray())
                        if (x.ValueKind == JsonValueKind.String && !string.IsNullOrEmpty(x.GetString())) others.Add(x.GetString()!);
            list.Add(new NeteaseSong(id, title, artists, album, dt, others));
        }
        return list;
    }

    private static async Task<LyricsProviderResult> NeteaseLyricsAsync(NeteaseSong song, CancellationToken ct)
    {
        await PaceAsync(SourceNetease, 1000, ct);
        using var req = new HttpRequestMessage(HttpMethod.Get,
            $"https://music.163.com/api/song/lyric/v1?id={song.Id}&lv=-1&kv=-1&tv=-1&rv=-1&yv=-1&ytv=-1&yrv=-1");
        req.Headers.TryAddWithoutValidation("Referer", "https://music.163.com/");
        using var resp = await HttpHelper.Client.SendAsync(req, ct);
        if ((int)resp.StatusCode == 404) return new(LyricsFetchStatus.NotFound, null);
        if (!resp.IsSuccessStatusCode) return new(LyricsFetchStatus.Failed, null);
        using var doc = JsonDocument.Parse(await resp.Content.ReadAsStringAsync(ct));
        if (doc.RootElement.TryGetProperty("pureMusic", out var pm) && pm.ValueKind == JsonValueKind.True)
            return new(LyricsFetchStatus.Found, new LyricsData { Instrumental = true, Source = SourceNetease });

        string LyricBody(string key) =>
            doc.RootElement.TryGetProperty(key, out var o) && o.ValueKind == JsonValueKind.Object ? Str(o, "lyric") : "";

        LyricsData? parsed = null;
        var yrc = LyricBody("yrc");
        if (!string.IsNullOrWhiteSpace(yrc)) parsed = ParseYrc(yrc);
        if (parsed == null)
        {
            var lrc = LyricBody("lrc");
            if (!string.IsNullOrWhiteSpace(lrc))
            {
                var lineLrc = LyricsService.ParseLrc(lrc, SourceNetease);
                DropCredits(lineLrc, song.Title, song.Artist);
                if (lineLrc.Lines.Count > 0 || lineLrc.Instrumental) parsed = lineLrc;
            }
        }
        if (parsed == null) return new(LyricsFetchStatus.NotFound, null);
        parsed.Source = SourceNetease;
        return new(LyricsFetchStatus.Found, parsed);
    }

    // ---- Shared Helpers -------------------------------------------------------------------------------------

    private static List<string> Storefronts(string text)
    {
        static string ScriptSf(string s)
        {
            bool han = false, cyr = false;
            foreach (char c in s)
            {
                if ((c >= 0x3040 && c <= 0x30FF) || (c >= 0x31F0 && c <= 0x31FF)) return "jp";
                if ((c >= 0xAC00 && c <= 0xD7AF) || (c >= 0x1100 && c <= 0x11FF) || (c >= 0x3130 && c <= 0x318F)) return "kr";
                if (c >= 0x4E00 && c <= 0x9FFF) han = true;
                if (c >= 0x0400 && c <= 0x04FF) cyr = true;
                if (c is '\u011E' or '\u011F' or '\u0130' or '\u0131' or '\u015E' or '\u015F') return "tr";
            }
            return han ? "tw" : cyr ? "ru" : "";
        }
        var appLang = (AppSettings.Current.Language ?? "").ToLowerInvariant() switch
        {
            "tr" => "tr", "de" => "de", "es" => "es", "fr" => "fr", "pt" => "br",
            "ru" => "ru", "uk" => "ua", "id" => "id", "ja" => "jp", "ko" => "kr", _ => ""
        };
        var list = new List<string>();
        foreach (var raw in new[] { ScriptSf(text), "", appLang })
        {
            var c = raw == "us" ? "" : raw;
            if (!list.Contains(c)) list.Add(c);
        }
        return list;
    }

    private static List<int> RankCandidates<T>(IReadOnlyList<T> items, string freeText, int trackDurationMs, Func<T, int> score)
    {
        var list = new List<(int Score, int Index)>();
        for (int i = 0; i < items.Count; i++)
        {
            int s = 0;
            if (string.IsNullOrEmpty(freeText))
            {
                s = score(items[i]);
                if (s < 0) continue;
            }
            else if (trackDurationMs > 0)
            {
                // duration closeness fallback
                s = 0;
            }
            list.Add((s, i));
        }
        return list.OrderByDescending(x => x.Score).Select(x => x.Index).ToList();
    }

    private static LyricLine? ParseWordTagLine(string lineText, char open, char close, bool relative)
    {
        if (lineText.Length == 0 || lineText[0] != '[') return null;
        int end = lineText.IndexOf(']');
        if (end <= 1) return null;
        var head = lineText[1..end].Split(',');
        if (head.Length < 2 || !int.TryParse(head[0], out int lineStart) || !int.TryParse(head[1], out int lineDur)) return null;

        var line = new LyricLine { TimeMs = lineStart, EndMs = lineStart + lineDur };
        var rest = lineText[(end + 1)..];
        var tagPattern = new Regex($@"\{open}(-?\d+),(-?\d+),(-?\d+)\{close}");
        int pos = 0;
        var loose = new StringBuilder();
        foreach (Match m in tagPattern.Matches(rest))
        {
            var between = rest[pos..m.Index];
            if (between.Length > 0)
            {
                if (line.Words.Count == 0) loose.Append(between);
                else line.Words[^1].Text += WebUtility.HtmlDecode(between);
            }
            long a = long.Parse(m.Groups[1].Value);
            long b = long.Parse(m.Groups[2].Value);
            long start = relative ? line.TimeMs + a : a;
            line.Words.Add(new LyricWord { StartMs = start, EndMs = start + b });
            pos = m.Index + m.Length;
        }
        var tail = rest[pos..];
        if (tail.Length > 0)
        {
            if (line.Words.Count == 0) loose.Append(tail);
            else line.Words[^1].Text += WebUtility.HtmlDecode(tail);
        }
        if (!string.IsNullOrWhiteSpace(loose.ToString()))
            line.Words.Insert(0, new LyricWord { StartMs = line.TimeMs, EndMs = -1, Text = WebUtility.HtmlDecode(loose.ToString()) });

        TidyWords(line.Words);
        line.Text = string.Concat(line.Words.Select(w => w.Text));
        if (line.Words.Count == 1 && line.Words[0].EndMs < 0) line.Words.Clear();
        return line;
    }

    private static int ParseTtmlClockMs(string v)
    {
        if (string.IsNullOrWhiteSpace(v)) return -1;
        v = v.Trim();
        if (v.EndsWith('s') && !v.Contains(':')) v = v[..^1];
        double total = 0;
        foreach (var part in v.Split(':'))
        {
            if (!double.TryParse(part, NumberStyles.Float, CultureInfo.InvariantCulture, out var val)) return -1;
            total = total * 60 + val;
        }
        return (int)Math.Round(total * 1000);
    }

    private static void TidyWords(List<LyricWord> words)
    {
        for (int i = 0; i < words.Count; i++) words[i].Text = CollapseWhitespace(words[i].Text);
        words.RemoveAll(w => w.Text.Length == 0);
        for (int i = 1; i < words.Count;)
        {
            if (string.IsNullOrWhiteSpace(words[i].Text))
            {
                words[i - 1].Text += " ";
                words.RemoveAt(i);
            }
            else i++;
        }
        if (words.Count > 0 && string.IsNullOrWhiteSpace(words[0].Text)) words.RemoveAt(0);
        if (words.Count == 0) return;
        words[0].Text = words[0].Text.TrimStart(' ');
        words[^1].Text = words[^1].Text.TrimEnd(' ');
        words.RemoveAll(w => w.Text.Length == 0);
    }

    private static void StripParens(List<LyricWord> words)
    {
        if (words.Count > 0 && words[0].Text.StartsWith('(') && words[^1].Text.EndsWith(')'))
        {
            words[0].Text = words[0].Text[1..];
            words[^1].Text = words[^1].Text[..^1];
            words.RemoveAll(w => w.Text.Length == 0);
        }
    }

    private static string StripParens(string s)
    {
        s = s.Trim();
        return s.Length >= 2 && s[0] == '(' && s[^1] == ')' ? s[1..^1].Trim() : s;
    }

    private static string CollapseWhitespace(string s)
    {
        var sb = new StringBuilder(s.Length);
        bool space = false;
        foreach (char c in s)
        {
            if (char.IsWhiteSpace(c)) { space = true; continue; }
            if (space) sb.Append(' ');
            space = false;
            sb.Append(c);
        }
        if (space) sb.Append(' ');
        return sb.ToString();
    }

    private static string Str(JsonElement el, string prop) =>
        el.ValueKind == JsonValueKind.Object && el.TryGetProperty(prop, out var v) && v.ValueKind == JsonValueKind.String ? (v.GetString() ?? "") : "";
}
