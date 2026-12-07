using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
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
using OmniTune.Core.Storage;

namespace OmniTune.Services.Radio;

public sealed class RadioStoreData
{
    public List<RadioStation> Favorites { get; set; } = [];
    public List<RadioStation> Recent { get; set; } = [];
    public string SelectedCountry { get; set; } = "";
}

public sealed class RadioService
{
    private static readonly string[] DefaultMirrors =
    [
        "de1.api.radio-browser.info",
        "nl1.api.radio-browser.info",
        "at1.api.radio-browser.info",
        "fr1.api.radio-browser.info"
    ];

    public static readonly (string Tag, string Label)[] FeaturedGenres =
    [
        ("pop", "Pop"), ("rock", "Rock"), ("jazz", "Jazz"), ("classical", "Classical"),
        ("electronic", "Electronic"), ("hiphop", "Hip-Hop"), ("lofi", "Lo-Fi"),
        ("chillout", "Chill"), ("news", "News"), ("80s", "80s"), ("90s", "90s"), ("indie", "Indie")
    ];

    private readonly string _legacyFavFile = Path.Combine(AppPaths.BaseDir, "radio_favorites.json");
    private readonly ConcurrentDictionary<string, DateTime> _failedUntil = new(StringComparer.OrdinalIgnoreCase);
    private List<string> _mirrors = [];
    private RadioStoreData _store;

    public List<RadioStation> Favorites => _store.Favorites;
    public List<RadioStation> Recent => _store.Recent;
    public List<(long AtUnix, string Title)> HeardTitles { get; } = [];
    public string CurrentLiveTitle { get; private set; } = "";
    public string SelectedCountry
    {
        get => _store.SelectedCountry;
        set { _store.SelectedCountry = value; SaveStore(); }
    }

    public event Action? OnChanged;
    public event Action<string>? OnLiveTitleChanged;

    public RadioService()
    {
        _store = SafeStorage.ReadJson<RadioStoreData>(AppPaths.RadioStateFile);
        _store.Favorites ??= [];
        _store.Recent ??= [];
        if (_store.Favorites.Count == 0 && File.Exists(_legacyFavFile))
        {
            _store.Favorites = SafeStorage.ReadJson<List<RadioStation>>(_legacyFavFile);
            SaveStore();
        }
    }

    private void SaveStore() => SafeStorage.WriteJson(AppPaths.RadioStateFile, _store);

    private async Task<List<string>> GetMirrorsAsync(CancellationToken ct)
    {
        if (_mirrors.Count > 0) return _mirrors;
        try
        {
            var json = await HttpHelper.Client.GetStringAsync("https://all.api.radio-browser.info/json/servers", ct);
            using var doc = JsonDocument.Parse(json);
            var discovered = doc.RootElement.EnumerateArray()
                .Select(el => el.TryGetProperty("name", out var n) ? (n.GetString() ?? "") : "")
                .Where(n => !string.IsNullOrWhiteSpace(n))
                .Distinct(StringComparer.OrdinalIgnoreCase)
                .OrderBy(_ => Random.Shared.Next())
                .ToList();
            if (discovered.Count > 0) _mirrors = discovered;
        }
        catch { }
        if (_mirrors.Count == 0)
            _mirrors = DefaultMirrors.OrderBy(_ => Random.Shared.Next()).ToList();
        return _mirrors;
    }

    private async Task<string?> RequestJsonWithFailoverAsync(string pathAndQuery, CancellationToken ct)
    {
        var list = await GetMirrorsAsync(ct);
        foreach (var host in list)
        {
            if (_failedUntil.TryGetValue(host, out var until) && until > DateTime.UtcNow) continue;
            try
            {
                using var req = new HttpRequestMessage(HttpMethod.Get, $"https://{host}{pathAndQuery}");
                req.Headers.TryAddWithoutValidation("User-Agent", "OmniTune/0.14.5 (https://github.com/soupashh-ship-it/OmniTune-Windows)");
                using var resp = await HttpHelper.Client.SendAsync(req, ct);
                if (resp.IsSuccessStatusCode)
                    return await resp.Content.ReadAsStringAsync(ct);
            }
            catch (OperationCanceledException) { throw; }
            catch
            {
                _failedUntil[host] = DateTime.UtcNow.AddMinutes(5);
            }
        }
        return null;
    }

    public static bool IsPlayable(RadioStation s)
    {
        var c = (s.Codec ?? "").ToUpperInvariant();
        if (c == "OGG" && (s.Name.Contains("FLAC", StringComparison.OrdinalIgnoreCase) || s.StreamUrl.Contains("flac", StringComparison.OrdinalIgnoreCase)))
            return false;
        return !string.IsNullOrEmpty(s.StreamUrl);
    }

    public async Task<List<RadioStation>> SearchStationsAsync(
        string query, string? tag = null, string? countryCode = null, string order = "votes", int offset = 0, int limit = 40, CancellationToken ct = default)
    {
        var list = new List<RadioStation>();
        try
        {
            var sb = new StringBuilder($"/json/stations/search?limit={limit}&offset={offset}&order={Uri.EscapeDataString(order)}&reverse=true&hidebroken=true");
            if (!string.IsNullOrWhiteSpace(query)) sb.Append($"&name={Uri.EscapeDataString(query.Trim())}");
            if (!string.IsNullOrWhiteSpace(tag)) sb.Append($"&tag={Uri.EscapeDataString(tag.Trim())}");
            if (!string.IsNullOrWhiteSpace(countryCode)) sb.Append($"&countrycode={Uri.EscapeDataString(countryCode.Trim())}");

            var json = await RequestJsonWithFailoverAsync(sb.ToString(), ct);
            if (string.IsNullOrEmpty(json)) return list;
            using var doc = JsonDocument.Parse(json);
            foreach (var el in doc.RootElement.EnumerateArray())
            {
                var streamUrl = el.TryGetProperty("url_resolved", out var ur) ? (ur.GetString() ?? "") : "";
                if (string.IsNullOrEmpty(streamUrl)) streamUrl = el.TryGetProperty("url", out var u) ? (u.GetString() ?? "") : "";
                if (string.IsNullOrEmpty(streamUrl)) continue;

                var tagsStr = el.TryGetProperty("tags", out var tg) ? (tg.GetString() ?? "") : "";
                var st = new RadioStation
                {
                    Uuid = el.TryGetProperty("stationuuid", out var id) ? (id.GetString() ?? Guid.NewGuid().ToString("N")) : Guid.NewGuid().ToString("N"),
                    Name = el.TryGetProperty("name", out var n) ? (n.GetString() ?? "Station").Trim() : "Station",
                    StreamUrl = streamUrl,
                    Homepage = el.TryGetProperty("homepage", out var hp) ? (hp.GetString() ?? "") : "",
                    Favicon = el.TryGetProperty("favicon", out var fv) ? (fv.GetString() ?? "") : "",
                    Country = el.TryGetProperty("country", out var co) ? (co.GetString() ?? "") : "",
                    CountryCode = el.TryGetProperty("countrycode", out var cc) ? (cc.GetString() ?? "") : "",
                    State = el.TryGetProperty("state", out var ste) ? (ste.GetString() ?? "") : "",
                    Language = el.TryGetProperty("language", out var lg) ? (lg.GetString() ?? "") : "",
                    Codec = el.TryGetProperty("codec", out var cd) ? (cd.GetString() ?? "") : "",
                    Bitrate = el.TryGetProperty("bitrate", out var br) && br.ValueKind == JsonValueKind.Number ? br.GetInt32() : 0,
                    IsHls = el.TryGetProperty("hls", out var hl) && hl.ValueKind == JsonValueKind.Number && hl.GetInt32() == 1,
                    Votes = el.TryGetProperty("votes", out var vt) && vt.ValueKind == JsonValueKind.Number ? vt.GetInt32() : 0,
                    ClickCount = el.TryGetProperty("clickcount", out var ck) && ck.ValueKind == JsonValueKind.Number ? ck.GetInt32() : 0,
                    Tags = tagsStr.Split(',', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries).ToList()
                };
                if (IsPlayable(st)) list.Add(st);
            }
        }
        catch (Exception ex) { AppLogger.Warn("Radio", $"radio-browser query failed: {ex.Message}"); }
        return list;
    }

    public Task<List<RadioStation>> GetTopClickedAsync(int limit = 40, CancellationToken ct = default) =>
        SearchStationsAsync("", null, SelectedCountry, "clickcount", 0, limit, ct);

    public async Task<List<(string Code, string Name, int Count)>> GetCountriesAsync(CancellationToken ct = default)
    {
        var outList = new List<(string, string, int)>();
        var json = await RequestJsonWithFailoverAsync("/json/countries?order=stationcount&reverse=true&hidebroken=true", ct);
        if (string.IsNullOrEmpty(json)) return outList;
        try
        {
            using var doc = JsonDocument.Parse(json);
            foreach (var el in doc.RootElement.EnumerateArray())
            {
                var code = el.TryGetProperty("iso_3166_1", out var c) ? (c.GetString() ?? "") : "";
                var name = el.TryGetProperty("name", out var n) ? (n.GetString() ?? "") : "";
                int cnt = el.TryGetProperty("stationcount", out var sc) && sc.ValueKind == JsonValueKind.Number ? sc.GetInt32() : 0;
                if (code.Length == 2 && cnt > 0) outList.Add((code, name, cnt));
            }
        }
        catch { }
        return outList;
    }

    public void RecordStationPlayed(RadioStation station)
    {
        _store.Recent.RemoveAll(r => r.Uuid == station.Uuid);
        _store.Recent.Insert(0, station);
        if (_store.Recent.Count > 30) _store.Recent.RemoveRange(30, _store.Recent.Count - 30);
        SaveStore();
        HeardTitles.Clear();
        CurrentLiveTitle = "";
        OnChanged?.Invoke();

        // Radio-browser click etiquette
        if (!station.Uuid.StartsWith("custom:", StringComparison.Ordinal))
            _ = RequestJsonWithFailoverAsync($"/json/url/{Uri.EscapeDataString(station.Uuid)}", CancellationToken.None);
    }

    public RadioStation CreateCustomStation(string name, string streamUrl)
    {
        var st = new RadioStation
        {
            Uuid = "custom:" + Guid.NewGuid().ToString("N")[..10],
            Name = string.IsNullOrWhiteSpace(name) ? "Custom Radio" : name.Trim(),
            StreamUrl = streamUrl.Trim(),
            Codec = streamUrl.Contains(".m3u8", StringComparison.OrdinalIgnoreCase) ? "HLS" : "STREAM",
            IsHls = streamUrl.Contains(".m3u8", StringComparison.OrdinalIgnoreCase)
        };
        if (!IsFavorite(st.Uuid))
        {
            _store.Favorites.Insert(0, st);
            SaveStore();
            OnChanged?.Invoke();
        }
        return st;
    }

    public bool IsFavorite(string uuid) => Favorites.Any(f => f.Uuid == uuid);

    public void ToggleFavorite(RadioStation station)
    {
        var idx = Favorites.FindIndex(f => f.Uuid == station.Uuid);
        if (idx >= 0) Favorites.RemoveAt(idx);
        else Favorites.Insert(0, station);
        SaveStore();
        OnChanged?.Invoke();
    }

    public async Task<string?> ProbeIcyTitleAsync(string streamUrl, CancellationToken ct = default)
    {
        try
        {
            using var req = new HttpRequestMessage(HttpMethod.Get, streamUrl);
            req.Headers.TryAddWithoutValidation("Icy-MetaData", "1");
            req.Headers.TryAddWithoutValidation("User-Agent", "OmniTune/1.0");
            using var cts = CancellationTokenSource.CreateLinkedTokenSource(ct);
            cts.CancelAfter(TimeSpan.FromSeconds(5));
            using var resp = await HttpHelper.Client.SendAsync(req, HttpCompletionOption.ResponseHeadersRead, cts.Token);
            if (!resp.Headers.TryGetValues("icy-metaint", out var vals)) return null;
            if (!int.TryParse(vals.FirstOrDefault(), out int metaInt) || metaInt <= 0 || metaInt > 1_000_000) return null;

            await using var stream = await resp.Content.ReadAsStreamAsync(cts.Token);
            var skipBuf = new byte[Math.Min(8192, metaInt)];
            int remaining = metaInt;
            while (remaining > 0)
            {
                int r = await stream.ReadAsync(skipBuf.AsMemory(0, Math.Min(remaining, skipBuf.Length)), cts.Token);
                if (r <= 0) return null;
                remaining -= r;
            }

            int lenByte = stream.ReadByte();
            if (lenByte <= 0) return null;
            int metaLen = lenByte * 16;
            var metaBuf = new byte[metaLen];
            int pos = 0;
            while (pos < metaLen)
            {
                int r = await stream.ReadAsync(metaBuf.AsMemory(pos, metaLen - pos), cts.Token);
                if (r <= 0) break;
                pos += r;
            }
            var metaStr = Encoding.UTF8.GetString(metaBuf, 0, pos);
            var m = Regex.Match(metaStr, @"StreamTitle='(.*?)';");
            if (m.Success)
            {
                var title = m.Groups[1].Value.Trim();
                if (!string.IsNullOrEmpty(title) && title != CurrentLiveTitle)
                {
                    CurrentLiveTitle = title;
                    HeardTitles.Insert(0, (DateTimeOffset.UtcNow.ToUnixTimeSeconds(), title));
                    if (HeardTitles.Count > 12) HeardTitles.RemoveAt(HeardTitles.Count - 1);
                    OnLiveTitleChanged?.Invoke(title);
                }
                return title;
            }
        }
        catch { }
        return null;
    }
}
