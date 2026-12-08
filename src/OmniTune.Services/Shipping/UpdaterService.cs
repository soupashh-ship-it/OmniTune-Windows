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

public enum UpdatePhase { Idle, Checking, UpToDate, NoReleases, Failed, Available, Downloading }

public sealed class UpdateProgressState
{
    public UpdatePhase Phase { get; set; } = UpdatePhase.Idle;
    public ReleaseInfo? Release { get; set; }
    public string Error { get; set; } = "";
    public long DoneBytes { get; set; }
    public long TotalBytes { get; set; }
}

public static class UpdaterService
{
    public const string DefaultUpdateUrl = "https://api.github.com/repos/soupashh-ship-it/OmniTune-Windows/releases/latest";

    private static readonly object StateLock = new();
    private static readonly UpdateProgressState SharedState = new();
    private static CancellationTokenSource? _activeDownloadCts;
    private static bool _autoCheckScheduled;

    public static event Action? OnStateChanged;

    public static UpdateProgressState GetStateSnapshot()
    {
        lock (StateLock)
        {
            return new UpdateProgressState
            {
                Phase = SharedState.Phase,
                Release = SharedState.Release,
                Error = SharedState.Error,
                DoneBytes = SharedState.DoneBytes,
                TotalBytes = SharedState.TotalBytes
            };
        }
    }

    private static void SetState(Action<UpdateProgressState> mutator)
    {
        lock (StateLock) mutator(SharedState);
        OnStateChanged?.Invoke();
    }

    public static void CancelActiveDownload()
    {
        lock (StateLock)
        {
            try { _activeDownloadCts?.Cancel(); } catch { }
        }
    }

    public static void SkipAvailableVersion()
    {
        ReleaseInfo? rel;
        lock (StateLock) rel = SharedState.Release;
        if (rel == null) return;
        AppSettings.Current.SkippedVersion = rel.Version;
        AppSettings.Current.MarkDirty();
        SetState(s =>
        {
            s.Phase = UpdatePhase.Idle;
            s.Error = "";
        });
    }

    public static async Task<UpdateCheckResult?> RunCheckAsync(bool interactive)
    {
        SetState(s => { s.Phase = UpdatePhase.Checking; s.Error = ""; });
        try
        {
            var res = await CheckForUpdatesAsync();
            if (res.Status == UpdateCheckStatus.Available && res.Release != null)
            {
                var skipped = NormalizeVersion(AppSettings.Current.SkippedVersion);
                var relVer = NormalizeVersion(res.Release.Version);
                if (!interactive && !string.IsNullOrEmpty(skipped) &&
                    string.Equals(skipped, relVer, StringComparison.OrdinalIgnoreCase))
                {
                    SetState(s => { s.Phase = UpdatePhase.UpToDate; s.Release = res.Release; });
                    return new UpdateCheckResult(UpdateCheckStatus.UpToDate, res.Release);
                }

                SetState(s => { s.Phase = UpdatePhase.Available; s.Release = res.Release; });
                return res;
            }

            SetState(s =>
            {
                s.Phase = res.Status == UpdateCheckStatus.NoReleases ? UpdatePhase.NoReleases : UpdatePhase.UpToDate;
                s.Release = res.Release;
            });
            return res;
        }
        catch (Exception ex)
        {
            SetState(s => { s.Phase = UpdatePhase.Failed; s.Error = ex.Message; });
            if (interactive) throw;
            return null;
        }
    }

    public static async Task<string> StartDownloadAndRestartPrepAsync()
    {
        ReleaseInfo? rel;
        CancellationTokenSource cts;
        lock (StateLock)
        {
            if (SharedState.Phase == UpdatePhase.Downloading)
                throw new InvalidOperationException("An update download is already in progress.");
            rel = SharedState.Release ?? throw new InvalidOperationException("No release available.");
            _activeDownloadCts?.Dispose();
            _activeDownloadCts = new CancellationTokenSource();
            cts = _activeDownloadCts;
            SharedState.Phase = UpdatePhase.Downloading;
            SharedState.DoneBytes = 0;
            SharedState.TotalBytes = PickAsset(rel)?.Size ?? 0;
            SharedState.Error = "";
        }
        OnStateChanged?.Invoke();

        var prog = new Progress<(long Done, long Total)>(p =>
            SetState(s => { s.DoneBytes = p.Done; s.TotalBytes = p.Total; }));

        try
        {
            var target = await DownloadAndPrepareSwapAsync(rel, prog, cts.Token);
            AppSettings.Current.SkippedVersion = "";
            AppSettings.Current.SaveImmediate();
            return target;
        }
        catch (OperationCanceledException)
        {
            SetState(s => { s.Phase = UpdatePhase.Available; s.Error = "Update cancelled"; });
            throw;
        }
        catch (Exception ex)
        {
            SetState(s => { s.Phase = UpdatePhase.Available; s.Error = ex.Message; });
            throw;
        }
        finally
        {
            lock (StateLock)
            {
                if (ReferenceEquals(_activeDownloadCts, cts))
                    _activeDownloadCts = null;
            }
            cts.Dispose();
        }
    }

    public static void LaunchUpdatedAndShutdown(string targetExe, Action shutdownApp)
    {
        Process.Start(new ProcessStartInfo(targetExe, "--updated") { UseShellExecute = true });
        shutdownApp();
    }

    public static void ScheduleStartupAutoCheck(bool isScreenshotMode, Action<string> onAvailableToast)
    {
        if (isScreenshotMode) return;
        lock (StateLock)
        {
            if (_autoCheckScheduled) return;
            _autoCheckScheduled = true;
        }
        _ = Task.Run(async () =>
        {
            try
            {
                await Task.Delay(20_000);
                var s = AppSettings.Current;
                if (!s.UpdateCheck) return;
                long now = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
                if (s.LastUpdateCheck > 0 && now >= s.LastUpdateCheck && now - s.LastUpdateCheck < 86_400)
                    return;

                var res = await RunCheckAsync(interactive: false);
                if (res?.Status == UpdateCheckStatus.Available && res.Release != null)
                    onAvailableToast($"OmniTune v{res.Release.Version} is available (Settings → About)");
            }
            catch { }
        });
    }

    public static string CurrentVersion
    {
        get
        {
            var env = Environment.GetEnvironmentVariable("OMNITUNE_VERSION_OVERRIDE");
            if (!string.IsNullOrWhiteSpace(env)) return NormalizeVersion(env);
            var v = Assembly.GetEntryAssembly()?.GetName().Version;
            return v != null ? $"{v.Major}.{v.Minor}.{v.Build}" : "0.1.0";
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

    public static void VerifyExe(string exePath, string expectedVersion)
    {
        Span<byte> buf = stackalloc byte[4096];
        int n;
        using (var fs = File.OpenRead(exePath))
            n = fs.Read(buf);

        bool peOk = n >= 64 && buf[0] == (byte)'M' && buf[1] == (byte)'Z';
        if (peOk)
        {
            int lfanew = BitConverter.ToInt32(buf.Slice(60, 4));
            peOk = lfanew > 0 && lfanew + 264 <= n &&
                   BitConverter.ToUInt32(buf.Slice(lfanew, 4)) == 0x00004550u && // "PE\0\0"
                   BitConverter.ToUInt16(buf.Slice(lfanew + 4, 2)) == 0x8664 && // IMAGE_FILE_MACHINE_AMD64
                   (BitConverter.ToUInt16(buf.Slice(lfanew + 22, 2)) & 0x0002) != 0 && // EXECUTABLE_IMAGE
                   (BitConverter.ToUInt16(buf.Slice(lfanew + 22, 2)) & 0x2000) == 0 && // not DLL
                   BitConverter.ToUInt16(buf.Slice(lfanew + 24, 2)) == 0x020B && // PE32+
                   BitConverter.ToUInt16(buf.Slice(lfanew + 24 + 68, 2)) == 2; // IMAGE_SUBSYSTEM_WINDOWS_GUI
        }
        if (!peOk)
            throw new InvalidOperationException("Downloaded binary is not a 64-bit Windows GUI executable.");

        var vi = FileVersionInfo.GetVersionInfo(exePath);
        if (string.IsNullOrWhiteSpace(vi.ProductName) ||
            !vi.ProductName.Contains("OmniTune", StringComparison.OrdinalIgnoreCase))
        {
            throw new InvalidOperationException($"Unexpected update binary ProductName: {vi.ProductName}");
        }

        var rawVer = !string.IsNullOrWhiteSpace(vi.ProductVersion) ? vi.ProductVersion : vi.FileVersion ?? "";
        var actualVer = NormalizeVersion(rawVer);
        var expVer = NormalizeVersion(expectedVersion);
        if (string.IsNullOrEmpty(actualVer) || !string.Equals(actualVer, expVer, StringComparison.OrdinalIgnoreCase))
            throw new InvalidOperationException($"Update binary version mismatch: got {actualVer}, expected {expVer}.");
    }

    private static void MoveFileWithRetry(string src, string dst)
    {
        for (int attempt = 0; ; attempt++)
        {
            try
            {
                File.Move(src, dst, overwrite: false);
                return;
            }
            catch (IOException) when (attempt < 9) { Thread.Sleep(150); }
            catch (UnauthorizedAccessException) when (attempt < 9) { Thread.Sleep(150); }
        }
    }

    private static void MoveDirWithRetry(string src, string dst)
    {
        for (int attempt = 0; ; attempt++)
        {
            try
            {
                Directory.Move(src, dst);
                return;
            }
            catch (IOException) when (attempt < 9) { Thread.Sleep(150); }
            catch (UnauthorizedAccessException) when (attempt < 9) { Thread.Sleep(150); }
        }
    }

    public static async Task<string> DownloadAndPrepareSwapAsync(
        ReleaseInfo release,
        IProgress<(long Done, long Total)>? progress,
        CancellationToken ct,
        string? targetExeOverride = null)
    {
        var asset = PickAsset(release) ?? throw new InvalidOperationException("No Windows x64 asset found in release.");
        var targetExe = targetExeOverride ?? Environment.ProcessPath ?? throw new InvalidOperationException("Cannot locate running executable.");
        var dir = Path.GetDirectoryName(targetExe)!;
        long stamp = Environment.TickCount64;
        var tempDl = Path.Combine(dir, $"OmniTune.update-{Environment.ProcessId}-{stamp}{Path.GetExtension(asset.Name)}");
        var tempExe = Path.Combine(dir, $"OmniTune.new-{Environment.ProcessId}-{stamp}.exe");
        var oldExe = Path.Combine(dir, "OmniTune.old.exe");
        for (int i = 1; File.Exists(oldExe) && i < 1000; i++)
            oldExe = Path.Combine(dir, $"OmniTune.old-{i}.exe");

        var assetsDir = Path.Combine(dir, "assets");
        var tempAssets = Path.Combine(dir, $"assets.new-{Environment.ProcessId}-{stamp}");
        var oldAssets = Path.Combine(dir, "assets.old");
        for (int i = 1; Directory.Exists(oldAssets) && i < 1000; i++)
            oldAssets = Path.Combine(dir, $"assets.old-{i}");
        var tempDocs = Path.Combine(dir, $"docs.new-{Environment.ProcessId}-{stamp}");

        RecordLeftover(tempDl);
        RecordLeftover(tempExe);
        RecordLeftover(oldExe);
        RecordLeftover(tempAssets);
        RecordLeftover(oldAssets);
        RecordLeftover(tempDocs);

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

            bool hasUpdatedAssets = false;
            var docNames = new HashSet<string>(StringComparer.OrdinalIgnoreCase)
            {
                "LICENSE.txt", "LICENSE.md", "LICENSE", "THIRD_PARTY_NOTICES.md", "OFL.txt", "README.txt", "README.md"
            };

            if (tempDl.EndsWith(".zip", StringComparison.OrdinalIgnoreCase))
            {
                using var arc = ZipFile.OpenRead(tempDl);
                var exeEntry = arc.Entries
                    .Where(e => e.Name.Equals("OmniTune.exe", StringComparison.OrdinalIgnoreCase))
                    .OrderBy(e => e.FullName.Count(ch => ch == '/' || ch == '\\'))
                    .FirstOrDefault()
                    ?? throw new InvalidOperationException("OmniTune.exe missing inside update zip.");
                exeEntry.ExtractToFile(tempExe, overwrite: true);

                var exePrefix = "";
                var slashIdx = exeEntry.FullName.LastIndexOfAny(['/', '\\']);
                if (slashIdx >= 0) exePrefix = exeEntry.FullName[..(slashIdx + 1)];

                var assetsStageRoot = Path.GetFullPath(tempAssets) + Path.DirectorySeparatorChar;
                var docsStageRoot = Path.GetFullPath(tempDocs) + Path.DirectorySeparatorChar;

                foreach (var entry in arc.Entries)
                {
                    if (string.IsNullOrEmpty(entry.Name)) continue; // directory entry
                    var norm = entry.FullName.Replace('\\', '/');
                    if (!string.IsNullOrEmpty(exePrefix) &&
                        norm.StartsWith(exePrefix.Replace('\\', '/'), StringComparison.OrdinalIgnoreCase))
                    {
                        norm = norm[exePrefix.Length..];
                    }
                    else if (!string.IsNullOrEmpty(exePrefix))
                    {
                        continue;
                    }

                    if (norm.StartsWith("assets/", StringComparison.OrdinalIgnoreCase))
                    {
                        var rel = norm["assets/".Length..].Replace('/', Path.DirectorySeparatorChar);
                        var dest = Path.GetFullPath(Path.Combine(tempAssets, rel));
                        if (!dest.StartsWith(assetsStageRoot, StringComparison.OrdinalIgnoreCase))
                            throw new InvalidOperationException("Blocked unsafe path in update archive.");
                        Directory.CreateDirectory(Path.GetDirectoryName(dest)!);
                        entry.ExtractToFile(dest, overwrite: true);
                        hasUpdatedAssets = true;
                    }
                    else if (docNames.Contains(norm))
                    {
                        var dest = Path.GetFullPath(Path.Combine(tempDocs, norm));
                        if (!dest.StartsWith(docsStageRoot, StringComparison.OrdinalIgnoreCase)) continue;
                        Directory.CreateDirectory(tempDocs);
                        entry.ExtractToFile(dest, overwrite: true);
                    }
                }
            }
            else
            {
                File.Move(tempDl, tempExe, overwrite: true);
            }

            // Verify PE64 GUI signature, ProductName, and ProductVersion BEFORE touching live files
            VerifyExe(tempExe, release.Version);

            MoveFileWithRetry(targetExe, oldExe);
            try
            {
                MoveFileWithRetry(tempExe, targetExe);
            }
            catch
            {
                if (!File.Exists(targetExe) && File.Exists(oldExe))
                    MoveFileWithRetry(oldExe, targetExe);
                throw;
            }

            if (hasUpdatedAssets && Directory.Exists(tempAssets))
            {
                bool movedOld = false;
                try
                {
                    if (Directory.Exists(assetsDir))
                    {
                        MoveDirWithRetry(assetsDir, oldAssets);
                        movedOld = true;
                    }
                    MoveDirWithRetry(tempAssets, assetsDir);
                }
                catch
                {
                    if (movedOld && !Directory.Exists(assetsDir) && Directory.Exists(oldAssets))
                    {
                        try { MoveDirWithRetry(oldAssets, assetsDir); } catch { }
                    }
                    throw;
                }
            }

            if (Directory.Exists(tempDocs))
            {
                foreach (var docFile in Directory.GetFiles(tempDocs))
                {
                    try { File.Copy(docFile, Path.Combine(dir, Path.GetFileName(docFile)), overwrite: true); } catch { }
                }
            }

            return targetExe;
        }
        finally
        {
            try { if (File.Exists(tempDl)) File.Delete(tempDl); } catch { }
            try { if (File.Exists(tempExe)) File.Delete(tempExe); } catch { }
            try { if (Directory.Exists(tempAssets)) Directory.Delete(tempAssets, recursive: true); } catch { }
            try { if (Directory.Exists(tempDocs)) Directory.Delete(tempDocs, recursive: true); } catch { }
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
                bool isAllowed =
                    leaf.StartsWith("OmniTune.old", StringComparison.OrdinalIgnoreCase) ||
                    leaf.StartsWith("OmniTune.new-", StringComparison.OrdinalIgnoreCase) ||
                    leaf.StartsWith("OmniTune.update-", StringComparison.OrdinalIgnoreCase) ||
                    leaf.StartsWith("assets.old", StringComparison.OrdinalIgnoreCase) ||
                    leaf.StartsWith("assets.new-", StringComparison.OrdinalIgnoreCase) ||
                    leaf.StartsWith("docs.new-", StringComparison.OrdinalIgnoreCase);
                if (!isAllowed) continue;

                try
                {
                    if (File.Exists(p)) { File.Delete(p); deleted = true; }
                    else if (Directory.Exists(p)) { Directory.Delete(p, recursive: true); deleted = true; }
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
