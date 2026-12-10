using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Linq;
using System.Net.Http;
using System.Text.RegularExpressions;
using System.Threading;
using System.Threading.Tasks;
using System.Web;
using Jint;
using OmniTune.Core;

namespace OmniTune.Services.YouTube;

/// <summary>
/// Fetches and caches YouTube's web iframe / base.js player script, extracts sts (signatureTimestamp),
/// parses signatureCipher ops into a fast pure-C# CipherManifest (with Jint fallback),
/// and solves YouTube n-parameter throttling challenges via sandboxed Jint.
/// </summary>
public sealed class YouTubePlayerCipher
{
    public static YouTubePlayerCipher Current { get; } = new();

    private enum OpKind { Reverse, Splice, Swap }
    private sealed record CipherOp(OpKind Kind, int Param);

    private sealed class PlayerContext
    {
        public string PlayerUrl { get; init; } = "";
        public int Sts { get; init; }
        public List<CipherOp> SigOps { get; init; } = [];
        public string SigFnName { get; init; } = "";
        public string NFuncName { get; init; } = "";
        public string ScriptText { get; init; } = "";
        public DateTime ExpiresUtc { get; init; }
    }

    private readonly SemaphoreSlim _loadLock = new(1, 1);
    private readonly ConcurrentDictionary<string, string> _nCache = new(StringComparer.Ordinal);
    private readonly object _jintLock = new();
    private Engine? _jintEngine;
    private PlayerContext? _ctx;

    private YouTubePlayerCipher() { }

    public async Task<int> GetStsAsync(CancellationToken ct = default)
    {
        var ctx = await EnsurePlayerAsync(ct);
        return ctx?.Sts ?? 0;
    }

    public async Task<string?> SolveNAsync(string nVal, CancellationToken ct = default)
    {
        if (string.IsNullOrEmpty(nVal)) return nVal;
        if (_nCache.TryGetValue(nVal, out var cached)) return cached;

        var ctx = await EnsurePlayerAsync(ct);
        if (ctx == null || string.IsNullOrEmpty(ctx.NFuncName)) return nVal;

        string solved = EvaluateJintN(ctx, nVal) ?? nVal;
        if (_nCache.Count > 512) _nCache.Clear();
        _nCache[nVal] = solved;
        return solved;
    }

    public async Task<string?> ResolveStreamUrlAsync(string? directUrl, string? signatureCipher, CancellationToken ct = default)
    {
        string targetUrl = directUrl ?? "";
        string rawSig = "";
        string sp = "sig";

        if (string.IsNullOrEmpty(targetUrl) && !string.IsNullOrEmpty(signatureCipher))
        {
            var nvc = HttpUtility.ParseQueryString(signatureCipher);
            targetUrl = nvc["url"] ?? "";
            rawSig = nvc["s"] ?? "";
            sp = string.IsNullOrEmpty(nvc["sp"]) ? "sig" : nvc["sp"]!;
        }

        if (string.IsNullOrEmpty(targetUrl)) return null;

        if (!string.IsNullOrEmpty(rawSig))
        {
            var ctx = await EnsurePlayerAsync(ct);
            if (ctx == null) return null;
            string? sig = TransformSignature(ctx, rawSig);
            if (string.IsNullOrEmpty(sig)) return null;
            char sep = targetUrl.Contains('?') ? '&' : '?';
            targetUrl = $"{targetUrl}{sep}{Uri.EscapeDataString(sp)}={Uri.EscapeDataString(sig)}";
        }

        // Solve n-param whenever present to prevent YouTube 50 KB/s throttling
        var nMatch = Regex.Match(targetUrl, @"([?&])n=([^&]+)");
        if (nMatch.Success)
        {
            string rawN = Uri.UnescapeDataString(nMatch.Groups[2].Value);
            string? solvedN = await SolveNAsync(rawN, ct);
            if (!string.IsNullOrEmpty(solvedN) && solvedN != rawN)
            {
                targetUrl = Regex.Replace(targetUrl, @"([?&])n=[^&]+", $"$1n={Uri.EscapeDataString(solvedN)}");
            }
        }

        return targetUrl;
    }

    /// <summary>Parses a base.js snippet directly for unit testing or offline cipher inspection.</summary>
    public static string? ApplyCipherManifestForTest(string js, string rawSig)
    {
        var ops = ExtractSigOps(js, out _);
        return ops.Count > 0 ? ExecuteSigOps(ops, rawSig) : null;
    }

    private async Task<PlayerContext?> EnsurePlayerAsync(CancellationToken ct)
    {
        var cur = _ctx;
        if (cur != null && cur.ExpiresUtc > DateTime.UtcNow)
            return cur;

        await _loadLock.WaitAsync(ct);
        try
        {
            if (_ctx != null && _ctx.ExpiresUtc > DateTime.UtcNow)
                return _ctx;

            var iframeJs = await HttpHelper.NeutralClient.GetStringAsync("https://www.youtube.com/iframe_api", ct);
            var verMatch = Regex.Match(iframeJs, @"https:\\/\\/www\.youtube\.com\\/s\\/player\\/([a-zA-Z0-9_-]+)\\/www-widgetapi");
            if (!verMatch.Success)
                verMatch = Regex.Match(iframeJs, @"s/player/([a-zA-Z0-9_-]+)/");
            if (!verMatch.Success) return null;

            string playerId = verMatch.Groups[1].Value;
            string playerUrl = $"https://www.youtube.com/s/player/{playerId}/player_ias.vflset/en_US/base.js";
            string js;
            try
            {
                js = await HttpHelper.NeutralClient.GetStringAsync(playerUrl, ct);
            }
            catch
            {
                playerUrl = $"https://www.youtube.com/s/player/{playerId}/base.js";
                js = await HttpHelper.NeutralClient.GetStringAsync(playerUrl, ct);
            }

            int sts = 0;
            var stsMatch = Regex.Match(js, @"(?:signatureTimestamp|sts)\s*:\s*(\d+)");
            if (stsMatch.Success) int.TryParse(stsMatch.Groups[1].Value, out sts);

            var ops = ExtractSigOps(js, out var sigFn);
            string nFn = ExtractNFuncName(js);

            _ctx = new PlayerContext
            {
                PlayerUrl = playerUrl,
                Sts = sts,
                SigOps = ops,
                SigFnName = sigFn,
                NFuncName = nFn,
                ScriptText = js,
                ExpiresUtc = DateTime.UtcNow.AddHours(6)
            };
            lock (_jintLock) _jintEngine = null;
            return _ctx;
        }
        catch (Exception ex)
        {
            AppLogger.Warn("YouTubeCipher", $"Player script load failed: {ex.Message}");
            return null;
        }
        finally
        {
            _loadLock.Release();
        }
    }

    private string? TransformSignature(PlayerContext ctx, string sig)
    {
        if (ctx.SigOps.Count > 0)
            return ExecuteSigOps(ctx.SigOps, sig);

        if (string.IsNullOrEmpty(ctx.SigFnName)) return null;
        lock (_jintLock)
        {
            try
            {
                var eng = EnsureJintEngineLocked(ctx);
                if (eng == null) return null;
                return eng.Invoke(ctx.SigFnName, sig).AsString();
            }
            catch { return null; }
        }
    }

    private string? EvaluateJintN(PlayerContext ctx, string nVal)
    {
        if (string.IsNullOrEmpty(ctx.NFuncName)) return null;
        lock (_jintLock)
        {
            try
            {
                var eng = EnsureJintEngineLocked(ctx);
                if (eng == null) return null;
                return eng.Invoke(ctx.NFuncName, nVal).AsString();
            }
            catch { return null; }
        }
    }

    private Engine? EnsureJintEngineLocked(PlayerContext ctx)
    {
        if (_jintEngine != null) return _jintEngine;
        try
        {
            // Run minimal browser shim + player base.js inside a constrained Jint sandbox
            var eng = new Engine(opts => opts
                .TimeoutInterval(TimeSpan.FromMilliseconds(900))
                .MaxStatements(250_000)
                .LimitRecursion(64));
            eng.Execute("var window = {}; var self = window; var document = {}; var navigator = { userAgent: '' };");
            // Extract top-level / IIFE code safely; many base.js files wrap window._yt_player = ...
            eng.Execute(ctx.ScriptText);
            _jintEngine = eng;
            return _jintEngine;
        }
        catch
        {
            return null;
        }
    }

    private static string ExecuteSigOps(List<CipherOp> ops, string sig)
    {
        var chars = sig.ToCharArray().ToList();
        foreach (var op in ops)
        {
            switch (op.Kind)
            {
                case OpKind.Reverse:
                    chars.Reverse();
                    break;
                case OpKind.Splice when op.Param >= 0 && op.Param < chars.Count:
                    chars.RemoveRange(0, op.Param);
                    break;
                case OpKind.Swap when chars.Count > 0:
                    int idx = op.Param % chars.Count;
                    if (idx < 0) idx += chars.Count;
                    (chars[0], chars[idx]) = (chars[idx], chars[0]);
                    break;
            }
        }
        return new string([.. chars]);
    }

    private static List<CipherOp> ExtractSigOps(string js, out string fnName)
    {
        fnName = "";
        var list = new List<CipherOp>();
        // Match: XX=function(a){a=a.split("");HO.YY(a,12);...return a.join("")};
        var fnMatch = Regex.Match(
            js,
            @"(?:^|[;\s,])([a-zA-Z0-9_$]+)\s*=\s*function\(\s*a\s*\)\s*\{\s*a\s*=\s*a\.split\(""""\);([^}]+);return\s+a\.join\(""""\)\s*\}",
            RegexOptions.Singleline);
        if (!fnMatch.Success)
        {
            fnMatch = Regex.Match(
                js,
                @"function\s+([a-zA-Z0-9_$]+)\(\s*a\s*\)\s*\{\s*a\s*=\s*a\.split\(""""\);([^}]+);return\s+a\.join\(""""\)\s*\}",
                RegexOptions.Singleline);
        }
        if (!fnMatch.Success) return list;

        fnName = fnMatch.Groups[1].Value;
        string body = fnMatch.Groups[2].Value;
        var calls = Regex.Matches(body, @"([a-zA-Z0-9_$]+)\.([a-zA-Z0-9_$]+)\(a(?:,(\d+))?\)");
        if (calls.Count == 0) return list;

        string helperObj = calls[0].Groups[1].Value;
        var helperMatch = Regex.Match(
            js,
            $@"(?:var\s+)?{Regex.Escape(helperObj)}\s*=\s*\{{(.*?)\}}\s*;",
            RegexOptions.Singleline);
        if (!helperMatch.Success) return list;

        var opMap = new Dictionary<string, OpKind>(StringComparer.Ordinal);
        foreach (Match pm in Regex.Matches(helperMatch.Groups[1].Value, @"([a-zA-Z0-9_$]+)\s*:\s*function\([^)]*\)\s*\{([^}]*)\}"))
        {
            string method = pm.Groups[1].Value;
            string mBody = pm.Groups[2].Value;
            if (mBody.Contains("reverse(", StringComparison.Ordinal)) opMap[method] = OpKind.Reverse;
            else if (mBody.Contains("splice(", StringComparison.Ordinal)) opMap[method] = OpKind.Splice;
            else if (mBody.Contains("length", StringComparison.Ordinal) || mBody.Contains("a[0]", StringComparison.Ordinal)) opMap[method] = OpKind.Swap;
        }

        foreach (Match cm in calls)
        {
            string mName = cm.Groups[2].Value;
            int arg = cm.Groups[3].Success ? int.Parse(cm.Groups[3].Value) : 0;
            if (opMap.TryGetValue(mName, out var kind))
                list.Add(new CipherOp(kind, arg));
        }
        return list;
    }

    private static string ExtractNFuncName(string js)
    {
        // Classic pattern: .get("n"))&&(b=FN(b) or b=FN[0](b)
        var m = Regex.Match(js, @"\.get\(""n""\)\)\s*&&\s*\(b=([a-zA-Z0-9_$]+)(?:\[(\d+)\])?\(b\)");
        if (m.Success)
        {
            string name = m.Groups[1].Value;
            if (m.Groups[2].Success && int.TryParse(m.Groups[2].Value, out int arrIdx))
            {
                var arrM = Regex.Match(js, $@"var\s+{Regex.Escape(name)}\s*=\s*\[([^\]]+)\]");
                if (arrM.Success)
                {
                    var items = arrM.Groups[1].Value.Split(',', StringSplitOptions.TrimEntries);
                    if (arrIdx >= 0 && arrIdx < items.Length) return items[arrIdx];
                }
            }
            return name;
        }
        // Fallback modern pattern: a.D&&(b=String.fromCharCode... or c=a.get("n"))&&(c=FN(c)
        m = Regex.Match(js, @"get\(""n""\)\)\s*&&\s*\([a-zA-Z0-9_$]=([a-zA-Z0-9_$]+)\([a-zA-Z0-9_$]\)");
        return m.Success ? m.Groups[1].Value : "";
    }
}
