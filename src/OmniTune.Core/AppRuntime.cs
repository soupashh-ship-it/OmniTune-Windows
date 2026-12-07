using System;
using System.IO;
using System.Net;
using System.Net.Http;
using System.Threading.Tasks;
using OmniTune.Core.Storage;

namespace OmniTune.Core;

public static class AppLogger
{
    private static readonly object _lock = new();
    private static readonly string _logFile = Path.Combine(
        AppPaths.LogsDir, $"omnitune-{DateTime.Now:yyyyMMdd}.log");

    public static void Info(string category, string message) => Write("INF", category, message);
    public static void Warn(string category, string message) => Write("WRN", category, message);
    public static void Error(string category, string message, Exception? ex = null)
        => Write("ERR", category, ex == null ? message : $"{message}: {ex.Message}\n{ex.StackTrace}");

    private static void Write(string level, string category, string message)
    {
        var line = $"[{DateTime.Now:HH:mm:ss.fff}] [{level}] [{category}] {message}";
        lock (_lock)
        {
            try
            {
                Directory.CreateDirectory(AppPaths.LogsDir);
                File.AppendAllText(_logFile, line + Environment.NewLine);
            }
            catch { }
        }
    }
}

public static class HttpHelper
{
    private static HttpClient? _client;
    private static HttpClient? _neutralClient;
    private static readonly object _lock = new();

    public static HttpClient Client
    {
        get
        {
            lock (_lock)
            {
                return _client ??= BuildClient(addDefaultUserAgent: true);
            }
        }
    }

    /// <summary>HttpClient without a default Chrome User-Agent so per-request User-Agent headers aren't duplicated.</summary>
    public static HttpClient NeutralClient
    {
        get
        {
            lock (_lock)
            {
                return _neutralClient ??= BuildClient(addDefaultUserAgent: false);
            }
        }
    }

    public static void RebuildClient()
    {
        lock (_lock)
        {
            _client?.Dispose();
            _client = BuildClient(addDefaultUserAgent: true);
            _neutralClient?.Dispose();
            _neutralClient = BuildClient(addDefaultUserAgent: false);
        }
    }

    private static HttpClient BuildClient(bool addDefaultUserAgent)
    {
        var s = AppSettings.Current;
        var handler = new HttpClientHandler
        {
            AutomaticDecompression = DecompressionMethods.GZip | DecompressionMethods.Deflate | DecompressionMethods.Brotli,
            AllowAutoRedirect = true
        };

        if (s.ProxyMode == "off")
        {
            handler.UseProxy = false;
        }
        else if ((s.ProxyMode == "http" || s.ProxyMode == "socks5") && !string.IsNullOrWhiteSpace(s.ProxyHost) && s.ProxyPort > 0)
        {
            var scheme = s.ProxyMode == "socks5" ? "socks5" : "http";
            var proxy = new WebProxy($"{scheme}://{s.ProxyHost}:{s.ProxyPort}", s.ProxyBypassLocal);
            if (!string.IsNullOrWhiteSpace(s.ProxyUser))
            {
                var pass = SafeStorage.ReadProtected(AppPaths.ProxySecretsFile) ?? "";
                proxy.Credentials = new NetworkCredential(s.ProxyUser, pass);
            }
            handler.Proxy = proxy;
            handler.UseProxy = true;
        }

        var client = new HttpClient(handler) { Timeout = TimeSpan.FromSeconds(30) };
        if (addDefaultUserAgent)
            client.DefaultRequestHeaders.UserAgent.ParseAdd("Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) OmniTune/1.0.0 Chrome/131.0.0.0 Safari/537.36");
        return client;
    }

    public static async Task<(bool Ok, string Message)> TestConnectionAsync()
    {
        try
        {
            using var resp = await Client.GetAsync("https://music.youtube.com/generate_204");
            return (resp.IsSuccessStatusCode, $"HTTP {(int)resp.StatusCode} {resp.ReasonPhrase}");
        }
        catch (Exception ex)
        {
            return (false, ex.Message);
        }
    }
}
