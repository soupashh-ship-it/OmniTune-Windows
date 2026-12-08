using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Text;
using System.Text.Json;
using OmniTune.Core.Storage;

namespace OmniTune.Core;

public sealed class PluralEntry
{
    public string One { get; set; } = "";
    public string Few { get; set; } = "";
    public string Many { get; set; } = "";
    public string Other { get; set; } = "";

    public string Pick(string cat) => cat switch
    {
        "one" => !string.IsNullOrEmpty(One) ? One : Other,
        "few" => !string.IsNullOrEmpty(Few) ? Few : Other,
        "many" => !string.IsNullOrEmpty(Many) ? Many : Other,
        _ => Other
    };
}

public static class I18n
{
    private static readonly object _sync = new();
    private static Dictionary<string, string> _strings = new(StringComparer.Ordinal);
    private static Dictionary<string, PluralEntry> _plurals = new(StringComparer.Ordinal);
    private static Dictionary<string, string> _enToTrKey = new(StringComparer.OrdinalIgnoreCase);
    private static Dictionary<string, string> _enPluralToTrKey = new(StringComparer.OrdinalIgnoreCase);

    /// <summary>Curated mapping from OmniTune English UI phrases to ShadeTube Turkish catalog keys.</summary>
    private static readonly Dictionary<string, string> ExtraEnToTr = new(StringComparer.OrdinalIgnoreCase)
    {
        ["Local Files"] = "Yerel dosyalar",
        ["New Releases"] = "Yeni çıkanlar",
        ["Rule Playlists"] = "Akıllı listeler",
        ["PLAYLISTS"] = "Çalma listeleri",
        ["MORE"] = "Daha fazla",
        ["Now Playing"] = "Şimdi çalıyor",
        ["Listen Together"] = "Birlikte dinle",
        ["Sleep Timer"] = "Uyku zamanlayıcı",
        ["Video Mode"] = "Video",
        ["Mini Player"] = "Mini oynatıcı",
        ["Minimize"] = "Küçült",
        ["Expand Now Playing"] = "Genişlet",
        ["Audio & Output"] = "Ses",
        ["Appearance & Theme"] = "Görünüm",
        ["Spotify account"] = "Spotify hesabı",
        ["Connections"] = "Bağlantılar",
        ["Window and system"] = "Pencere ve sistem",
        ["Keyboard shortcuts"] = "Klavye kısayolları",
        ["Downloads and offline"] = "İndirilenler",
        ["Local music"] = "Yerel müzik",
        ["Library and storage"] = "Kitaplık ve depolama",
        ["Listen together"] = "Birlikte dinle",
        ["Content filters"] = "İçerik filtreleri",
        ["Blocklist"] = "Engellenenler",
        ["Theme preset"] = "Tema",
        ["Accent color"] = "Vurgu rengi",
        ["UI scale"] = "Arayüz ölçeği",
        ["Compact lists"] = "Sıkışık görünüm",
        ["Page transitions"] = "Sayfa geçişleri",
        ["Reduce motion"] = "Hareketleri azalt",
        ["Check for updates"] = "Güncellemeleri denetle",
        ["Checking…"] = "Denetleniyor…",
        ["Checking..."] = "Denetleniyor…",
        ["Release notes"] = "Notlar",
        ["Skip this version"] = "Bu sürümü atla",
        ["Download and install"] = "İndir ve kur",
        ["Cancel"] = "Vazgeç",
        ["Uninstall"] = "Uygulamayı kaldır",
        ["Phone remote server"] = "Telefondan kumanda",
        ["Pair your phone"] = "Telefonunla tara",
        ["Copy link"] = "Bağlantıyı kopyala",
        ["Revoke"] = "Bağlantıyı kes",
        ["Port"] = "Bağlantı noktası",
        ["Spotify"] = "Spotify",
        ["Connect Spotify"] = "Spotify'a bağlan",
        ["Follow"] = "Takip et",
        ["Following"] = "Takip ediliyor",
        ["Start Radio"] = "Radyo başlat",
        ["Popular"] = "Popüler",
        ["Songs"] = "Şarkılar",
        ["Albums"] = "Albümler",
        ["Artists"] = "Sanatçılar",
        ["Playlists"] = "Çalma listeleri",
        ["Play next"] = "Sonra çal",
        ["Add to queue"] = "Sıraya ekle",
        ["Preview 20s"] = "20 sn önizleme",
        ["Block Song"] = "Şarkıyı engelle",
        ["Open"] = "Aç",
        ["Pin to Home"] = "Ana sayfaya sabitle",
        ["Unpin from Home"] = "Sabitlemeyi kaldır",
        ["System"] = "Sistem",
        ["Restart required"] = "Değişiklik yeniden başlatmada tam uygulanır",
        ["Off"] = "Kapalı",
        ["Mark"] = "İşaretle",
        ["Hide"] = "Gizle",
        ["Clear blocklist"] = "Listeyi temizle",
        ["Save"] = "Kaydet",
        ["Close"] = "Kapat",
        ["Retry"] = "Tekrar dene",
        ["Try again"] = "Tekrar dene",
        ["Loading..."] = "Yükleniyor…",
        ["Update now"] = "Şimdi güncelle",
        ["Expand all"] = "Tümünü aç",
        ["Collapse all"] = "Tümünü kapat",
        ["Show lyrics"] = "Şarkı sözleri",
        ["Hide lyrics"] = "Sözleri gizle",
        ["Turn off sleep timer"] = "Uyku zamanlayıcıyı kapat",
        ["End of current track"] = "Bu parça bitince durdur",
        ["End of chapter"] = "Bu bölüm bitince durdur",
        ["Sleep timer cancelled"] = "Uyku zamanlayıcı kapatıldı"
    };

    public static string CurrentLanguage { get; private set; } = "en";
    public static string ConfiguredLanguage { get; private set; } = "";
    public static event Action? OnLanguageChanged;

    public static readonly (string Code, string Name)[] SupportedLanguages =
    [
        ("en", "English"),
        ("tr", "Türkçe"),
        ("de", "Deutsch"),
        ("es", "Español"),
        ("fr", "Français"),
        ("pt", "Português (BR)"),
        ("ru", "Русский"),
        ("uk", "Українська"),
        ("id", "Bahasa Indonesia"),
        ("ja", "日本語"),
        ("ko", "한국어")
    ];

    public static string ResolveSystemLanguage()
    {
        var iso = CultureInfo.CurrentUICulture.TwoLetterISOLanguageName.ToLowerInvariant();
        return Array.Exists(SupportedLanguages, l => l.Code == iso) ? iso : "en";
    }

    public static void Load(string? languageCode = null)
    {
        ConfiguredLanguage = languageCode?.Trim().ToLowerInvariant() ?? "";
        var lang = string.IsNullOrWhiteSpace(ConfiguredLanguage)
            ? ResolveSystemLanguage()
            : ConfiguredLanguage;

        if (!Array.Exists(SupportedLanguages, l => l.Code == lang))
            lang = "en";

        var enStrings = new Dictionary<string, string>(StringComparer.Ordinal);
        var enPlurals = new Dictionary<string, PluralEntry>(StringComparer.Ordinal);
        var enToTr = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        var enPluralToTr = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);

        LoadJsonFile(Path.Combine(AppPaths.AssetsDir, "i18n", "en.json"), enStrings, enPlurals);
        foreach (var (trKey, enVal) in enStrings)
        {
            var normalized = ApplyBrand(enVal);
            enToTr.TryAdd(normalized, trKey);
            enToTr.TryAdd(enVal, trKey);
        }
        foreach (var (trKey, pEntry) in enPlurals)
        {
            if (!string.IsNullOrEmpty(pEntry.One)) enPluralToTr.TryAdd(ApplyBrand(pEntry.One), trKey);
            if (!string.IsNullOrEmpty(pEntry.Other)) enPluralToTr.TryAdd(ApplyBrand(pEntry.Other), trKey);
        }

        var nextStrings = new Dictionary<string, string>(StringComparer.Ordinal);
        var nextPlurals = new Dictionary<string, PluralEntry>(StringComparer.Ordinal);

        if (lang == "en")
        {
            nextStrings = enStrings;
            nextPlurals = enPlurals;
        }
        else if (lang != "tr")
        {
            var file = Path.Combine(AppPaths.AssetsDir, "i18n", $"{lang}.json");
            if (File.Exists(file))
                LoadJsonFile(file, nextStrings, nextPlurals);
            else
            {
                nextStrings = enStrings;
                nextPlurals = enPlurals;
            }
        }

        lock (_sync)
        {
            CurrentLanguage = lang;
            _strings = nextStrings;
            _plurals = nextPlurals;
            _enToTrKey = enToTr;
            _enPluralToTrKey = enPluralToTr;
        }

        OnLanguageChanged?.Invoke();
    }

    private static void LoadJsonFile(string path, Dictionary<string, string> strMap, Dictionary<string, PluralEntry> pluralMap)
    {
        if (!File.Exists(path)) return;
        try
        {
            using var doc = JsonDocument.Parse(File.ReadAllText(path, Encoding.UTF8));
            if (doc.RootElement.ValueKind != JsonValueKind.Object) return;
            foreach (var prop in doc.RootElement.EnumerateObject())
            {
                if (prop.Value.ValueKind == JsonValueKind.String)
                {
                    var s = prop.Value.GetString();
                    if (s != null) strMap[prop.Name] = s;
                }
                else if (prop.Value.ValueKind == JsonValueKind.Object)
                {
                    static string ReadForm(JsonElement o, string name) =>
                        o.TryGetProperty(name, out var p) && p.ValueKind == JsonValueKind.String ? (p.GetString() ?? "") : "";
                    string other = ReadForm(prop.Value, "other");
                    if (string.IsNullOrEmpty(other)) continue;
                    pluralMap[prop.Name] = new PluralEntry
                    {
                        One = ReadForm(prop.Value, "one"),
                        Few = ReadForm(prop.Value, "few"),
                        Many = ReadForm(prop.Value, "many"),
                        Other = other
                    };
                }
            }
        }
        catch { }
    }

    public static string Tr(string key)
    {
        if (string.IsNullOrEmpty(key)) return key;

        lock (_sync)
        {
            if (CurrentLanguage == "tr")
            {
                if (_strings.TryGetValue(key, out var t)) return ApplyBrand(t);
                if (ExtraEnToTr.TryGetValue(key, out var extra)) return extra;
                if (_enToTrKey.TryGetValue(key, out var mapped)) return mapped;
                return ApplyBrand(key);
            }

            if (_strings.TryGetValue(key, out var found) && !string.IsNullOrEmpty(found))
                return ApplyBrand(found);

            if ((ExtraEnToTr.TryGetValue(key, out var trKey) || _enToTrKey.TryGetValue(key, out trKey)) &&
                _strings.TryGetValue(trKey, out var trVal) && !string.IsNullOrEmpty(trVal))
            {
                return ApplyBrand(trVal);
            }
        }

        return ApplyBrand(key);
    }

    public static string Tr(string key, params object[] args)
    {
        var template = Tr(key);
        return FormatPlaceholders(template, args);
    }

    public static string CldrCategory(string langCode, long count)
    {
        long a = count < 0 ? -count : count;
        if (langCode is "ru" or "uk")
        {
            long m10 = a % 10;
            long m100 = a % 100;
            if (m10 == 1 && m100 != 11) return "one";
            if (m10 is >= 2 and <= 4 && !(m100 is >= 12 and <= 14)) return "few";
            return "many";
        }
        if (langCode is "fr" or "pt") return a <= 1 ? "one" : "other";
        if (langCode is "ja" or "ko" or "id" or "tr") return "other";
        return a == 1 ? "one" : "other";
    }

    public static string Plural(string key, long count, params object[] extraArgs)
    {
        if (string.IsNullOrEmpty(key)) return key;

        string template;
        lock (_sync)
        {
            string cat = CldrCategory(CurrentLanguage, count);
            if (_plurals.TryGetValue(key, out var entry))
                template = entry.Pick(cat);
            else if (_enPluralToTrKey.TryGetValue(key, out var trKey) && _plurals.TryGetValue(trKey, out var mappedEntry))
                template = mappedEntry.Pick(cat);
            else if (CurrentLanguage == "tr")
                template = _enPluralToTrKey.TryGetValue(key, out var trSource) ? trSource : key;
            else
                template = Tr(key);
        }

        template = ApplyBrand(template);
        var allArgs = new object[1 + extraArgs.Length];
        allArgs[0] = count;
        for (int i = 0; i < extraArgs.Length; i++)
            allArgs[i + 1] = extraArgs[i];
        return FormatPlaceholders(template, allArgs);
    }

    private static string FormatPlaceholders(string template, object[] args)
    {
        if (args.Length == 0 || string.IsNullOrEmpty(template)) return template;

        if (template.Contains("{}", StringComparison.Ordinal))
        {
            var sb = new StringBuilder(template.Length + 16);
            int argIdx = 0;
            int pos = 0;
            while (pos < template.Length)
            {
                int next = template.IndexOf("{}", pos, StringComparison.Ordinal);
                if (next < 0)
                {
                    sb.Append(template, pos, template.Length - pos);
                    break;
                }
                sb.Append(template, pos, next - pos);
                if (argIdx < args.Length)
                    sb.Append(Convert.ToString(args[argIdx++], CultureInfo.CurrentCulture));
                else
                    sb.Append("{}");
                pos = next + 2;
            }
            return sb.ToString();
        }

        try { return string.Format(CultureInfo.CurrentCulture, template, args); }
        catch { return template; }
    }

    private static string ApplyBrand(string value) =>
        value.Replace("ShadeTube", "OmniTune", StringComparison.Ordinal);
}
