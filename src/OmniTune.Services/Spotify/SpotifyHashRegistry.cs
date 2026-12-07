using System;
using System.Collections.Generic;
using System.Linq;
using System.Net.Http;
using System.Text.Json;
using System.Text.RegularExpressions;
using System.Threading;
using System.Threading.Tasks;
using OmniTune.Core;
using OmniTune.Core.Storage;

namespace OmniTune.Services.Spotify;

public sealed class SpotifyHashRegistry
{
    private const string WebPlayerUrl = "https://open.spotify.com/";
    private const string CdnHost = "https://open.spotifycdn.com";
    private const string CommunityRegistryUrl = "https://raw.githubusercontent.com/Jigen-Ohtsusuki/spotify-gql-registry/main/hashes.json";

    public const string UserAgent =
        "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36";

    private static readonly Dictionary<string, string> Builtins = new(StringComparer.Ordinal)
    {
        ["profileAttributes"] = "08ffb4730af3746e04a8301396f20875dbbce10c75243803091a9274eacc8ac0",
        ["libraryV3"] = "390c78e5b951029bad359785e69b07b536a509c581cbcd0aded5e5067f187455",
        ["fetchPlaylist"] = "243c0ba2736f16da721e3a227004bbcdb8df6c846f198bd478172e00aa1faf42",
        ["fetchLibraryTracks"] = "087278b20b743578a6262c2b0b4bcd20d879c503cc359a2285baf083ef944240",
        ["getAlbum"] = "6a74b456cd1735c9193d9e8ec8cc5184cad7ce13572210315229db3975964361",
        ["queryArtistDiscographyAlbums"] = "5e07d323febb57b4a56a42abbf781490e58764aa45feb6e3dc0591564fc56599",
        ["queryArtistDiscographySingles"] = "5e07d323febb57b4a56a42abbf781490e58764aa45feb6e3dc0591564fc56599",
        ["queryArtistDiscographyCompilations"] = "5e07d323febb57b4a56a42abbf781490e58764aa45feb6e3dc0591564fc56599",
        ["queryArtistAppearsOn"] = "9a4bb7a20d6720fe52d7b47bc001cfa91940ddf5e7113761460b4a288d18a4c1",
        ["queryArtistOverview"] = "7f86ff63e38c24973a2842b672abe44c910c1973978dc8a4a0cb648edef34527",
        ["searchDesktop"] = "d9f785900f0710b31c07818d617f4f7600c1e21217e80f5b043d1e78d74e6026",
        ["home"] = "76243c78b0e20ecdbe41b794dec8cbe73f75e585b0a7201b8d2e84578412847a",
        ["areEntitiesInLibrary"] = "134337999233cc6fdd6b1e6dbf94841409f04a946c5c7b744b09ba0dfe5a85ed",
        ["addToLibrary"] = "1ad0d40b3c09660d818b9e770eb1e84745dfbe941df159a64f8772b6fa2bfc3a",
        ["removeFromLibrary"] = "1ad0d40b3c09660d818b9e770eb1e84745dfbe941df159a64f8772b6fa2bfc3a",
        ["addToPlaylist"] = "47b2a1234b17748d332dd0431534f22450e9ecbb3d5ddcdacbd83368636a0990",
        ["removeFromPlaylist"] = "47b2a1234b17748d332dd0431534f22450e9ecbb3d5ddcdacbd83368636a0990",
        ["moveItemsInPlaylist"] = "47b2a1234b17748d332dd0431534f22450e9ecbb3d5ddcdacbd83368636a0990",
        ["queryWhatsNewFeed"] = "d889c8c936ab192af8ced595427f5ba2acdf63478fdc0a181c8d477f8322630e",
        ["queryTrackCreditsGroupedModal"] = "5c109593bca8ea4cb28104e178820ff035418fb4694d34d10c89cc755fe64694",
        ["searchTracks"] = "b02683192a98dde7966b5e6655a79eeb62713eab703eda9902c932818dd52751",
        ["searchAlbums"] = "202cb3305e31e5a0767ba7925f28bd728cf8f8b0217e6da43909056071cd70e9",
        ["searchArtists"] = "7bf95d754fdbe32c8b161fbbe54d1ae50974900df4dce4c8f1afcbcad153224d",
        ["searchPlaylists"] = "d520014e748f9ea44f7707d8df1819867ac1205e8b7f3e28f22fe5fc858921b1",
        ["searchPodcasts"] = "0195d9f61b43606d490bca64c3456e3593528cea6cc05c7e822c7c42beed0f4e",
        ["searchUsers"] = "8f358dd82e62f61dd4ceaa9f8cd0889e644c9b707f1b724fbfb356a757cb7e5a",
        ["queryShowMetadataV2"] = "b475447846f37cc426add800b995a7859c169c53c72b62de6338c0c40a5dacea",
        ["ArtistConcerts"] = "ef53c43b865496b9890b7167eab1dc614a8949ef9451b3c41184ea888de8bd2b",
        ["concert"] = "c871eb145f1d4a00b660d54a8bb6e9b8fe866825fdb46bc127fca95580716fd1",
    };

    private static readonly Lazy<SpotifyHashRegistry> _instance = new(() => new SpotifyHashRegistry());
    public static SpotifyHashRegistry Instance => _instance.Value;

    private readonly object _lock = new();
    private readonly Dictionary<string, string> _hashes = new(Builtins, StringComparer.Ordinal);
    private readonly SemaphoreSlim _healLock = new(1, 1);
    private DateTime _lastHealUtc = DateTime.MinValue;

    private SpotifyHashRegistry()
    {
        var saved = SafeStorage.ReadJson<Dictionary<string, string>>(AppPaths.SpotifyHashesFile);
        foreach (var kv in saved)
            if (IsHex64(kv.Value)) _hashes[kv.Key] = kv.Value;
    }

    public string GetHash(string operationName)
    {
        lock (_lock) return _hashes.TryGetValue(operationName, out var h) ? h : "";
    }

    public IReadOnlyDictionary<string, string> Snapshot()
    {
        lock (_lock) return new Dictionary<string, string>(_hashes, StringComparer.Ordinal);
    }

    public async Task<string> HealAsync(string operationName, string rejectedHash, CancellationToken ct)
    {
        await _healLock.WaitAsync(ct);
        try
        {
            var current = GetHash(operationName);
            if (!string.IsNullOrEmpty(current) && current != rejectedHash)
                return current;

            if ((DateTime.UtcNow - _lastHealUtc).TotalSeconds < 60 && !string.IsNullOrEmpty(current))
                return current;
            _lastHealUtc = DateTime.UtcNow;

            int learned = 0;
            try
            {
                var html = await FetchTextAsync(WebPlayerUrl, ct);
                var bundles = Regex.Matches(html, @"(https://open\.spotifycdn\.com)?/cdn/build/web-player/web-player\.[A-Za-z0-9_.\-]+\.js")
                    .Select(m => m.Value.StartsWith("http", StringComparison.Ordinal) ? m.Value : CdnHost + m.Value)
                    .Distinct()
                    .Take(3)
                    .ToList();

                foreach (var bUrl in bundles)
                {
                    var js = await FetchTextAsync(bUrl, ct);
                    learned += ExtractIntoRegistry(js);

                    if (GetHash(operationName) == rejectedHash || string.IsNullOrEmpty(GetHash(operationName)))
                    {
                        var chunks = Regex.Matches(js, @"""([^""]*xpui-[^""]+\.js)""")
                            .Select(m => m.Groups[1].Value)
                            .Where(s => !s.Contains(' '))
                            .Distinct()
                            .Take(20)
                            .ToList();
                        foreach (var chunk in chunks)
                        {
                            var full = chunk.StartsWith("http", StringComparison.Ordinal)
                                ? (chunk.StartsWith(CdnHost, StringComparison.Ordinal) ? chunk : null)
                                : $"{CdnHost}/cdn/build/web-player/{chunk.TrimStart('/')}";
                            if (full == null) continue;
                            try
                            {
                                var cjs = await FetchTextAsync(full, ct);
                                learned += ExtractIntoRegistry(cjs);
                                if (GetHash(operationName) != rejectedHash && !string.IsNullOrEmpty(GetHash(operationName)))
                                    break;
                            }
                            catch { }
                        }
                    }
                }
            }
            catch { }

            if (GetHash(operationName) == rejectedHash || string.IsNullOrEmpty(GetHash(operationName)))
            {
                try
                {
                    var regJson = await FetchTextAsync(CommunityRegistryUrl, ct);
                    using var doc = JsonDocument.Parse(regJson);
                    if (doc.RootElement.TryGetProperty("operations", out var ops))
                    {
                        lock (_lock)
                        {
                            foreach (var op in ops.EnumerateObject())
                            {
                                if (op.Value.TryGetProperty("hash", out var hp))
                                {
                                    var h = hp.GetString() ?? "";
                                    if (IsHex64(h)) { _hashes[op.Name] = h; learned++; }
                                }
                            }
                        }
                    }
                }
                catch { }
            }

            if (learned > 0)
            {
                Dictionary<string, string> snap;
                lock (_lock) snap = new Dictionary<string, string>(_hashes, StringComparer.Ordinal);
                SafeStorage.WriteJson(AppPaths.SpotifyHashesFile, snap);
                AppLogger.Info("SpotifyHash", $"Healed {learned} Pathfinder hashes");
            }
            return GetHash(operationName);
        }
        finally { _healLock.Release(); }
    }

    private int ExtractIntoRegistry(string js)
    {
        int count = 0;
        var rx = new Regex(@"""([A-Za-z0-9_]+)"",""(?:query|mutation)"",""([0-9a-f]{64})""", RegexOptions.Compiled);
        lock (_lock)
        {
            foreach (Match m in rx.Matches(js))
            {
                var op = m.Groups[1].Value;
                var hash = m.Groups[2].Value;
                if (!_hashes.TryGetValue(op, out var existing) || existing != hash)
                {
                    _hashes[op] = hash;
                    count++;
                }
            }
        }
        return count;
    }

    private static async Task<string> FetchTextAsync(string url, CancellationToken ct)
    {
        using var req = new HttpRequestMessage(HttpMethod.Get, url);
        req.Headers.TryAddWithoutValidation("User-Agent", UserAgent);
        using var resp = await HttpHelper.NeutralClient.SendAsync(req, ct);
        resp.EnsureSuccessStatusCode();
        return await resp.Content.ReadAsStringAsync(ct);
    }

    private static bool IsHex64(string? s) =>
        s is { Length: 64 } && s.All(c => c is (>= '0' and <= '9') or (>= 'a' and <= 'f'));
}
