using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Text.Json;
using OmniTune.Core.Storage;

namespace OmniTune.Core;

public static class I18n
{
    private static Dictionary<string, string> _strings = [];
    public static string CurrentLanguage { get; private set; } = "en";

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

    public static void Load(string? languageCode = null)
    {
        var lang = string.IsNullOrWhiteSpace(languageCode)
            ? CultureInfo.CurrentUICulture.TwoLetterISOLanguageName.ToLowerInvariant()
            : languageCode.ToLowerInvariant();

        if (Array.TrueForAll(SupportedLanguages, l => l.Code != lang))
            lang = "en";

        CurrentLanguage = lang;
        _strings = [];

        if (lang == "tr") return; // Turkish keys are identity

        var file = Path.Combine(AppPaths.AssetsDir, "i18n", $"{lang}.json");
        if (!File.Exists(file))
            file = Path.Combine(AppPaths.AssetsDir, "i18n", "en.json");
        if (!File.Exists(file)) return;

        try
        {
            using var doc = JsonDocument.Parse(File.ReadAllText(file));
            if (doc.RootElement.ValueKind == JsonValueKind.Object)
            {
                foreach (var prop in doc.RootElement.EnumerateObject())
                {
                    if (prop.Value.ValueKind == JsonValueKind.String)
                        _strings[prop.Name] = prop.Value.GetString()!;
                }
            }
        }
        catch { }
    }

    public static string Tr(string key)
    {
        if (string.IsNullOrEmpty(key)) return key;
        var val = _strings.TryGetValue(key, out var found) && !string.IsNullOrEmpty(found) ? found : key;
        return val.Replace("ShadeTube", "OmniTune", StringComparison.Ordinal);
    }

    public static string Tr(string key, params object[] args)
    {
        var fmt = Tr(key);
        try { return string.Format(CultureInfo.CurrentCulture, fmt, args); }
        catch { return fmt; }
    }
}
