using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Reflection;
using System.Text;
using System.Text.Json;

namespace OmniTune.Setup;

/// <summary>
/// Standalone embedded i18n helper for OmniTuneSetup (reads bundled assets/i18n JSON resources
/// matching Windows UI culture or user settings.json Language without external DLL dependencies).
/// </summary>
internal static class SetupI18n
{
    private static readonly Dictionary<string, string> ExtraEnToTr = new(StringComparer.OrdinalIgnoreCase)
    {
        ["Install"] = "Kur",
        ["Update"] = "Güncelle",
        ["Repair"] = "Onar",
        ["Uninstall"] = "Kaldır",
        ["Uninstall..."] = "Uygulamayı kaldır",
        ["Cancel"] = "Vazgeç",
        ["Close"] = "Kapat",
        ["Launch OmniTune"] = "OmniTune'u başlat",
        ["Open OmniTune when done"] = "Bitince aç",
        ["Start menu shortcut"] = "Başlat menüsü kısayolu",
        ["Desktop shortcut"] = "Masaüstü kısayolu",
        ["Start with Windows"] = "Windows ile başlat",
        ["INSTALL FOLDER"] = "Kurulum klasörü",
        ["Change..."] = "Değiştir…",
        ["Also delete settings and cache"] = "Ayarları ve önbelleği de sil"
    };

    private static readonly Dictionary<string, string> Strings = new(StringComparer.Ordinal);
    private static readonly Dictionary<string, string> EnToTr = new(StringComparer.OrdinalIgnoreCase);
    private static string _lang = "en";
    private static bool _initialized;

    public static void Init(string? overrideLang = null)
    {
        if (_initialized && string.IsNullOrWhiteSpace(overrideLang)) return;
        _initialized = true;
        Strings.Clear();
        EnToTr.Clear();

        string? configured = !string.IsNullOrWhiteSpace(overrideLang) ? overrideLang : TryReadSavedLanguage();
        string sysIso = CultureInfo.CurrentUICulture.TwoLetterISOLanguageName.ToLowerInvariant();
        _lang = !string.IsNullOrWhiteSpace(configured) ? configured!.Trim().ToLowerInvariant() : sysIso;
        string[] supported = ["en", "tr", "de", "es", "fr", "pt", "ru", "uk", "id", "ja", "ko"];
        if (!Array.Exists(supported, c => c == _lang)) _lang = "en";

        var enMap = LoadEmbeddedJson("en.json");
        foreach (var (trKey, enVal) in enMap)
        {
            var norm = enVal.Replace("ShadeTube", "OmniTune", StringComparison.Ordinal);
            EnToTr.TryAdd(norm, trKey);
            EnToTr.TryAdd(enVal, trKey);
        }

        var activeMap = _lang == "en" ? enMap : (_lang == "tr" ? new() : LoadEmbeddedJson($"{_lang}.json"));
        foreach (var kv in activeMap)
            Strings[kv.Key] = kv.Value;
    }

    public static string Tr(string key)
    {
        Init();
        if (string.IsNullOrEmpty(key)) return key;
        if (_lang == "tr")
        {
            if (ExtraEnToTr.TryGetValue(key, out var e)) return e;
            if (EnToTr.TryGetValue(key, out var m)) return m;
            return key.Replace("ShadeTube", "OmniTune", StringComparison.Ordinal);
        }
        if (Strings.TryGetValue(key, out var direct))
            return direct.Replace("ShadeTube", "OmniTune", StringComparison.Ordinal);
        if ((ExtraEnToTr.TryGetValue(key, out var tk) || EnToTr.TryGetValue(key, out tk)) &&
            Strings.TryGetValue(tk, out var translated))
        {
            return translated.Replace("ShadeTube", "OmniTune", StringComparison.Ordinal);
        }
        return key.Replace("ShadeTube", "OmniTune", StringComparison.Ordinal);
    }

    private static string? TryReadSavedLanguage()
    {
        try
        {
            var p = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "OmniTune", "settings.json");
            if (!File.Exists(p)) return null;
            using var doc = JsonDocument.Parse(File.ReadAllText(p));
            if (doc.RootElement.TryGetProperty("language", out var l) && l.ValueKind == JsonValueKind.String)
                return l.GetString();
        }
        catch { }
        return null;
    }

    private static Dictionary<string, string> LoadEmbeddedJson(string suffix)
    {
        var map = new Dictionary<string, string>(StringComparer.Ordinal);
        try
        {
            var asm = Assembly.GetExecutingAssembly();
            foreach (var resName in asm.GetManifestResourceNames())
            {
                if (!resName.EndsWith(suffix, StringComparison.OrdinalIgnoreCase)) continue;
                using var stream = asm.GetManifestResourceStream(resName);
                if (stream == null) continue;
                using var doc = JsonDocument.Parse(stream);
                if (doc.RootElement.ValueKind != JsonValueKind.Object) continue;
                foreach (var prop in doc.RootElement.EnumerateObject())
                {
                    if (prop.Value.ValueKind == JsonValueKind.String && prop.Value.GetString() is { } s)
                        map[prop.Name] = s;
                }
                break;
            }
        }
        catch { }
        return map;
    }
}
