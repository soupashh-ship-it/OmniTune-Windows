using System;
using System.IO;
using System.Linq;
using System.Windows;
using Microsoft.Web.WebView2.Core;
using OmniTune.Core;
using OmniTune.Core.Storage;

namespace OmniTune.App.Views;

public partial class SpotifyLoginWindow : Window
{
    public string? CapturedSpDc { get; private set; }
    private readonly string _webViewProfileDir;

    public SpotifyLoginWindow()
    {
        InitializeComponent();
        _webViewProfileDir = Path.Combine(AppPaths.AccountsDir, $"wv_{Guid.NewGuid():N}");
        Loaded += async (_, _) =>
        {
            try
            {
                Directory.CreateDirectory(_webViewProfileDir);
                var env = await CoreWebView2Environment.CreateAsync(userDataFolder: _webViewProfileDir);
                await WebView.EnsureCoreWebView2Async(env);
                WebView.CoreWebView2.NavigationCompleted += async (_, _) => await CheckCookiesAsync();
                WebView.Source = new Uri("https://accounts.spotify.com/en/login?continue=https%3A%2F%2Fopen.spotify.com%2F");
            }
            catch (Exception ex)
            {
                AppLogger.Error("SpotifyLogin", "WebView2 init failed", ex);
                MessageBox.Show($"WebView2 Runtime is required for Spotify sign-in.\n{ex.Message}", "OmniTune");
                Close();
            }
        };
        Closed += (_, _) =>
        {
            try { WebView.Dispose(); } catch { }
            try { if (Directory.Exists(_webViewProfileDir)) Directory.Delete(_webViewProfileDir, true); } catch { }
        };
    }

    private async System.Threading.Tasks.Task CheckCookiesAsync()
    {
        try
        {
            var cookies = await WebView.CoreWebView2.CookieManager.GetCookiesAsync("https://open.spotify.com");
            var spDc = cookies.FirstOrDefault(c => c.Name == "sp_dc");
            if (spDc != null && !string.IsNullOrEmpty(spDc.Value))
            {
                CapturedSpDc = spDc.Value;
                DialogResult = true;
                Close();
            }
        }
        catch { }
    }
}
