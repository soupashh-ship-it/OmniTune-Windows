using System;
using System.Collections.Generic;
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

namespace OmniTune.Services.Lyrics;

public sealed class TranslationResult
{
    public string TargetLanguage { get; set; } = "";
    public string SourceLanguage { get; set; } = "";
    public string Provider { get; set; } = "";
    public bool SameLanguage { get; set; }
    public List<string> Lines { get; set; } = [];
}

public enum RomanizeScript { None, Japanese, Korean, Cyrillic }

public sealed class RomanizationResult
{
    public RomanizeScript Script { get; set; }
    public string Language { get; set; } = "";
    public List<string> Lines { get; set; } = [];
}

public static class LyricsTranslator
{
    public static readonly (string Code, string Name)[] TargetLanguages =
    [
        ("en", "English"), ("tr", "Türkçe"), ("de", "Deutsch"), ("es", "Español"),
        ("fr", "Français"), ("pt", "Português (Brasil)"), ("ru", "Русский"), ("uk", "Українська"),
        ("id", "Bahasa Indonesia"), ("ja", "日本語"), ("ko", "한국어"), ("it", "Italiano"),
        ("nl", "Nederlands"), ("pl", "Polski"), ("ar", "العربية"), ("hi", "हिन्दी"),
        ("zh-CN", "中文（简体）"), ("zh-TW", "中文（繁體）")
    ];

    public static string EffectiveTargetLanguage()
    {
        if (!string.IsNullOrWhiteSpace(AppSettings.Current.LyricsTranslateTo))
            return AppSettings.Current.LyricsTranslateTo.Trim();
        return string.IsNullOrWhiteSpace(AppSettings.Current.Language) ? "en" : AppSettings.Current.Language.Trim();
    }

    public static string NormalizeLanguage(string? code)
    {
        if (string.IsNullOrWhiteSpace(code)) return "";
        var c = code.Trim().ToLowerInvariant().Replace('_', '-');
        int dash = c.IndexOf('-');
        var primary = dash >= 0 ? c[..dash] : c;
        var rest = dash >= 0 ? c[(dash + 1)..] : "";
        return primary switch
        {
            "iw" => "he",
            "jw" => "jv",
            "in" => "id",
            "ji" => "yi",
            "nb" or "nn" => "no",
            "fil" => "tl",
            "zh" when rest.Contains("hant") || rest.Contains("tw") || rest.Contains("hk") || rest.Contains("mo") => "zh-tw",
            "zh" when !string.IsNullOrEmpty(rest) => "zh-cn",
            _ => primary
        };
    }

    public static bool SameLanguage(string? a, string? b)
    {
        var na = NormalizeLanguage(a);
        var nb = NormalizeLanguage(b);
        if (string.IsNullOrEmpty(na) || string.IsNullOrEmpty(nb)) return false;
        if (na == nb) return true;
        return (na == "zh" && nb.StartsWith("zh", StringComparison.Ordinal)) ||
               (nb == "zh" && na.StartsWith("zh", StringComparison.Ordinal));
    }

    public static string Fingerprint(LyricsData l)
    {
        ulong h = 14695981039346656037UL;
        foreach (var line in l.Lines)
        {
            foreach (byte b in Encoding.UTF8.GetBytes(line.Text ?? ""))
                h = (h ^ b) * 1099511628211UL;
            h = (h ^ (byte)'\n') * 1099511628211UL;
        }
        return h.ToString("x16");
    }

    public static string DetectLanguage(LyricsData l)
    {
        if (!string.IsNullOrEmpty(l.Language)) return l.Language;
        int hangul = 0, kana = 0, han = 0, cyr = 0, ukr = 0, arabic = 0, deva = 0, thai = 0, greek = 0, hebrew = 0, latin = 0, turkish = 0;
        var sb = new StringBuilder();
        foreach (var line in l.Lines)
        {
            if (sb.Length > 6000) break;
            sb.AppendLine(line.Text);
            foreach (char c in line.Text)
            {
                if (c is >= '\uAC00' and <= '\uD7A3') hangul++;
                else if (c is >= '\u3040' and <= '\u30FF') kana++;
                else if (c is >= '\u4E00' and <= '\u9FFF') han++;
                else if (c is >= '\u0400' and <= '\u04FF')
                {
                    cyr++;
                    if (c is 'і' or 'ї' or 'є' or 'ґ' or 'І' or 'Ї' or 'Є' or 'Ґ') ukr++;
                }
                else if (c is >= '\u0600' and <= '\u06FF') arabic++;
                else if (c is >= '\u0900' and <= '\u097F') deva++;
                else if (c is >= '\u0E00' and <= '\u0E7F') thai++;
                else if (c is >= '\u0370' and <= '\u03FF') greek++;
                else if (c is >= '\u0590' and <= '\u05FF') hebrew++;
                else if ((c is >= 'a' and <= 'z') || (c is >= 'A' and <= 'Z') || (c is >= '\u00C0' and <= '\u024F'))
                {
                    latin++;
                    if (c is 'ğ' or 'Ğ' or 'ş' or 'Ş' or 'ı' or 'İ') turkish++;
                }
            }
        }
        int total = hangul + kana + han + cyr + arabic + deva + thai + greek + hebrew + latin;
        if (total == 0) return "";
        bool Most(int n) => n * 2 > total;
        if (Most(hangul)) return "ko";
        if (kana > 0 && Most(kana + han)) return "ja";
        if (Most(han)) return "zh";
        if (Most(cyr)) return ukr > 0 ? "uk" : "ru";
        if (Most(arabic)) return "ar";
        if (Most(deva)) return "hi";
        if (Most(thai)) return "th";
        if (Most(greek)) return "el";
        if (Most(hebrew)) return "he";
        if (Most(latin) && turkish * 50 >= latin) return "tr";
        if (Most(latin))
        {
            var els = DetectLanguageWithEls(sb.ToString());
            if (!string.IsNullOrEmpty(els)) return els;
            return DetectLatinStopwords(sb.ToString());
        }
        return "";
    }

    private static string DetectLanguageWithEls(string sample)
    {
        if (string.IsNullOrWhiteSpace(sample)) return "";
        IntPtr svcPtr = IntPtr.Zero;
        try
        {
            // Microsoft Extended Linguistic Services Language Detection Service GUID
            var guid = new Guid("CF7E00B1-909B-4D95-A8F4-611F7C37B702");
            var opts = new MAPPING_ENUM_OPTIONS { Size = (uint)System.Runtime.InteropServices.Marshal.SizeOf<MAPPING_ENUM_OPTIONS>(), pGuid = System.Runtime.InteropServices.Marshal.AllocCoTaskMem(16) };
            try
            {
                System.Runtime.InteropServices.Marshal.Copy(guid.ToByteArray(), 0, opts.pGuid, 16);
                if (MappingGetServices(ref opts, out svcPtr, out uint count) != 0 || count == 0 || svcPtr == IntPtr.Zero)
                    return "";
                var bag = new MAPPING_PROPERTY_BAG { Size = (uint)System.Runtime.InteropServices.Marshal.SizeOf<MAPPING_PROPERTY_BAG>() };
                int hr = MappingRecognizeText(svcPtr, sample, (uint)sample.Length, 0, IntPtr.Zero, ref bag);
                if (hr == 0 && bag.prgResultRanges != IntPtr.Zero && bag.dwRangesCount > 0)
                {
                    var range = System.Runtime.InteropServices.Marshal.PtrToStructure<MAPPING_DATA_RANGE>(bag.prgResultRanges);
                    if (range.pData != IntPtr.Zero && range.dwDataSize > 0)
                    {
                        var detected = System.Runtime.InteropServices.Marshal.PtrToStringUni(range.pData);
                        MappingFreePropertyBag(ref bag);
                        if (!string.IsNullOrWhiteSpace(detected))
                        {
                            var first = detected.Split(['\0', '\r', '\n'], StringSplitOptions.RemoveEmptyEntries).FirstOrDefault();
                            if (!string.IsNullOrWhiteSpace(first)) return NormalizeLanguage(first);
                        }
                    }
                    MappingFreePropertyBag(ref bag);
                }
            }
            finally
            {
                System.Runtime.InteropServices.Marshal.FreeCoTaskMem(opts.pGuid);
            }
        }
        catch { }
        finally
        {
            if (svcPtr != IntPtr.Zero) try { MappingFreeServices(svcPtr); } catch { }
        }
        return "";
    }

    private static string DetectLatinStopwords(string sample)
    {
        var words = new HashSet<string>(
            sample.ToLowerInvariant().Split([' ', '\t', '\r', '\n', ',', '.', '!', '?', '\'', '"', '(', ')'], StringSplitOptions.RemoveEmptyEntries),
            StringComparer.Ordinal);
        if (words.Count < 4) return "";

        (string Lang, string[] Stops)[] profiles =
        [
            ("en", ["the", "and", "you", "that", "for", "with", "this", "have", "from", "just", "know", "love"]),
            ("es", ["que", "las", "los", "por", "para", "con", "una", "como", "pero", "todo", "amor", "quiero"]),
            ("fr", ["les", "des", "une", "que", "pour", "dans", "avec", "tout", "mais", "je", "tu", "nous"]),
            ("de", ["und", "der", "die", "das", "nicht", "ich", "ein", "mit", "auf", "wie", "mein", "für"]),
            ("pt", ["que", "nao", "não", "com", "para", "uma", "mais", "como", "você", "voce", "tudo", "meu"]),
            ("it", ["che", "non", "per", "con", "una", "sono", "tutto", "come", "più", "mia", "amore", "ti"]),
            ("nl", ["het", "een", "van", "dat", "niet", "voor", "met", "zijn", "maar", "mijn", "ik", "je"]),
            ("tr", ["bir", "ve", "bu", "ben", "sen", "ile", "gibi", "daha", "çok", "cok", "yok", "var"]),
            ("id", ["yang", "dan", "itu", "aku", "kamu", "tidak", "untuk", "dengan", "akan", "bisa", "kita", "hati"]),
            ("pl", ["nie", "się", "sie", "jak", "jest", "dla", "czy", "ale", "tylko", "mnie", "już", "moje"])
        ];

        string bestLang = "";
        int bestHits = 1;
        foreach (var (lang, stops) in profiles)
        {
            int hits = stops.Count(words.Contains);
            if (hits > bestHits) { bestHits = hits; bestLang = lang; }
        }
        return bestLang;
    }

    [System.Runtime.InteropServices.StructLayout(System.Runtime.InteropServices.LayoutKind.Sequential)]
    private struct MAPPING_ENUM_OPTIONS { public uint Size; public IntPtr pszCategory; public IntPtr pszInputLanguage; public IntPtr pszOutputLanguage; public IntPtr pGuid; public uint dwOnlineService; public uint dwServiceFlag; }
    [System.Runtime.InteropServices.StructLayout(System.Runtime.InteropServices.LayoutKind.Sequential)]
    private struct MAPPING_PROPERTY_BAG { public uint Size; public IntPtr prgResultRanges; public uint dwRangesCount; public IntPtr pServiceData; public uint dwServiceDataSize; public IntPtr pCallerData; public uint dwCallerDataSize; public IntPtr pContext; }
    [System.Runtime.InteropServices.StructLayout(System.Runtime.InteropServices.LayoutKind.Sequential)]
    private struct MAPPING_DATA_RANGE { public uint dwStartIndex; public uint dwEndIndex; public IntPtr pszDescription; public uint dwDescriptionLength; public IntPtr pData; public uint dwDataSize; public IntPtr pszContentType; public IntPtr prgActionIds; public uint dwActionsCount; }

    [System.Runtime.InteropServices.DllImport("elscore.dll")]
    private static extern int MappingGetServices(ref MAPPING_ENUM_OPTIONS options, out IntPtr services, out uint count);
    [System.Runtime.InteropServices.DllImport("elscore.dll", CharSet = System.Runtime.InteropServices.CharSet.Unicode)]
    private static extern int MappingRecognizeText(IntPtr service, string text, uint length, uint index, IntPtr options, ref MAPPING_PROPERTY_BAG bag);
    [System.Runtime.InteropServices.DllImport("elscore.dll")]
    private static extern int MappingFreePropertyBag(ref MAPPING_PROPERTY_BAG bag);
    [System.Runtime.InteropServices.DllImport("elscore.dll")]
    private static extern int MappingFreeServices(IntPtr services);

    public static async Task<TranslationResult?> TranslateAsync(LyricsData l, string cacheKey, string targetLang, CancellationToken ct = default)
    {
        if (l.Instrumental || l.Lines.Count == 0) return null;
        if (!string.IsNullOrEmpty(l.Language) && SameLanguage(l.Language, targetLang))
            return new TranslationResult { TargetLanguage = targetLang, SourceLanguage = l.Language, SameLanguage = true };

        // 1. Built-in translation (Spotify alternatives / Apple TTML head <translation>)
        foreach (var kv in l.Translations)
        {
            if (SameLanguage(kv.Key, targetLang) && kv.Value.Count == l.Lines.Count)
            {
                var lines = kv.Value.Select((v, i) =>
                    !string.IsNullOrWhiteSpace(v) && !SameFolded(v, l.Lines[i].Text) ? v : "").ToList();
                return new TranslationResult
                {
                    TargetLanguage = targetLang,
                    SourceLanguage = l.Language,
                    Provider = l.Source,
                    Lines = lines
                };
            }
        }

        // 2. Disk cache keyed by fingerprint
        var fp = Fingerprint(l);
        var cachePath = string.IsNullOrEmpty(cacheKey) ? "" :
            Path.Combine(AppPaths.LyricsTranslationsDir, $"{LyricsStore.SafeFileName(cacheKey)}.{LyricsStore.SafeFileName(targetLang.ToLowerInvariant())}.json");
        if (!string.IsNullOrEmpty(cachePath) && File.Exists(cachePath))
        {
            var cached = SafeStorage.ReadJson<CacheDto>(cachePath);
            if (cached != null && cached.v == 1 && cached.fp == fp && cached.n == l.Lines.Count && (cached.same || cached.lines?.Count == l.Lines.Count))
            {
                return new TranslationResult
                {
                    TargetLanguage = targetLang,
                    SourceLanguage = cached.src ?? "",
                    Provider = cached.provider ?? "google",
                    SameLanguage = cached.same,
                    Lines = cached.lines ?? []
                };
            }
        }

        // 3. Google Translate batched chunk request (matching ShadeTube's translateRange binary-split strategy)
        var indices = new List<int>();
        var texts = new List<string>();
        for (int i = 0; i < l.Lines.Count; i++)
        {
            var t = l.Lines[i].Text.Trim();
            if (t.Any(char.IsLetter)) { indices.Add(i); texts.Add(t.Replace('\n', ' ').Replace('\r', ' ')); }
        }
        var outLines = Enumerable.Repeat("", l.Lines.Count).ToList();
        if (texts.Count == 0)
            return new TranslationResult { TargetLanguage = targetLang, SourceLanguage = l.Language, Lines = outLines };

        string srcLang = l.Language;
        var chunkTranslated = new string[texts.Count];

        async Task<bool> TranslateRangeAsync(int begin, int end)
        {
            var joined = string.Join('\n', texts.Skip(begin).Take(end - begin));
            var url = $"https://translate.googleapis.com/translate_a/single?client=gtx&sl=auto&tl={Uri.EscapeDataString(targetLang)}&dt=t";
            using var content = new FormUrlEncodedContent([new KeyValuePair<string, string>("q", joined)]);
            using var resp = await HttpHelper.Client.PostAsync(url, content, ct);
            if (!resp.IsSuccessStatusCode) return false;
            var raw = await resp.Content.ReadAsStringAsync(ct);
            using var doc = JsonDocument.Parse(raw);
            if (doc.RootElement.ValueKind != JsonValueKind.Array || doc.RootElement.GetArrayLength() == 0) return false;
            var segs = doc.RootElement[0];
            var sb = new StringBuilder();
            foreach (var seg in segs.EnumerateArray())
                if (seg.ValueKind == JsonValueKind.Array && seg.GetArrayLength() > 0 && seg[0].ValueKind == JsonValueKind.String)
                    sb.Append(seg[0].GetString());
            if (string.IsNullOrEmpty(srcLang) && doc.RootElement.GetArrayLength() > 2 && doc.RootElement[2].ValueKind == JsonValueKind.String)
                srcLang = doc.RootElement[2].GetString() ?? "";

            var parts = sb.ToString().Split('\n').Select(p => p.Trim()).ToList();
            while (parts.Count > 0 && string.IsNullOrEmpty(parts[^1])) parts.RemoveAt(parts.Count - 1);
            if (parts.Count == end - begin)
            {
                for (int i = begin; i < end; i++) chunkTranslated[i] = parts[i - begin];
                return true;
            }
            if (end - begin == 1)
            {
                chunkTranslated[begin] = string.Join(' ', parts.Where(p => p.Length > 0));
                return true;
            }
            int mid = begin + (end - begin) / 2;
            return await TranslateRangeAsync(begin, mid) && await TranslateRangeAsync(mid, end);
        }

        try
        {
            // Chunk by ~1400 chars
            int chunkStart = 0, chunkBytes = 0;
            for (int i = 0; i < texts.Count; i++)
            {
                int add = texts[i].Length + 1;
                if (i > chunkStart && chunkBytes + add > 1400)
                {
                    if (!await TranslateRangeAsync(chunkStart, i)) return null;
                    chunkStart = i;
                    chunkBytes = texts[i].Length;
                }
                else chunkBytes += add;
            }
            if (chunkStart < texts.Count && !await TranslateRangeAsync(chunkStart, texts.Count)) return null;
        }
        catch { return null; }

        bool same = SameLanguage(srcLang, targetLang);
        if (!same)
        {
            for (int k = 0; k < texts.Count; k++)
                if (!string.IsNullOrWhiteSpace(chunkTranslated[k]) && !SameFolded(chunkTranslated[k], texts[k]))
                    outLines[indices[k]] = chunkTranslated[k];
        }

        var result = new TranslationResult
        {
            TargetLanguage = targetLang,
            SourceLanguage = srcLang,
            Provider = "google",
            SameLanguage = same,
            Lines = same ? [] : outLines
        };

        if (!string.IsNullOrEmpty(cachePath))
        {
            Directory.CreateDirectory(AppPaths.LyricsTranslationsDir);
            SafeStorage.WriteJson(cachePath, new CacheDto
            {
                v = 1,
                fp = fp,
                n = l.Lines.Count,
                src = result.SourceLanguage,
                provider = result.Provider,
                same = result.SameLanguage,
                lines = result.Lines
            });
        }
        return result;
    }

    private static bool SameFolded(string a, string b) =>
        string.Equals(LyricsWordSources.FoldTitle(a, false), LyricsWordSources.FoldTitle(b, false), StringComparison.OrdinalIgnoreCase);

    private sealed class CacheDto
    {
        public int v { get; set; }
        public string fp { get; set; } = "";
        public int n { get; set; }
        public string? src { get; set; }
        public string? provider { get; set; }
        public bool same { get; set; }
        public List<string>? lines { get; set; }
    }
}

public static class LyricsRomanizer
{
    public static RomanizeScript DetectScript(LyricsData l)
    {
        int hangul = 0, kana = 0, cyr = 0;
        foreach (var line in l.Lines)
        {
            foreach (char c in line.Text)
            {
                if (c is >= '\uAC00' and <= '\uD7A3') hangul++;
                else if (IsKana(c)) kana++;
                else if (c is >= '\u0400' and <= '\u04FF') cyr++;
            }
        }
        if (kana > 0 && kana >= hangul && kana >= cyr) return RomanizeScript.Japanese;
        if (hangul > 0 && hangul >= cyr) return RomanizeScript.Korean;
        if (cyr > 0) return RomanizeScript.Cyrillic;
        return RomanizeScript.None;
    }

    public static RomanizationResult RomanizeLyrics(LyricsData l, string cacheKey)
    {
        var script = DetectScript(l);
        if (script == RomanizeScript.None && !l.Lines.Any(x => x.Text.Any(IsHan)))
            return new RomanizationResult { Script = RomanizeScript.None };
        if (script == RomanizeScript.None && l.Lines.Any(x => x.Text.Any(IsKana) || x.Text.Any(IsHan)))
            script = RomanizeScript.Japanese;

        var fp = LyricsTranslator.Fingerprint(l);
        var cachePath = string.IsNullOrEmpty(cacheKey) ? "" :
            Path.Combine(AppPaths.LyricsRomanizationsDir, $"{LyricsStore.SafeFileName(cacheKey)}.json");
        if (!string.IsNullOrEmpty(cachePath) && File.Exists(cachePath))
        {
            var cached = SafeStorage.ReadJson<RomCacheDto>(cachePath);
            if (cached != null && cached.v == 3 && cached.fp == fp && cached.lines?.Count == l.Lines.Count)
                return new RomanizationResult { Script = (RomanizeScript)cached.script, Language = cached.lang ?? "", Lines = cached.lines };
        }

        bool isUk = script == RomanizeScript.Cyrillic && l.Lines.Any(x => x.Text.Any(c => c is 'і' or 'ї' or 'є' or 'ґ' or 'І' or 'Ї' or 'Є' or 'Ґ'));
        var lang = isUk ? "uk" : "";
        var lines = script == RomanizeScript.Japanese
            ? RomanizeJapaneseLinesWithWinRt(l.Lines.Select(x => x.Text).ToList())
            : l.Lines.Select(line => Romanize(line.Text, ukrainianCyrillic: isUk) ?? "").ToList();
        var res = new RomanizationResult { Script = script, Language = lang, Lines = lines };

        if (!string.IsNullOrEmpty(cachePath))
        {
            Directory.CreateDirectory(AppPaths.LyricsRomanizationsDir);
            SafeStorage.WriteJson(cachePath, new RomCacheDto { v = 3, fp = fp, script = (int)script, lang = lang, lines = lines });
        }
        return res;
    }

    private static bool IsHan(char c) => c is >= '\u4E00' and <= '\u9FFF';

    private static List<string> RomanizeJapaneseLinesWithWinRt(IReadOnlyList<string> inputs)
    {
        var results = new List<string>(inputs.Count);
        bool hasAnyKanji = inputs.Any(t => t.Any(IsHan));
        if (hasAnyKanji)
        {
            try
            {
                // Run JapanesePhoneticAnalyzer on STA thread so WinRT activation never fails from MTA worker threads
                List<string>? winRtOut = null;
                Exception? fail = null;
                var sta = new Thread(() =>
                {
                    try
                    {
                        var list = new List<string>(inputs.Count);
                        foreach (var text in inputs)
                        {
                            if (string.IsNullOrWhiteSpace(text) || !text.Any(c => IsKana(c) || IsHan(c)))
                            {
                                list.Add(Romanize(text) ?? "");
                                continue;
                            }
                            var words = Windows.Globalization.JapanesePhoneticAnalyzer.GetWords(text, false);
                            var yomi = new StringBuilder();
                            foreach (var w in words)
                                yomi.Append(!string.IsNullOrEmpty(w.YomiText) ? w.YomiText : w.DisplayText).Append(' ');
                            list.Add(Romanize(yomi.ToString().Trim()) ?? "");
                        }
                        winRtOut = list;
                    }
                    catch (Exception ex) { fail = ex; }
                });
                sta.SetApartmentState(ApartmentState.STA);
                sta.IsBackground = true;
                sta.Start();
                if (sta.Join(4000) && fail == null && winRtOut != null) return winRtOut;
            }
            catch { }
        }
        foreach (var text in inputs)
            results.Add(Romanize(text) ?? "");
        return results;
    }

    public static string? Romanize(string? text, bool ukrainianCyrillic = false)
    {
        if (string.IsNullOrWhiteSpace(text)) return null;
        if (!ukrainianCyrillic)
            ukrainianCyrillic = text.Any(c => c is 'і' or 'ї' or 'є' or 'ґ' or 'І' or 'Ї' or 'Є' or 'Ґ');
        var sb = new StringBuilder(text.Length * 2);
        bool changed = false;
        int i = 0;
        while (i < text.Length)
        {
            char c = text[i];
            if (IsHangul(c))
            {
                int start = i;
                while (i < text.Length && IsHangul(text[i])) i++;
                sb.Append(RomanizeHangulRun(text.AsSpan(start, i - start)));
                changed = true;
            }
            else if (IsKana(c) && c is not ('\u30FC' or '\uFF70'))
            {
                int start = i;
                while (i < text.Length && IsKana(text[i])) i++;
                sb.Append(RomanizeKanaRun(text.AsSpan(start, i - start)));
                changed = true;
            }
            else if (CyrillicMap.TryGetValue(char.ToLowerInvariant(c), out var baseLat))
            {
                char lo = char.ToLowerInvariant(c);
                bool atWordStart = i == 0 || !char.IsLetter(text[i - 1]);
                bool prevSoftOrBoundary = atWordStart || "аеёиоуыэюяіїєъьАЕЁИОУЫЭЮЯІЇЄЪЬ".Contains(text[i - 1]);
                string lat = baseLat;
                if (ukrainianCyrillic)
                {
                    lat = lo switch
                    {
                        'г' => "h",
                        'и' => "y",
                        'й' => atWordStart ? "y" : "i",
                        'є' => atWordStart ? "ye" : "ie",
                        'ї' => atWordStart ? "yi" : "i",
                        'ю' => atWordStart ? "yu" : "iu",
                        'я' => atWordStart ? "ya" : "ia",
                        _ => baseLat
                    };
                }
                else
                {
                    if (lo == 'е' && prevSoftOrBoundary) lat = "ye";
                }
                sb.Append(char.IsUpper(c) && lat.Length > 0 ? char.ToUpperInvariant(lat[0]) + lat[1..] : lat);
                changed = true;
                i++;
            }
            else
            {
                sb.Append(c);
                i++;
            }
        }
        return changed ? sb.ToString() : null;
    }

    // ---- Full Korean Revised Romanization (with phonological liaison, aspiration, palatalization & assimilation) ----
    private const int IniIeung = 11, IniG = 0, IniD = 3, IniR = 5, IniM = 6, IniB = 7, IniS = 9, IniJ = 12, IniCh = 14, IniK = 15, IniT = 16, IniP = 17, IniH = 18;
    private const int FinNone = 0, FinG = 1, FinKk = 2, FinGs = 3, FinN = 4, FinNj = 5, FinNh = 6, FinD = 7, FinL = 8, FinLg = 9, FinLm = 10, FinLb = 11, FinLs = 12, FinLt = 13, FinLp = 14, FinLh = 15, FinM = 16, FinB = 17, FinBs = 18, FinS = 19, FinSs = 20, FinNg = 21, FinJ = 22, FinCh = 23, FinK = 24, FinT = 25, FinP = 26, FinH = 27;
    private const int SndNone = 0, SndK = 1, SndN = 2, SndT = 3, SndL = 4, SndM = 5, SndP = 6, SndNg = 7;

    private static readonly string[] IniRom = ["g", "kk", "n", "d", "tt", "r", "m", "b", "pp", "s", "ss", "", "j", "jj", "ch", "k", "t", "p", "h"];
    private static readonly string[] VowelRom = ["a", "ae", "ya", "yae", "eo", "e", "yeo", "ye", "o", "wa", "wae", "oe", "yo", "u", "wo", "we", "wi", "yu", "eu", "ui", "i"];
    private static readonly string[] SndRom = ["", "k", "n", "t", "l", "m", "p", "ng"];

    private static bool IsHangul(char c) => c is >= '\uAC00' and <= '\uD7A3';

    private static string RomanizeHangulRun(ReadOnlySpan<char> run)
    {
        int n = run.Length;
        Span<int> ini = stackalloc int[n];
        Span<int> vow = stackalloc int[n];
        Span<int> fin = stackalloc int[n];
        for (int k = 0; k < n; k++)
        {
            int s = run[k] - 0xAC00;
            ini[k] = s / 588;
            vow[k] = (s % 588) / 28;
            fin[k] = s % 28;
        }

        static int FinalAsIni(int f) => f switch
        {
            FinG => IniG, FinKk => 1, FinN => 2, FinD => IniD, FinL => IniR, FinM => IniM, FinB => IniB,
            FinS => IniS, FinSs => 10, FinJ => IniJ, FinCh => IniCh, FinK => IniK, FinT => IniT, FinP => IniP, _ => -1
        };

        static bool SplitCluster(int f, out int first, out int second)
        {
            (first, second) = f switch
            {
                FinGs => (FinG, IniS), FinNj => (FinN, IniJ), FinNh => (FinN, IniH), FinLg => (FinL, IniG),
                FinLm => (FinL, IniM), FinLb => (FinL, IniB), FinLs => (FinL, IniS), FinLt => (FinL, IniT),
                FinLp => (FinL, IniP), FinLh => (FinL, IniH), FinBs => (FinB, IniS), _ => (0, 0)
            };
            return first != 0;
        }

        for (int i = 0; i + 1 < n; i++)
        {
            int f = fin[i];
            if (f == FinNone) continue;
            int next = ini[i + 1];
            bool toI = vow[i + 1] == 20;
            if (next == IniIeung)
            {
                if (f == FinNg) continue;
                if (f == FinH) fin[i] = FinNone;
                else if (SplitCluster(f, out int f1, out int s2))
                {
                    fin[i] = f1;
                    if (s2 != IniH) next = s2;
                }
                else
                {
                    next = FinalAsIni(f);
                    fin[i] = FinNone;
                }
                if (toI && next == IniD) next = IniJ;
                else if (toI && next == IniT) next = IniCh;
                ini[i + 1] = next;
            }
            else if (next == IniH)
            {
                int keep = FinNone, f2 = f;
                if (SplitCluster(f, out int f1, out int s2) && s2 != IniH)
                {
                    keep = f1;
                    f2 = s2 == IniG ? FinG : s2 == IniB ? FinB : s2 == IniJ ? FinJ : FinNone;
                }
                switch (f2)
                {
                    case FinG or FinKk or FinK: ini[i + 1] = IniK; fin[i] = keep; break;
                    case FinB or FinP: ini[i + 1] = IniP; fin[i] = keep; break;
                    case FinJ: ini[i + 1] = IniCh; fin[i] = keep; break;
                    case FinD or FinS or FinSs or FinCh or FinT: ini[i + 1] = toI ? IniCh : IniT; fin[i] = keep; break;
                    case FinH: fin[i] = FinNone; break;
                    default: if (f == FinNh) fin[i] = FinN; else if (f == FinLh) fin[i] = FinL; break;
                }
            }
            else if (f is FinH or FinNh or FinLh)
            {
                int rest = f == FinNh ? FinN : f == FinLh ? FinL : FinNone;
                if (next == IniG) { ini[i + 1] = IniK; fin[i] = rest; }
                else if (next == IniD) { ini[i + 1] = IniT; fin[i] = rest; }
                else if (next == IniJ) { ini[i + 1] = IniCh; fin[i] = rest; }
                else if (next == IniS) { fin[i] = rest; }
                else if (next == 2) { fin[i] = rest == FinNone ? FinN : rest; }
            }
        }

        Span<int> snd = stackalloc int[n];
        for (int i = 0; i < n; i++)
        {
            int nextIni = i + 1 < n ? ini[i + 1] : -1;
            snd[i] = fin[i] switch
            {
                FinG or FinKk or FinK or FinGs => SndK,
                FinLg => nextIni == IniG ? SndL : SndK,
                FinN or FinNj or FinNh => SndN,
                FinD or FinS or FinSs or FinJ or FinCh or FinT or FinH => SndT,
                FinL or FinLb or FinLs or FinLt or FinLh => SndL,
                FinM or FinLm => SndM,
                FinB or FinP or FinBs or FinLp => SndP,
                FinNg => SndNg,
                _ => SndNone
            };
        }

        for (int i = 0; i + 1 < n; i++)
        {
            int next = ini[i + 1];
            if (next == IniR)
            {
                if (snd[i] == SndN) snd[i] = SndL;
                else if (snd[i] is SndM or SndNg or SndK or SndP or SndT) ini[i + 1] = 2; // -> n
            }
            else if (next == 2 && snd[i] == SndL)
            {
                ini[i + 1] = IniR;
            }
            if (ini[i + 1] is 2 or IniM)
            {
                if (snd[i] == SndK) snd[i] = SndNg;
                else if (snd[i] == SndT) snd[i] = SndN;
                else if (snd[i] == SndP) snd[i] = SndM;
            }
        }

        var sb = new StringBuilder(n * 3);
        for (int i = 0; i < n; i++)
        {
            bool lAfterL = ini[i] == IniR && i > 0 && snd[i - 1] == SndL;
            sb.Append(lAfterL ? "l" : IniRom[ini[i]]);
            sb.Append(VowelRom[vow[i]]);
            sb.Append(SndRom[snd[i]]);
        }
        return sb.ToString();
    }

    // ---- Japanese Kana Hepburn Romanization ----
    private static bool IsKana(char c) =>
        (c is >= '\u3041' and <= '\u3096') || (c is >= '\u30A1' and <= '\u30FA') || (c is >= '\u31F0' and <= '\u31FF') || c is '\u30FC' or '\uFF70';

    private static char ToHira(char c) => (c is >= '\u30A1' and <= '\u30F6') ? (char)(c - 0x60) : c;

    private static string RomanizeKanaRun(ReadOnlySpan<char> run)
    {
        var sb = new StringBuilder(run.Length * 2);
        bool sokuon = false;
        char lastVowel = '\0';

        void EmitSyl(string syl)
        {
            if (string.IsNullOrEmpty(syl)) return;
            if (sokuon)
            {
                sokuon = false;
                char c0 = syl[0];
                if (c0 is not ('a' or 'e' or 'i' or 'o' or 'u' or 'n'))
                    sb.Append(c0 == 'c' && syl.StartsWith("ch", StringComparison.Ordinal) ? 't' : c0);
            }
            sb.Append(syl);
            lastVowel = syl[^1];
        }

        for (int i = 0; i < run.Length; i++)
        {
            char ch = ToHira(run[i]);
            if (ch is '\u30FC' or '\uFF70')
            {
                if (lastVowel is 'a' or 'e' or 'i' or 'o' or 'u') sb.Append(lastVowel);
                continue;
            }
            if (ch == 'っ') { sokuon = true; continue; }
            if (i + 1 < run.Length)
            {
                var pair = string.Concat(ch, ToHira(run[i + 1]));
                if (KanaDigraphs.TryGetValue(pair, out var dig))
                {
                    EmitSyl(dig);
                    i++;
                    continue;
                }
            }
            if (KanaMonographs.TryGetValue(ch, out var mono))
            {
                EmitSyl(mono);
                continue;
            }
            sb.Append(run[i]);
            lastVowel = '\0';
        }
        return sb.ToString();
    }

    private static readonly Dictionary<string, string> KanaDigraphs = new(StringComparer.Ordinal)
    {
        ["きゃ"] = "kya", ["きゅ"] = "kyu", ["きょ"] = "kyo", ["ぎゃ"] = "gya", ["ぎゅ"] = "gyu", ["ぎょ"] = "gyo",
        ["しゃ"] = "sha", ["しゅ"] = "shu", ["しょ"] = "sho", ["じゃ"] = "ja", ["じゅ"] = "ju", ["じょ"] = "jo",
        ["ちゃ"] = "cha", ["ちゅ"] = "chu", ["ちょ"] = "cho", ["にゃ"] = "nya", ["にゅ"] = "nyu", ["にょ"] = "nyo",
        ["ひゃ"] = "hya", ["ひゅ"] = "hyu", ["ひょ"] = "hyo", ["びゃ"] = "bya", ["びゅ"] = "byu", ["びょ"] = "byo",
        ["ぴゃ"] = "pya", ["ぴゅ"] = "pyu", ["ぴょ"] = "pyo", ["みゃ"] = "mya", ["みゅ"] = "myu", ["みょ"] = "myo",
        ["りゃ"] = "rya", ["りゅ"] = "ryu", ["りょ"] = "ryo", ["ふぁ"] = "fa", ["ふぃ"] = "fi", ["ふぇ"] = "fe", ["ふぉ"] = "fo",
        ["てぃ"] = "ti", ["でぃ"] = "di", ["ゔぁ"] = "va", ["ゔぃ"] = "vi", ["ゔぇ"] = "ve", ["ゔぉ"] = "vo"
    };

    private static readonly Dictionary<char, string> KanaMonographs = new()
    {
        ['あ'] = "a", ['い'] = "i", ['う'] = "u", ['え'] = "e", ['お'] = "o",
        ['か'] = "ka", ['き'] = "ki", ['く'] = "ku", ['け'] = "ke", ['こ'] = "ko",
        ['さ'] = "sa", ['し'] = "shi", ['す'] = "su", ['せ'] = "se", ['そ'] = "so",
        ['た'] = "ta", ['ち'] = "chi", ['つ'] = "tsu", ['て'] = "te", ['と'] = "to",
        ['な'] = "na", ['に'] = "ni", ['ぬ'] = "nu", ['ね'] = "ne", ['の'] = "no",
        ['は'] = "ha", ['ひ'] = "hi", ['ふ'] = "fu", ['へ'] = "he", ['ほ'] = "ho",
        ['ま'] = "ma", ['み'] = "mi", ['む'] = "mu", ['め'] = "me", ['も'] = "mo",
        ['や'] = "ya", ['ゆ'] = "yu", ['よ'] = "yo",
        ['ら'] = "ra", ['り'] = "ri", ['る'] = "ru", ['れ'] = "re", ['ろ'] = "ro",
        ['わ'] = "wa", ['を'] = "o", ['ん'] = "n",
        ['が'] = "ga", ['ぎ'] = "gi", ['ぐ'] = "gu", ['げ'] = "ge", ['ご'] = "go",
        ['ざ'] = "za", ['じ'] = "ji", ['ず'] = "zu", ['ぜ'] = "ze", ['ぞ'] = "zo",
        ['だ'] = "da", ['ぢ'] = "ji", ['づ'] = "zu", ['で'] = "de", ['ど'] = "do",
        ['ば'] = "ba", ['び'] = "bi", ['ぶ'] = "bu", ['べ'] = "be", ['ぼ'] = "bo",
        ['ぱ'] = "pa", ['ぴ'] = "pi", ['ぷ'] = "pu", ['ぺ'] = "pe", ['ぽ'] = "po",
        ['ぁ'] = "a", ['ぃ'] = "i", ['ぅ'] = "u", ['ぇ'] = "e", ['ぉ'] = "o", ['ゔ'] = "vu"
    };

    private static readonly Dictionary<char, string> CyrillicMap = new()
    {
        ['а'] = "a", ['б'] = "b", ['в'] = "v", ['г'] = "g", ['ґ'] = "g", ['д'] = "d", ['е'] = "e", ['ё'] = "yo",
        ['ж'] = "zh", ['з'] = "z", ['и'] = "i", ['й'] = "y", ['к'] = "k", ['л'] = "l", ['м'] = "m",
        ['н'] = "n", ['о'] = "o", ['п'] = "p", ['р'] = "r", ['с'] = "s", ['т'] = "t", ['у'] = "u",
        ['ф'] = "f", ['х'] = "kh", ['ц'] = "ts", ['ч'] = "ch", ['ш'] = "sh", ['щ'] = "shch", ['ъ'] = "",
        ['ы'] = "y", ['ь'] = "", ['э'] = "e", ['ю'] = "yu", ['я'] = "ya", ['і'] = "i", ['ї'] = "yi", ['є'] = "ye"
    };

    private sealed class RomCacheDto
    {
        public int v { get; set; }
        public string fp { get; set; } = "";
        public int script { get; set; }
        public string? lang { get; set; }
        public List<string>? lines { get; set; }
    }
}
