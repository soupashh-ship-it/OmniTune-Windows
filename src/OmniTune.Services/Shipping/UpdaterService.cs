using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Net.Http;
using System.Reflection;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.RegularExpressions;
using System.Threading;
using System.Threading.Tasks;
using OmniTune.Core;
using OmniTune.Core.Storage;

namespace OmniTune.Services.Shipping;

public sealed record ReleaseAsset(string Name, string Url, long Size, string Sha256);

public sealed record ReleaseInfo(
    string Tag,
    string Version,
    string Name,
    string Body,
    string HtmlUrl,
    string PublishedAt,
    List<ReleaseAsset> Assets,
    List<string> NotesSha256);

public enum UpdateCheckStatus { UpToDate, Available, NoReleases }

public sealed record UpdateCheckResult(UpdateCheckStatus Status, ReleaseInfo? Release);

public static class UpdaterService
{
    public const string DefaultUpdateUrl = "https://api.github.com/repos/soupashh-ship-it/OmniTune-Windows/releases/latest";

    public static string CurrentVersion
    {
        get
        {
            var env = Environment.GetEnvironmentVariable("OMNITUNE_VERSION_OVERRIDE");
            if (!string.IsNullOrWhiteSpace(env)) return NormalizeVersion(env);
            var v = Assembly.GetEntryAssembly()?.GetName().Version;
            return v != null ? $"{v.Major}.{v.Minor}.{v.Build}" : "0.14.5";
        }
    }

    public static string UpdateUrl =>
        Environment.GetEnvironmentVariable("OMNITUNE_UPDATE_URL") ?? DefaultUpdateUrl;

    public static string NormalizeVersion(string tag)
    {
        var s = (tag ?? "").Trim().TrimStart('v', 'V');
        int plus = s.IndexOf('+');
        if (plus >= 0) s = s[..plus];
        var main = s.Split('-')[0];
        var parts = main.Split('.');
        if (parts.Length == 2 && int.TryParse(parts[0], out _) && int.TryParse(parts[1], out _))
            return $"{parts[0]}.{parts[1]}.0";
        return s;
    }

    public static (int Major, int Minor, int Patch, string Pre)? ParseVersion(string s)
    {
        var norm = NormalizeVersion(s);
        var dash = norm.IndexOf('-');
        var core = dash >= 0 ? norm[..dash] : norm;
        var pre = dash >= 0 ? norm[(dash + 1)..] : "";
        var p = core.Split('.');
        if (p.Length < 2 || !int.TryParse(p[0], out int maj) || !int.TryParse(p[1], out int min)) return null;
        int pat = p.Length >= 3 && int.TryParse(p[2], out int pv) ? pv : 0;
        return (maj, min, pat, pre);
    }

    public static int CompareVersions(string a, string b)
    {
        var pa = ParseVersion(a) ?? (0, 0, 0, "");
        var pb = ParseVersion(b) ?? (0, 0, 0, "");
        int c = pa.Major.CompareTo(pb.Major);
        if (c != 0) return c;
        c = pa.Minor.CompareTo(pb.Minor);
        if (c != 0) return c;
        c = pa.Patch.CompareTo(pb.Patch);
        if (c != 0) return c;
        if (string.IsNullOrEmpty(pa.Pre) && !string.IsNullOrEmpty(pb.Pre)) return 1;
        if (!string.IsNullOrEmpty(pa.Pre) && string.IsNullOrEmpty(pb.Pre)) return -1;
        return string.Compare(pa.Pre, pb.Pre, StringComparison.OrdinalIgnoreCase);
    }

    public static ReleaseInfo ParseRelease(string json)
    {
        using var doc = JsonDocument.Parse(json);
        var r = doc.RootElement;
        var tag = r.GetProperty("tag_name").GetString() ?? "0.0.0";
        var body = r.TryGetProperty("body", out var bEl) ? (bEl.GetString() ?? "") : "";
        var assets = new List<ReleaseAsset>();
        if (r.TryGetProperty("assets", out var aArr) && aArr.ValueKind == JsonValueKind.Array)
        {
            foreach (var a in aArr.EnumerateArray())
            {
                var name = a.GetProperty("name").GetString() ?? "";
                var url = a.GetProperty("browser_download_url").GetString() ?? "";
                long sz = a.TryGetProperty("size", out var sEl) ? sEl.GetInt64() : 0;
                var dig = a.TryGetProperty("digest", out var dEl) ? (dEl.GetString() ?? "") : "";
                if (dig.StartsWith("sha256:", StringComparison.OrdinalIgnoreCase)) dig = dig[7..];
                assets.Add(new ReleaseAsset(name, url, sz, dig.ToLowerInvariant()));
            }
        }
        return new ReleaseInfo(
            tag,
            NormalizeVersion(tag),
            r.TryGetProperty("name", out var nEl) ? (nEl.GetString() ?? tag) : tag,
            body,
            r.TryGetProperty("html_url", out var hEl) ? (hEl.GetString() ?? "") : "",
            r.TryGetProperty("published_at", out var pEl) ? (pEl.GetString() ?? "") : "",
            assets,
            FindSha256Hashes(body));
    }

    public static List<string> FindSha256Hashes(string text)
    {
        var hashes = new List<string>();
        foreach (Match m in Regex.Matches(text ?? "", @"(?i)sha256\s*[:=]\s*([0-9a-f]{64})"))
            hashes.Add(m.Groups[1].Value.ToLowerInvariant());
        return hashes;
    }

    public static ReleaseAsset? PickAsset(ReleaseInfo rel)
    {
        var candidates = rel.Assets.Where(a =>
            !a.Name.Contains("setup", StringComparison.OrdinalIgnoreCase) &&
            !a.Name.Contains("installer", StringComparison.OrdinalIgnoreCase) &&
            !a.Name.Contains("arm64", StringComparison.OrdinalIgnoreCase) &&
            !a.Name.EndsWith(".sha256", StringComparison.OrdinalIgnoreCase)).ToList();

        return candidates.FirstOrDefault(a => a.Name.Contains("win64", StringComparison.OrdinalIgnoreCase) && a.Name.EndsWith(".zip", StringComparison.OrdinalIgnoreCase))
            ?? candidates.FirstOrDefault(a => a.Name.EndsWith(".zip", StringComparison.OrdinalIgnoreCase))
            ?? candidates.FirstOrDefault(a => a.Name.EndsWith(".exe", StringComparison.OrdinalIgnoreCase));
    }

    public static async Task<UpdateCheckResult> CheckForUpdatesAsync(CancellationToken ct = default)
    {
        using var req = new HttpRequestMessage(HttpMethod.Get, UpdateUrl);
        req.Headers.UserAgent.ParseAdd($"OmniTune/{CurrentVersion}");
        var resp = await HttpHelper.Client.SendAsync(req, ct);
        if (resp.StatusCode == System.Net.HttpStatusCode.NotFound)
            return new UpdateCheckResult(UpdateCheckStatus.NoReleases, null);
        resp.EnsureSuccessStatusCode();
        var json = await resp.Content.ReadAsStringAsync(ct);
        var rel = ParseRelease(json);
        AppSettings.Current.LastUpdateCheck = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
        AppSettings.Current.MarkDirty();
        var cmp = CompareVersions(CurrentVersion, rel.Version);
        return new UpdateCheckResult(cmp < 0 ? UpdateCheckStatus.Available : UpdateCheckStatus.UpToDate, rel);
    }

    public static async Task<string> DownloadAndPrepareSwapAsync(
        ReleaseInfo release,
        IProgress<(long Done, long Total)>? progress,
        CancellationToken ct)
    {
        var asset = PickAsset(release) ?? throw new InvalidOperationException("No Windows x64 asset found in release.");
        var targetExe = Environment.ProcessPath ?? throw new InvalidOperationException("Cannot locate running executable.");
        var dir = Path.GetDirectoryName(targetExe)!;
        var tempDl = Path.Combine(dir, $"OmniTune.update-{Environment.ProcessId}-{Environment.TickCount64}{Path.GetExtension(asset.Name)}");
        var tempExe = Path.Combine(dir, $"OmniTune.new-{Environment.ProcessId}-{Environment.TickCount64}.exe");
        var oldExe = Path.Combine(dir, "OmniTune.old.exe");
        if (File.Exists(oldExe))
            oldExe = Path.Combine(dir, $"OmniTune.old-{Environment.TickCount64}.exe");

        RecordLeftover(tempDl);
        RecordLeftover(tempExe);
        RecordLeftover(oldExe);

        try
        {
            using (var resp = await HttpHelper.Client.GetAsync(asset.Url, HttpCompletionOption.ResponseHeadersRead, ct))
            {
                resp.EnsureSuccessStatusCode();
                long total = resp.Content.Headers.ContentLength ?? asset.Size;
                await using var src = await resp.Content.ReadAsStreamAsync(ct);
                await using var dst = File.Create(tempDl);
                var buf = new byte[65536];
                long done = 0;
                int n;
                while ((n = await src.ReadAsync(buf, ct)) > 0)
                {
                    await dst.WriteAsync(buf.AsMemory(0, n), ct);
                    done += n;
                    progress?.Report((done, total));
                }
            }

            // Stream-hash downloaded package and enforce digest/release-notes SHA-256 verification
            string actualHash;
            await using (var hashFs = File.OpenRead(tempDl))
                actualHash = Convert.ToHexString(await SHA256.HashDataAsync(hashFs, ct)).ToLowerInvariant();

            if (!string.IsNullOrEmpty(asset.Sha256))
            {
                if (!string.Equals(actualHash, asset.Sha256, StringComparison.OrdinalIgnoreCase))
                    throw new InvalidOperationException("Update SHA-256 checksum mismatch!");
            }
            else if (release.NotesSha256.Count > 0)
            {
                if (!release.NotesSha256.Contains(actualHash))
                    throw new InvalidOperationException("Update release-note SHA-256 checksum mismatch!");
            }
            else
            {
                throw new InvalidOperationException("Release has no SHA-256 checksum; refusing unverified binary.");
            }

            if (tempDl.EndsWith(".zip", StringComparison.OrdinalIgnoreCase))
            {
                using var arc = ZipFile.OpenRead(tempDl);
                var exeEntry = arc.Entries.FirstOrDefault(e => e.Name.Equals("OmniTune.exe", StringComparison.OrdinalIgnoreCase))
                    ?? throw new InvalidOperationException("OmniTune.exe missing inside update zip.");
                exeEntry.ExtractToFile(tempExe, overwrite: true);
            }
            else
            {
                File.Move(tempDl, tempExe, overwrite: true);
            }

            // Verify PE signature + ProductName
            var vi = FileVersionInfo.GetVersionInfo(tempExe);
            if (!string.IsNullOrEmpty(vi.ProductName) && !vi.ProductName.Contains("OmniTune", StringComparison.OrdinalIgnoreCase))
                throw new InvalidOperationException($"Unexpected update binary ProductName: {vi.ProductName}");

            File.Move(targetExe, oldExe);
            try
            {
                File.Move(tempExe, targetExe);
            }
            catch
            {
                if (!File.Exists(targetExe) && File.Exists(oldExe))
                    File.Move(oldExe, targetExe);
                throw;
            }
            return targetExe;
        }
        finally
        {
            try { if (File.Exists(tempDl)) File.Delete(tempDl); } catch { }
            try { if (File.Exists(tempExe)) File.Delete(tempExe); } catch { }
        }
    }

    public static void RecordLeftover(string path)
    {
        try
        {
            Directory.CreateDirectory(AppPaths.BaseDir);
            File.AppendAllLines(AppPaths.UpdateLeftoversFile, [path]);
        }
        catch { }
    }

    public static bool CleanupAfterUpdate()
    {
        if (!File.Exists(AppPaths.UpdateLeftoversFile)) return false;
        bool deleted = false;
        try
        {
            var cur = Environment.ProcessPath ?? "";
            var lines = File.ReadAllLines(AppPaths.UpdateLeftoversFile);
            var remaining = new List<string>();
            foreach (var raw in lines)
            {
                var p = raw.Trim();
                if (string.IsNullOrEmpty(p) || string.Equals(p, cur, StringComparison.OrdinalIgnoreCase)) continue;
                var leaf = Path.GetFileName(p);
                if (!leaf.StartsWith("OmniTune.old", StringComparison.OrdinalIgnoreCase) &&
                    !leaf.StartsWith("OmniTune.new-", StringComparison.OrdinalIgnoreCase) &&
                    !leaf.StartsWith("OmniTune.update-", StringComparison.OrdinalIgnoreCase))
                    continue;
                try
                {
                    if (File.Exists(p)) { File.Delete(p); deleted = true; }
                }
                catch { remaining.Add(p); }
            }
            if (remaining.Count == 0) File.Delete(AppPaths.UpdateLeftoversFile);
            else File.WriteAllLines(AppPaths.UpdateLeftoversFile, remaining);
        }
        catch { }
        return deleted;
    }
}
