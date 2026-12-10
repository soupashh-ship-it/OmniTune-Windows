using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Net.Http;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using System.Threading.Tasks;
using OmniTune.Audio.Dsp;
using OmniTune.Core;
using OmniTune.Core.Storage;

namespace OmniTune.Services.Audio;

public sealed record AutoEqCatalogEntry(string Name, string Source, string RelativePath, string Url)
{
    public string DisplayName => string.IsNullOrEmpty(Source) ? Name : $"{Name} ({Source})";
}

/// <summary>
/// Online AutoEq catalog service (~8,800+ headphone parametric EQ profiles from jaakkopasanen/AutoEq INDEX.md),
/// with 7-day disk index cache, FNV-1a profile file cache, and persistent device-to-profile store (autoeq.json).
/// </summary>
public sealed class AutoEqCatalogService
{
    public static AutoEqCatalogService Current { get; } = new();

    private const string IndexUrl = "https://raw.githubusercontent.com/jaakkopasanen/AutoEq/master/results/INDEX.md";
    private const string BaseRawUrl = "https://raw.githubusercontent.com/jaakkopasanen/AutoEq/master/results/";

    private readonly object _sync = new();
    private List<AutoEqCatalogEntry> _catalog = [];
    private Dictionary<string, string> _deviceProfiles = new(StringComparer.Ordinal);
    private bool _indexLoaded;

    private string IndexCachePath => Path.Combine(AppPaths.AutoEqCacheDir, "INDEX.md");

    private AutoEqCatalogService()
    {
        LoadDeviceMap();
    }

    public int CatalogCount { get { lock (_sync) return _catalog.Count; } }

    public async Task<IReadOnlyList<AutoEqCatalogEntry>> EnsureCatalogAsync(bool forceRefresh = false, CancellationToken ct = default)
    {
        lock (_sync)
        {
            if (_indexLoaded && !forceRefresh && _catalog.Count > 0)
                return _catalog;
        }

        string mdText = "";
        Directory.CreateDirectory(AppPaths.AutoEqCacheDir);

        bool cacheFresh = File.Exists(IndexCachePath) &&
                          (DateTime.UtcNow - File.GetLastWriteTimeUtc(IndexCachePath)).TotalDays < 7.0;

        if (!forceRefresh && cacheFresh)
        {
            mdText = await File.ReadAllTextAsync(IndexCachePath, ct);
        }
        else
        {
            try
            {
                using var req = new HttpRequestMessage(HttpMethod.Get, IndexUrl);
                req.Headers.UserAgent.ParseAdd("OmniTune/1.0");
                using var resp = await HttpHelper.Client.SendAsync(req, ct);
                if (resp.IsSuccessStatusCode)
                {
                    mdText = await resp.Content.ReadAsStringAsync(ct);
                    if (mdText.Length > 4096)
                        await File.WriteAllTextAsync(IndexCachePath, mdText, ct);
                }
            }
            catch { }

            if (string.IsNullOrEmpty(mdText) && File.Exists(IndexCachePath))
                mdText = await File.ReadAllTextAsync(IndexCachePath, ct);
        }

        var parsed = ParseIndexMarkdown(mdText);
        lock (_sync)
        {
            _catalog = parsed;
            _indexLoaded = true;
        }
        return parsed;
    }

    public static List<AutoEqCatalogEntry> ParseIndexMarkdown(string mdText)
    {
        var list = new List<AutoEqCatalogEntry>(9000);
        if (string.IsNullOrWhiteSpace(mdText)) return list;

        // Matches: - [Brand Model](results/...) or [Model](./oratory1990/over-ear/Model)
        var rx = new Regex(@"-\s+\[([^\]]+)\]\(([^)]+)\)", RegexOptions.Compiled);
        foreach (Match m in rx.Matches(mdText))
        {
            string name = m.Groups[1].Value.Trim();
            string rawRel = Uri.UnescapeDataString(m.Groups[2].Value.Trim());
            if (rawRel.StartsWith("./", StringComparison.Ordinal)) rawRel = rawRel[2..];
            if (rawRel.StartsWith("results/", StringComparison.OrdinalIgnoreCase)) rawRel = rawRel[8..];

            var segs = rawRel.Split('/', StringSplitOptions.RemoveEmptyEntries);
            string source = segs.Length > 0 ? segs[0] : "";

            // Build direct ParametricEQ.txt raw URL from AutoEq results tree
            string leafName = segs.Length > 0 ? segs[^1] : name;
            string encodedPath = string.Join("/", segs.Select(Uri.EscapeDataString));
            string fileUrl = $"{BaseRawUrl}{encodedPath}/{Uri.EscapeDataString(leafName + " ParametricEQ.txt")}";
            list.Add(new AutoEqCatalogEntry(name, source, rawRel, fileUrl));
        }
        return list;
    }

    public IReadOnlyList<AutoEqCatalogEntry> Search(string query, int limit = 80)
    {
        List<AutoEqCatalogEntry> snapshot;
        lock (_sync) snapshot = _catalog;
        if (snapshot.Count == 0 && File.Exists(IndexCachePath))
        {
            snapshot = ParseIndexMarkdown(File.ReadAllText(IndexCachePath));
            lock (_sync) { _catalog = snapshot; _indexLoaded = true; }
        }

        if (string.IsNullOrWhiteSpace(query))
            return snapshot.Take(limit).ToList();

        var tokens = query.Split(' ', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries);
        var results = new List<AutoEqCatalogEntry>(limit);
        foreach (var item in snapshot)
        {
            bool match = true;
            for (int i = 0; i < tokens.Length; i++)
            {
                if (!item.Name.Contains(tokens[i], StringComparison.OrdinalIgnoreCase) &&
                    !item.Source.Contains(tokens[i], StringComparison.OrdinalIgnoreCase))
                {
                    match = false;
                    break;
                }
            }
            if (match)
            {
                results.Add(item);
                if (results.Count >= limit) break;
            }
        }
        return results;
    }

    public async Task<PeqProfile?> DownloadProfileAsync(AutoEqCatalogEntry entry, CancellationToken ct = default)
    {
        Directory.CreateDirectory(AppPaths.AutoEqCacheDir);
        ulong hash = ComputeFnv1a64(entry.RelativePath);
        string localPath = Path.Combine(AppPaths.AutoEqCacheDir, $"{hash:x16}.txt");

        string text = "";
        if (File.Exists(localPath))
        {
            text = await File.ReadAllTextAsync(localPath, ct);
        }
        else
        {
            using var req = new HttpRequestMessage(HttpMethod.Get, entry.Url);
            req.Headers.UserAgent.ParseAdd("OmniTune/1.0");
            using var resp = await HttpHelper.Client.SendAsync(req, ct);
            resp.EnsureSuccessStatusCode();
            text = await resp.Content.ReadAsStringAsync(ct);
            string tagged = $"# Profile: {entry.DisplayName}\n{text}";
            await File.WriteAllTextAsync(localPath, tagged, ct);
        }

        var profile = PeqProfile.ParseApo(entry.DisplayName, text);
        return profile.Bands.Count > 0 ? profile : null;
    }

    public void BindProfileToDevice(string deviceId, string profileName)
    {
        string dk = string.IsNullOrEmpty(deviceId) ? "default" : deviceId;
        lock (_sync)
        {
            if (string.IsNullOrEmpty(profileName))
            {
                _deviceProfiles.Remove(dk);
                AppSettings.Current.DeviceEqProfiles.Remove(dk);
            }
            else
            {
                _deviceProfiles[dk] = profileName;
                AppSettings.Current.DeviceEqProfiles[dk] = profileName;
            }
        }
        SaveDeviceMap();
        AppSettings.Current.MarkDirty();
    }

    private void LoadDeviceMap()
    {
        var map = SafeStorage.ReadJson<Dictionary<string, string>>(AppPaths.AutoEqStoreFile);
        foreach (var kv in map)
        {
            _deviceProfiles[kv.Key] = kv.Value;
            if (!AppSettings.Current.DeviceEqProfiles.ContainsKey(kv.Key))
                AppSettings.Current.DeviceEqProfiles[kv.Key] = kv.Value;
        }
    }

    private void SaveDeviceMap()
    {
        Dictionary<string, string> snap;
        lock (_sync) snap = new Dictionary<string, string>(_deviceProfiles);
        SafeStorage.WriteJson(AppPaths.AutoEqStoreFile, snap);
    }

    private static ulong ComputeFnv1a64(string text)
    {
        ulong hash = 14695981039346656037UL;
        foreach (byte b in Encoding.UTF8.GetBytes(text))
        {
            hash ^= b;
            hash *= 1099511628211UL;
        }
        return hash;
    }
}
