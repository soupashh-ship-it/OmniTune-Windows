using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Threading;
using Microsoft.Win32;
using OmniTune.App.Controls;
using OmniTune.App.Services;
using OmniTune.App.Theme;
using OmniTune.Audio;
using OmniTune.Audio.Dsp;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Core.Storage;
using OmniTune.Core.Theme;
using OmniTune.Services.Audio;
using OmniTune.Services.Downloads;
using OmniTune.Services.Lyrics;
using OmniTune.Services.Shipping;
using OmniTune.Services.YouTube;

namespace OmniTune.App.Views;

public static class SettingsPage
{
    internal delegate AnimatedToggleSwitch ToggleAdder(
        SettingsCardEntry card,
        string title,
        string desc,
        bool initial,
        Action<bool> set,
        bool hairline = true);

    private static readonly HashSet<string> OpenCards = [];
    private static readonly Dictionary<string, string> LastQuery = new() { ["q"] = "" };
    private static readonly string[] SwatchHexes =
        ["#E8E8EB", "#DDFF47", "#60A5FA", "#F472B6", "#34D399", "#FB923C", "#A78BFA"];

    private static Action? _syncExternalAction;
    private static Action? _rebuildIfOpenAction;

    public static bool IsRecordingShortcut { get; private set; }

    public static void OpenCardForTest(string id) => OpenCards.Add(id);
    public static void NotifyExternalSync() => _syncExternalAction?.Invoke();
    public static void RebuildIfOpen() => _rebuildIfOpenAction?.Invoke();

    private static Style ResStyle(string key) => (Style)Application.Current.Resources[key];

    private static long FolderBytes(string path)
    {
        if (!Directory.Exists(path)) return 0;
        long total = 0;
        try { foreach (var f in Directory.EnumerateFiles(path, "*", SearchOption.AllDirectories)) total += new FileInfo(f).Length; } catch { }
        return total;
    }

    private static string FmtMb(long bytes) => $"{bytes / 1048576.0:0.0} MB";

    public static UIElement Build()
    {
        IsRecordingShortcut = false;
        var s = AppSettings.Current;
        var root = new StackPanel { Margin = new Thickness(48, 32, 48, 56), MaxWidth = 960, HorizontalAlignment = HorizontalAlignment.Stretch };
        var cards = new List<SettingsCardEntry>();

        // Top Bar: Settings  ...  [Expand all] [Search settings]
        var hdrDock = new DockPanel { Margin = new Thickness(0, 0, 0, 22) };
        var (searchBorder, searchBox) = SettingsControls.CreateSearchPill(I18n.Tr("Search settings"));
        searchBox.Text = LastQuery["q"];
        DockPanel.SetDock(searchBorder, Dock.Right);

        var expandBtn = new Button
        {
            Height = 32,
            Margin = new Thickness(0, 0, 12, 0),
            VerticalAlignment = VerticalAlignment.Center,
            FontSize = 12.5
        };
        expandBtn.SetResourceReference(FrameworkElement.StyleProperty, "GhostButton");
        DockPanel.SetDock(expandBtn, Dock.Right);

        hdrDock.Children.Add(searchBorder);
        hdrDock.Children.Add(expandBtn);
        hdrDock.Children.Add(new TextBlock
        {
            Text = I18n.Tr("Settings"),
            FontSize = 36,
            FontWeight = FontWeights.ExtraBold,
            VerticalAlignment = VerticalAlignment.Center
        }.Font("FontDisplay").Fg("FgPrimary"));
        root.Children.Add(hdrDock);

        var cardsHost = new StackPanel();
        var emptyText = new TextBlock
        {
            Text = I18n.Tr("No matching settings found. Try another keyword."),
            FontSize = 14,
            Margin = new Thickness(4, 24, 0, 0),
            Visibility = Visibility.Collapsed
        }.Font("FontDisplay").Fg("FgSecondary");
        root.Children.Add(cardsHost);
        root.Children.Add(emptyText);

        var scroll = new ScrollViewer
        {
            Content = root,
            VerticalScrollBarVisibility = ScrollBarVisibility.Auto
        }.EnableSmoothScroll();

        Action? syncAppearanceExternal = null;

        void UpdateExpandLabel()
        {
            bool anyClosed = cards.Any(c => !OpenCards.Contains(c.Id));
            expandBtn.Content = I18n.Tr(anyClosed ? "Expand all" : "Collapse all");
            expandBtn.Visibility = string.IsNullOrWhiteSpace(searchBox.Text) ? Visibility.Visible : Visibility.Collapsed;
        }

        void ApplyFilter(bool animate)
        {
            var raw = searchBox.Text.Trim();
            LastQuery["q"] = raw;
            var words = raw.ToLowerInvariant().Split(' ', StringSplitOptions.RemoveEmptyEntries);
            int visibleCards = 0;

            foreach (var c in cards)
            {
                if (words.Length == 0)
                {
                    c.CardBorder.Visibility = Visibility.Visible;
                    foreach (var r in c.Rows)
                    {
                        bool condOk = r.IsConditionallyVisible();
                        r.Container.Visibility = condOk ? Visibility.Visible : Visibility.Collapsed;
                        r.Container.Opacity = condOk ? 1.0 : 0.0;
                    }
                    c.ApplyOpenState(OpenCards.Contains(c.Id), animate);
                    visibleCards++;
                }
                else
                {
                    bool headerHit = words.All(w => c.HeaderSearchIndex.Contains(w));
                    int rowHits = 0;
                    foreach (var r in c.Rows)
                    {
                        bool condOk = r.IsConditionallyVisible();
                        bool hit = condOk && (headerHit || words.All(w => r.SearchIndex.Contains(w)));
                        r.Container.Visibility = hit ? Visibility.Visible : Visibility.Collapsed;
                        r.Container.Opacity = hit ? 1.0 : 0.0;
                        if (hit) rowHits++;
                    }
                    bool show = headerHit || rowHits > 0;
                    c.CardBorder.Visibility = show ? Visibility.Visible : Visibility.Collapsed;
                    if (show)
                    {
                        c.ApplyOpenState(true, animate);
                        visibleCards++;
                    }
                }
            }
            emptyText.Visibility = visibleCards == 0 ? Visibility.Visible : Visibility.Collapsed;
            UpdateExpandLabel();
        }

        SettingsCardEntry AddCard(string id, string icon, string title, string summary)
        {
            var entry = SettingsControls.CreateAccordionCard(id, icon, title, summary, OpenCards.Contains(id), open =>
            {
                if (open) OpenCards.Add(id); else OpenCards.Remove(id);
                UpdateExpandLabel();
            });
            cards.Add(entry);
            cardsHost.Children.Add(entry.CardBorder);
            return entry;
        }

        AnimatedToggleSwitch Toggle(SettingsCardEntry card, string title, string desc, bool initial, Action<bool> set, bool hairline = true)
        {
            var sw = SettingsControls.CreateToggleSwitch(initial, v => { set(v); s.MarkDirty(); });
            SettingsControls.AddSettingRow(card, title, desc, sw, hairline);
            return sw;
        }

        void PopulateCards()
        {
            cards.Clear();
            cardsHost.Children.Clear();
            syncAppearanceExternal = null;

            Action rebuild = () => RebuildInPlace();

            var cSpot = AddCard("spotify", "spotify-link", "Spotify account", "Account connection and new release notifications");
            BuildSpotifySection(cSpot, Toggle, rebuild);

            var cConn = AddCard("connections", "link", "Connections", "Last.fm and ListenBrainz scrobbling, Discord status, proxy");
            BuildConnectionsSection(cConn, Toggle, rebuild);

            var cPlay = AddCard("playback", "play", "Playback", "Audio quality, autoplay, fallback source");
            BuildPlaybackSection(cPlay, Toggle);

            var cLyr = AddCard("lyrics", "lyrics", "Lyrics", "Sources and their order, word-by-word lyrics, translation language");
            BuildLyricsSection(cLyr, Toggle);

            var cAud = AddCard("audio", "sliders", "Audio", "Volume normalization, crossfade, equalizer, output device");
            BuildAudioSection(cAud, Toggle, rebuild);

            var cApp = AddCard("appearance", "palette", "Appearance", "Themes, accent color, corners, font, language, scale, Mica");
            syncAppearanceExternal = BuildAppearanceSection(cApp, Toggle, rebuild);

            var cWin = AddCard("window", "mini-player", "Window and system", "System tray, mini player, start with Windows");
            BuildWindowSection(cWin, Toggle);

            var cKey = AddCard("keyboard", "keyboard", "Keyboard shortcuts", "In-app and global shortcuts");
            BuildKeyboardSection(cKey);

            var cDl = AddCard("downloads", "download", "Downloads and offline", "Download quality, folder, offline sync");
            BuildDownloadsSection(cDl, Toggle, rebuild);

            var cLoc = AddCard("local", "folder", "Local music", "Music folders and scanning");
            BuildLocalSection(cLoc, Toggle, rebuild);

            var cSto = AddCard("storage", "cache", "Library and storage", "Library file, cache, crash reports");
            BuildStorageSection(cSto, rebuild);

            var cRem = AddCard("remote", "wifi", "Phone remote", "Control OmniTune from your phone on the same network");
            BuildRemoteSection(cRem, Toggle);

            var cJam = AddCard("jam", "users", "Listen together", "Display name, MQTT server, privacy");
            BuildJamSection(cJam);

            var cFlt = AddCard("filters", "filter", "Content filters", "AI music, explicit content, genres");
            BuildFiltersSection(cFlt, Toggle);

            var cBlk = AddCard("blocklist", "error", "Blocklist", "Blocked songs and artists");
            BuildBlocklistSection(cBlk, rebuild);

            var cAbt = AddCard("about", "info", "About", "Version, updates, installation");
            BuildAboutSection(cAbt, Toggle, rebuild);
        }

        void RebuildInPlace()
        {
            double savedOffset = scroll.VerticalOffset;
            IsRecordingShortcut = false;
            PopulateCards();
            ApplyFilter(animate: false);
            scroll.Dispatcher.InvokeAsync(() =>
            {
                scroll.UpdateLayout();
                scroll.ScrollToVerticalOffset(Math.Min(savedOffset, scroll.ScrollableHeight));
            }, DispatcherPriority.Loaded);
        }

        expandBtn.Click += (_, _) =>
        {
            bool open = cards.Any(c => !OpenCards.Contains(c.Id));
            foreach (var c in cards)
            {
                if (open) OpenCards.Add(c.Id); else OpenCards.Remove(c.Id);
                c.ApplyOpenState(open, true);
            }
            UpdateExpandLabel();
        };
        searchBox.TextChanged += (_, _) => ApplyFilter(animate: false);

        PopulateCards();
        ApplyFilter(animate: false);

        scroll.Loaded += (_, _) =>
        {
            _syncExternalAction = () => syncAppearanceExternal?.Invoke();
            _rebuildIfOpenAction = RebuildInPlace;
        };
        scroll.Unloaded += (_, _) =>
        {
            _syncExternalAction = null;
            _rebuildIfOpenAction = null;
        };

        return scroll;
    }

    private static void BuildSpotifySection(SettingsCardEntry c, ToggleAdder toggle, Action rebuild)
    {
        var s = AppSettings.Current;
        bool connected = AppController.Current.IsSpotifyLoggedIn;
        var spCtl = connected
            ? (UIElement)SettingsControls.CreateCtaButton($"Disconnect ({AppController.Current.SpotifySession.ActiveAccount?.DisplayName ?? "Connected"})", "logout", false, () =>
            {
                AppController.Current.SpotifySession.LogoutActive();
                AppController.Current.Toast("Disconnected Spotify account");
                rebuild();
            })
            : SettingsControls.CreateCtaButton("Connect Spotify", "spotify-link", true, async () =>
            {
                if (Application.Current.MainWindow is MainWindow mw)
                {
                    var win = new SpotifyLoginWindow { Owner = mw };
                    if (win.ShowDialog() == true && !string.IsNullOrEmpty(win.CapturedSpDc))
                    {
                        bool ok = await AppController.Current.SpotifySession.ConnectWithSpDcAsync(win.CapturedSpDc);
                        AppController.Current.Toast(ok ? "Connected Spotify account!" : "Could not connect Spotify account.", !ok);
                    }
                    rebuild();
                }
            });
        SettingsControls.AddSettingRow(c, "Spotify",
            "Connect your Spotify account to bring in your library, playlists and search. Your credentials go straight to Spotify, not to OmniTune.",
            spCtl);

        var catSeg = SettingsControls.CreateSegmentedControl(
        [
            ("YouTube Music", () => { s.OpenCatalog = "ytmusic"; s.MarkDirty(); }),
            ("MusicBrainz", () => { s.OpenCatalog = "musicbrainz"; s.MarkDirty(); })
        ], s.OpenCatalog == "musicbrainz" ? 1 : 0);
        SettingsControls.AddSettingRow(c, "Catalog without Spotify",
            "While Spotify isn't connected, search, albums, artists and Home come from here. YouTube Music plays exact recordings with playlists and radio; MusicBrainz uses the open database.",
            catSeg);

        toggle(c, "New release notifications",
            "Notify when followed artists drop a new album, single, or EP.",
            s.NewReleaseNotifications, v => { s.NewReleaseNotifications = v; if (v) _ = AppController.Current.CheckNewReleasesNotificationAsync(); });

        toggle(c, "Concerts & upcoming releases",
            "Show nearby live concerts and upcoming album pre-releases from followed artists.",
            s.ArtistEvents, v => { s.ArtistEvents = v; if (v) _ = AppController.Current.RunArtistEventsScanAsync(); });

        SettingsControls.AddSettingRow(c, "Concert cities",
            "Comma-separated cities to highlight nearby shows (e.g. London, New York, Tokyo).",
            SettingsControls.CreateTextField(s.ConcertCities, "Auto-detect or enter cities", v =>
            {
                s.ConcertCities = v.Trim();
                s.MarkDirty();
                if (s.ArtistEvents) _ = AppController.Current.RunArtistEventsScanAsync(force: true);
            }), false);
    }

    private static void BuildConnectionsSection(SettingsCardEntry c, ToggleAdder toggle, Action rebuild)
    {
        var s = AppSettings.Current;
        var scr = AppController.Current.Scrobbler;

        toggle(c, "Scrobble your plays",
            "Songs over 30 seconds are scrobbled to Last.fm and ListenBrainz once you've listened to half of them (or 4 minutes, whichever comes first).",
            s.ScrobbleEnabled, v => s.ScrobbleEnabled = v, false);

        SettingsControls.AddSubheader(c, "Last.fm");
        string draftLfmKey = scr.Secrets.LastfmApiKey;
        string draftLfmSec = "";
        SettingsControls.AddSettingRow(c, "Last.fm API key",
            "Create a free API account at last.fm/api/account/create and paste the \"API key\" value here.",
            SettingsControls.CreateTextField(draftLfmKey, "API key", v => { draftLfmKey = v; scr.SetLastfmKeys(draftLfmKey, draftLfmSec); }));
        SettingsControls.AddSettingRow(c, "Last.fm shared secret",
            "The \"Shared secret\" value from the same page. Stored encrypted on this computer.",
            SettingsControls.CreateTextField("", scr.Secrets.LastfmSecret.Length > 0 ? "•••••••••••• (saved)" : "Shared secret", v => { draftLfmSec = v; scr.SetLastfmKeys(draftLfmKey, draftLfmSec); }));

        UIElement lfmBtn = scr.LastfmConnected
            ? SettingsControls.CreateCtaButton($"Disconnect ({scr.Secrets.LastfmUser})", "logout", false, () =>
            {
                scr.LastfmDisconnect();
                rebuild();
            })
            : SettingsControls.CreateCtaButton(scr.LastfmAuthPending ? "Done (Finish Auth)" : "Connect", "external-link", true, async () =>
            {
                scr.SetLastfmKeys(draftLfmKey, draftLfmSec);
                if (!scr.LastfmAuthPending)
                {
                    var (url, err) = await scr.LastfmBeginAuthAsync();
                    if (!string.IsNullOrEmpty(url))
                    {
                        Process.Start(new ProcessStartInfo(url) { UseShellExecute = true });
                        AppController.Current.Toast("Approve access in your browser, then click Done");
                        rebuild();
                    }
                    else AppController.Current.Toast(err, true);
                }
                else
                {
                    var (ok, uOrErr) = await scr.LastfmFinishAuthAsync();
                    AppController.Current.Toast(ok ? $"Connected Last.fm as {uOrErr}" : uOrErr, !ok);
                    rebuild();
                }
            });
        SettingsControls.AddSettingRow(c, "Connect to Last.fm",
            "The Last.fm authorization page opens in your browser. After clicking \"Yes, allow access\", come back here and click \"Done\".",
            lfmBtn, false);

        SettingsControls.AddSubheader(c, "ListenBrainz");
        string draftLbTok = scr.Secrets.ListenBrainzToken;
        SettingsControls.AddSettingRow(c, "ListenBrainz user token",
            "Paste the \"User token\" value from listenbrainz.org/settings. Once verified, it's stored encrypted on this computer.",
            SettingsControls.CreateTextField(draftLbTok, "User token", v => draftLbTok = v));
        var lbBtn = SettingsControls.CreateCtaButton(scr.ListenBrainzConnected ? $"Verified ({scr.Secrets.ListenBrainzUser})" : "Verify", "check", true, async () =>
        {
            var (ok, uOrErr) = await scr.ValidateAndSaveListenBrainzTokenAsync(draftLbTok);
            AppController.Current.Toast(ok ? (string.IsNullOrEmpty(uOrErr) ? "ListenBrainz disconnected" : $"Connected ListenBrainz as {uOrErr}") : uOrErr, !ok);
            rebuild();
        });
        SettingsControls.AddSettingRow(c, "Connect to ListenBrainz", "The token is verified with ListenBrainz.", lbBtn, false);

        SettingsControls.AddSubheader(c, "Discord");
        toggle(c, "Show on Discord",
            "The current song shows on your Discord profile as \"Listening to\". Does nothing if Discord isn't running.",
            s.DiscordEnabled, v => s.DiscordEnabled = v);
        SettingsControls.AddSettingRow(c, "Discord application ID",
            "Create an application at discord.com/developers/applications and paste its Application ID. Leave empty to keep Discord status off.",
            SettingsControls.CreateTextField(s.DiscordAppId, "Application ID", v => { s.DiscordAppId = v.Trim(); s.MarkDirty(); }), false);

        SettingsControls.AddSubheader(c, "Proxy");
        Border? proxyHostRow = null;
        Border? proxyPortRow = null;
        Border? proxyUserRow = null;
        Border? proxyPassRow = null;
        Border? proxyBypassRow = null;

        void UpdateProxyRows(bool animate)
        {
            bool show = s.ProxyMode is "http" or "socks5";
            if (proxyHostRow != null) SettingsControls.SetRowVisible(proxyHostRow, show, animate);
            if (proxyPortRow != null) SettingsControls.SetRowVisible(proxyPortRow, show, animate);
            if (proxyUserRow != null) SettingsControls.SetRowVisible(proxyUserRow, show, animate);
            if (proxyPassRow != null) SettingsControls.SetRowVisible(proxyPassRow, show, animate);
            if (proxyBypassRow != null) SettingsControls.SetRowVisible(proxyBypassRow, show, animate);
        }

        int prxIdx = s.ProxyMode switch { "off" => 1, "http" => 2, "socks5" => 3, _ => 0 };
        var prxSeg = SettingsControls.CreateSegmentedControl(
        [
            ("System", () => { s.ProxyMode = "system"; s.MarkDirty(); HttpHelper.RebuildClient(); UpdateProxyRows(true); }),
            ("Off", () => { s.ProxyMode = "off"; s.MarkDirty(); HttpHelper.RebuildClient(); UpdateProxyRows(true); }),
            ("HTTP", () => { s.ProxyMode = "http"; s.MarkDirty(); HttpHelper.RebuildClient(); UpdateProxyRows(true); }),
            ("SOCKS5", () => { s.ProxyMode = "socks5"; s.MarkDirty(); HttpHelper.RebuildClient(); UpdateProxyRows(true); })
        ], prxIdx);
        SettingsControls.AddSettingRow(c, "Connect via",
            "System uses the Windows proxy setting. Off connects directly. HTTP/SOCKS5 routes all app requests through your proxy server.",
            prxSeg);

        proxyHostRow = SettingsControls.AddSettingRow(c, "Proxy host", "Server hostname or IP address.",
            SettingsControls.CreateTextField(s.ProxyHost, "127.0.0.1", v => { s.ProxyHost = v.Trim(); s.MarkDirty(); HttpHelper.RebuildClient(); }, 200));
        c.Rows[^1].IsConditionallyVisible = () => s.ProxyMode is "http" or "socks5";

        proxyPortRow = SettingsControls.AddSettingRow(c, "Proxy port", "Server port number.",
            SettingsControls.CreateTextField(s.ProxyPort > 0 ? s.ProxyPort.ToString() : "", "7890", v => { if (int.TryParse(v, out int p)) { s.ProxyPort = p; s.MarkDirty(); HttpHelper.RebuildClient(); } }, 120));
        c.Rows[^1].IsConditionallyVisible = () => s.ProxyMode is "http" or "socks5";

        proxyUserRow = SettingsControls.AddSettingRow(c, "Proxy username", "Optional username for authenticated proxies.",
            SettingsControls.CreateTextField(s.ProxyUser, "Username (optional)", v => { s.ProxyUser = v.Trim(); s.MarkDirty(); HttpHelper.RebuildClient(); }, 200));
        c.Rows[^1].IsConditionallyVisible = () => s.ProxyMode is "http" or "socks5";

        string savedProxyPass = SafeStorage.ReadProtected(AppPaths.ProxySecretsFile) ?? "";
        proxyPassRow = SettingsControls.AddSettingRow(c, "Proxy password", "Stored encrypted using Windows DPAPI.",
            SettingsControls.CreateTextField("", string.IsNullOrEmpty(savedProxyPass) ? "Password (optional)" : "•••••••••••• (saved)", v =>
            {
                SafeStorage.WriteProtected(AppPaths.ProxySecretsFile, v);
                HttpHelper.RebuildClient();
            }, 200));
        c.Rows[^1].IsConditionallyVisible = () => s.ProxyMode is "http" or "socks5";

        var bypassSw = SettingsControls.CreateToggleSwitch(s.ProxyBypassLocal, v =>
        {
            s.ProxyBypassLocal = v;
            s.MarkDirty();
            HttpHelper.RebuildClient();
        });
        proxyBypassRow = SettingsControls.AddSettingRow(c, "Bypass proxy for local addresses",
            "Connect directly to localhost and intranet addresses when using HTTP/SOCKS5 proxy.",
            bypassSw);
        c.Rows[^1].IsConditionallyVisible = () => s.ProxyMode is "http" or "socks5";
        UpdateProxyRows(false);

        var testBtn = SettingsControls.CreateCtaButton("Test connection", "refresh", false, async () =>
        {
            var (ok, msg) = await HttpHelper.TestConnectionAsync();
            AppController.Current.Toast(ok ? $"Connection OK ({msg})" : $"Connection failed: {msg}", !ok);
        });
        SettingsControls.AddSettingRow(c, "Connection test", "Sends a request to YouTube with this setting.", testBtn, false);

        SettingsControls.AddSubheader(c, "Privacy");
        toggle(c, "Private Session",
            "Temporarily pause listening history and scrobbling for this session.",
            AppController.Current.Analytics.IsPrivateSessionActive(), v => AppController.Current.Analytics.SetPrivateSession(v));
        var privEndSeg = SettingsControls.CreateSegmentedControl(
        [
            ("6 hours", () => { s.PrivateSessionEnds = "6h"; s.MarkDirty(); }),
            ("On restart", () => { s.PrivateSessionEnds = "restart"; s.MarkDirty(); })
        ], s.PrivateSessionEnds == "restart" ? 1 : 0);
        SettingsControls.AddSettingRow(c, "Private Session ends", "Automatically end Private Session after 6 hours or when the app restarts.", privEndSeg, false);
    }

    private static void BuildPlaybackSection(SettingsCardEntry c, ToggleAdder toggle)
    {
        var s = AppSettings.Current;
        SettingsControls.AddSettingRow(c, "Audio quality",
            "High: highest bitrate (Opus 160 / AAC 128). Data saver: lower bitrate.",
            SettingsControls.CreateSegmentedControl(
            [
                ("High", () => { s.Quality = AudioQuality.High; s.MarkDirty(); }),
                ("Data saver", () => { s.Quality = AudioQuality.Normal; s.MarkDirty(); })
            ], s.Quality == AudioQuality.Normal ? 1 : 0));

        toggle(c, "Preload the next song",
            "25 seconds before a track ends, the next song is resolved and buffered for a seamless transition.",
            s.PreloadNext, v => s.PreloadNext = v);

        toggle(c, "Skip non-music segments",
            "Talk, sponsor and promo segments in music videos are skipped automatically during playback and cut from MP3 downloads using SponsorBlock.",
            s.SponsorBlockEnabled, v => s.SponsorBlockEnabled = v);

        toggle(c, "Autoplay",
            "When your queue ends, similar songs keep playing automatically.",
            s.EndlessPlayback, v => s.EndlessPlayback = v);

        toggle(c, "Smart shuffle",
            "While shuffle is on, matching recommendations are mixed in every 3–4 songs and marked \"Recommended\".",
            s.SmartShuffle, v => s.SmartShuffle = v);

        Border? altUrlRow = null;
        void UpdateAltUrlVisibility(bool animate)
        {
            if (altUrlRow != null) SettingsControls.SetRowVisible(altUrlRow, s.AltSource != "off", animate);
        }

        int altIdx = s.AltSource == "piped" ? 1 : s.AltSource == "invidious" ? 2 : 0;
        SettingsControls.AddSettingRow(c, "Fallback audio source",
            "If audio can't be loaded from YouTube, fallback servers of the chosen kind are tried before SoundCloud.",
            SettingsControls.CreateSegmentedControl(
            [
                ("Off", () => { s.AltSource = "off"; s.MarkDirty(); AppController.Current.YouTube.ClearAltStreams(); UpdateAltUrlVisibility(true); }),
                ("Piped", () => { s.AltSource = "piped"; s.MarkDirty(); AppController.Current.YouTube.ClearAltStreams(); UpdateAltUrlVisibility(true); }),
                ("Invidious", () => { s.AltSource = "invidious"; s.MarkDirty(); AppController.Current.YouTube.ClearAltStreams(); UpdateAltUrlVisibility(true); })
            ], altIdx));

        altUrlRow = SettingsControls.AddSettingRow(c, "Custom fallback instance URL",
            "Optional custom Piped/Invidious URL (leave blank to use the built-in instance list).",
            SettingsControls.CreateTextField(s.AltSourceInstance, "https://pipedapi.kavin.rocks", v =>
            {
                s.AltSourceInstance = v.Trim();
                s.MarkDirty();
                AppController.Current.YouTube.ClearAltStreams();
            }));
        c.Rows[^1].IsConditionallyVisible = () => s.AltSource != "off";
        UpdateAltUrlVisibility(false);

        toggle(c, "SoundCloud fallback",
            "Try full-length SoundCloud tracks as a last resort when YouTube & fallback instances fail.",
            s.AltSoundCloud, v => s.AltSoundCloud = v);

        int prevIdx = s.PreviewMode == "menu" ? 1 : s.PreviewMode == "off" ? 2 : 0;
        SettingsControls.AddSettingRow(c, "Song preview",
            "Press and hold a song or cover to preview ~20 seconds; playback pauses cleanly until you release.",
            SettingsControls.CreateSegmentedControl(
            [
                ("Press and hold", () => { s.PreviewMode = "hold"; s.MarkDirty(); }),
                ("Menu only", () => { s.PreviewMode = "menu"; s.MarkDirty(); }),
                ("Off", () => { s.PreviewMode = "off"; s.MarkDirty(); })
            ], prevIdx));

        int vqIdx = s.VideoQuality <= 480 ? 0 : s.VideoQuality <= 720 ? 1 : 2;
        SettingsControls.AddSettingRow(c, "Video quality",
            "The highest resolution of the music video in Video Mode. The sound stays muted and synced to the engine audio.",
            SettingsControls.CreateSegmentedControl(
            [
                ("480p", () => { s.VideoQuality = 480; s.MarkDirty(); AppController.Current.VideoMode.OnSettingsChanged(true); }),
                ("720p", () => { s.VideoQuality = 720; s.MarkDirty(); AppController.Current.VideoMode.OnSettingsChanged(true); }),
                ("1080p", () => { s.VideoQuality = 1080; s.MarkDirty(); AppController.Current.VideoMode.OnSettingsChanged(true); })
            ], vqIdx));

        toggle(c, "Official music video",
            "Look up and match the artist's official video when an Art Track plays.",
            s.VideoOfficial, v => { s.VideoOfficial = v; AppController.Current.VideoMode.OnSettingsChanged(true); });

        toggle(c, "Remember video mode",
            "Re-open Video Mode automatically on next start if left open when closing.",
            s.RememberVideoMode, v => s.RememberVideoMode = v, false);

        SettingsControls.AddSubheader(c, "Headphones and calls");
        toggle(c, "Pause when headphones are unplugged",
            "When headphones are unplugged or Bluetooth disconnects, playback pauses instead of switching to speakers.",
            s.PauseOnDeviceLoss, v => s.PauseOnDeviceLoss = v);

        toggle(c, "Resume when reconnected",
            "If the same audio device comes back within 30 minutes, playback picks up where it left off.",
            s.ResumeOnDeviceReturn, v => s.ResumeOnDeviceReturn = v);

        int callIdx = s.CallAction == "duck" ? 1 : s.CallAction == "pause" ? 2 : 0;
        SettingsControls.AddSettingRow(c, "During calls",
            "Action when a voice call starts in Teams, Zoom or Discord.",
            SettingsControls.CreateSegmentedControl(
            [
                ("Do nothing", () => { s.CallAction = "none"; s.MarkDirty(); }),
                ("Volume down", () => { s.CallAction = "duck"; s.MarkDirty(); }),
                ("Pause", () => { s.CallAction = "pause"; s.MarkDirty(); })
            ], callIdx));

        SettingsControls.AddSubheader(c, "Podcasts");
        toggle(c, "Voice boost (default)",
            "Enhance speech clarity with a 70 Hz high-pass filter, presence boost, and 2:1 compressor.",
            s.PodcastVoiceBoost, v =>
            {
                s.PodcastVoiceBoost = v;
                var cur = AppController.Current.Player.CurrentTrack;
                if (cur?.IsPodcast == true)
                {
                    AppController.Current.Player.ApplySpeechOverrides(
                        v, s.PodcastTrimSilence);
                }
            });

        long savedMs = AppController.Current.Podcasts.TotalSavedTimeMs;
        string savedStat = savedMs >= 60_000
            ? $"{TimeSpan.FromMilliseconds(savedMs).TotalMinutes:0.#} min saved so far"
            : $"{savedMs / 1000.0:0.#} sec saved so far";
        toggle(c, "Trim silence (default)",
            $"Skip pauses over 150 ms in podcasts without changing voice pitch ({savedStat}).",
            s.PodcastTrimSilence, v =>
            {
                s.PodcastTrimSilence = v;
                var cur = AppController.Current.Player.CurrentTrack;
                if (cur?.IsPodcast == true)
                {
                    AppController.Current.Player.ApplySpeechOverrides(
                        s.PodcastVoiceBoost, v);
                }
            }, false);
    }

    private static void BuildLyricsSection(SettingsCardEntry c, ToggleAdder toggle)
    {
        var s = AppSettings.Current;
        toggle(c, "Lyrics",
            "Synced lyrics from the sources below, in their order; .lrc files next to music files and embedded tags are read first. Shown in Now Playing, fullscreen lyrics, and mini player.",
            s.LyricsEnabled, v => s.LyricsEnabled = v);

        toggle(c, "Romanized & word-by-word lyrics",
            "Highlight individual syllables when available and display Hangul/Kana/Cyrillic romanization.",
            s.LyricsRomanize, v => s.LyricsRomanize = v);

        toggle(c, "Auto-translate foreign lyrics",
            "Translate lines when lyrics are in another language.",
            s.LyricsTranslate, v => s.LyricsTranslate = v);

        var trCombo = new ComboBox { Width = 210 };
        trCombo.Items.Add(new ComboBoxItem { Content = "App language", Tag = "" });
        foreach (var (code, name) in LyricsTranslator.TargetLanguages)
            trCombo.Items.Add(new ComboBoxItem { Content = name, Tag = code });
        int trIdx = string.IsNullOrWhiteSpace(s.LyricsTranslateTo) ? 0
            : Array.FindIndex(LyricsTranslator.TargetLanguages, l => l.Code.Equals(s.LyricsTranslateTo, StringComparison.OrdinalIgnoreCase)) + 1;
        trCombo.SelectedIndex = Math.Max(0, trIdx);
        trCombo.SelectionChanged += (_, _) =>
        {
            if (trCombo.SelectedItem is ComboBoxItem ci)
            {
                s.LyricsTranslateTo = ci.Tag?.ToString() ?? "";
                s.MarkDirty();
                _ = AppController.Current.EnsureTranslationAsync();
            }
        };
        SettingsControls.AddSettingRow(c, "Lyrics translation language",
            "Target language shown beneath foreign lyric lines.", trCombo, false);

        var listHost = new StackPanel { Margin = new Thickness(0, 0, 0, 8) };

        void RenderSources()
        {
            listHost.Children.Clear();
            var list = LyricsWordSources.ParseSourceOrder(s.LyricsSources);
            for (int i = 0; i < list.Count; i++)
            {
                int idx = i;
                var item = list[i];
                var meta = LyricsWordSources.KnownSources.First(k => k.Id == item.Id);

                var row = new Grid { Margin = new Thickness(0, 10, 0, 10) };
                row.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(28) });
                row.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
                row.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

                var num = new TextBlock
                {
                    Text = (i + 1).ToString(),
                    FontSize = 12,
                    VerticalAlignment = VerticalAlignment.Top,
                    Margin = new Thickness(0, 2, 0, 0)
                }.Font("FontMono").Fg("FgTertiary");
                Grid.SetColumn(num, 0);
                row.Children.Add(num);

                var mid = new StackPanel();
                var titleLine = new StackPanel { Orientation = Orientation.Horizontal };
                titleLine.Children.Add(new TextBlock
                {
                    Text = meta.DisplayName,
                    FontSize = 13.5,
                    FontWeight = FontWeights.SemiBold,
                    VerticalAlignment = VerticalAlignment.Center
                }.Font("FontDisplay").Fg("FgPrimary"));
                var badge = new Border
                {
                    Margin = new Thickness(8, 0, 0, 0),
                    Padding = new Thickness(6, 1, 6, 1),
                    BorderThickness = new Thickness(1),
                    Child = new TextBlock
                    {
                        Text = meta.WordLevel ? "WORD BY WORD" : "LINE BY LINE",
                        FontSize = 9.5
                    }.Font("FontMono").Fg("FgTertiary")
                }.Bg("OverlaySelected").Border("HairSubtle").Radius("RadiusBadge");
                titleLine.Children.Add(badge);
                mid.Children.Add(titleLine);
                mid.Children.Add(new TextBlock
                {
                    Text = meta.Description,
                    FontSize = 12,
                    Margin = new Thickness(0, 3, 0, 0),
                    TextWrapping = TextWrapping.Wrap
                }.Font("FontDisplay").Fg("FgSecondary"));
                Grid.SetColumn(mid, 1);
                row.Children.Add(mid);

                var right = new StackPanel { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Center };
                var up = new Button { Width = 28, Height = 26, Content = "▲", FontSize = 10, IsEnabled = idx > 0 };
                up.SetResourceReference(FrameworkElement.StyleProperty, "GhostButton");
                up.Click += (_, _) => { (list[idx - 1], list[idx]) = (list[idx], list[idx - 1]); s.LyricsSources = LyricsWordSources.FormatSourceOrder(list); s.MarkDirty(); RenderSources(); };
                var dn = new Button { Width = 28, Height = 26, Content = "▼", FontSize = 10, IsEnabled = idx + 1 < list.Count, Margin = new Thickness(0, 0, 10, 0) };
                dn.SetResourceReference(FrameworkElement.StyleProperty, "GhostButton");
                dn.Click += (_, _) => { (list[idx + 1], list[idx]) = (list[idx], list[idx + 1]); s.LyricsSources = LyricsWordSources.FormatSourceOrder(list); s.MarkDirty(); RenderSources(); };
                var sw = SettingsControls.CreateToggleSwitch(item.Enabled, v => { list[idx].Enabled = v; s.LyricsSources = LyricsWordSources.FormatSourceOrder(list); s.MarkDirty(); });
                right.Children.Add(up);
                right.Children.Add(dn);
                right.Children.Add(sw);
                Grid.SetColumn(right, 2);
                row.Children.Add(right);

                listHost.Children.Add(new Border
                {
                    BorderThickness = i + 1 < list.Count ? new Thickness(0, 0, 0, 1) : new Thickness(0),
                    Child = row
                }.Border("HairSubtle"));
            }
        }

        // Order subheader + inline Reset button
        var hdrDock = new DockPanel { Margin = new Thickness(0, 18, 0, 8) };
        var resetBtn = SettingsControls.CreateCtaButton("Reset to default", "refresh", false, () =>
        {
            s.LyricsSources = "betterlyrics,apple,lrclib,spotify,kugou,-netease";
            s.MarkDirty();
            RenderSources();
            AppController.Current.Toast("Lyrics source order reset to default");
        });
        DockPanel.SetDock(resetBtn, Dock.Right);
        hdrDock.Children.Add(resetBtn);
        var hdrLeft = new StackPanel { VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(0, 0, 16, 0) };
        hdrLeft.Children.Add(new TextBlock { Text = "Order", FontSize = 13.5, FontWeight = FontWeights.SemiBold }.Font("FontDisplay").Fg("FgPrimary"));
        hdrLeft.Children.Add(new TextBlock { Text = "Sources are asked from top to bottom: the first one with word-by-word lyrics wins, otherwise the first with line-by-line synced lyrics.", FontSize = 12, TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 2, 0, 0) }.Font("FontDisplay").Fg("FgSecondary"));
        hdrDock.Children.Add(hdrLeft);
        var orderWrap = new Border { Child = hdrDock };
        c.BodyPanel.Children.Add(orderWrap);
        c.Rows.Add(new SettingsRowEntry { Container = orderWrap, SearchIndex = "order reset better lyrics apple lrclib spotify kugou netease" });

        RenderSources();
        c.BodyPanel.Children.Add(listHost);
    }

    private static void BuildAudioSection(SettingsCardEntry c, ToggleAdder toggle, Action rebuild)
    {
        var s = AppSettings.Current;
        var devices = AudioEngine.GetOutputDevices();
        var devDescTb = new TextBlock();
        ComboBox? hpCombo = null;
        var allProfiles = PeqProfile.GetAllProfiles();
        bool syncingDeviceEq = false;

        void SyncHeadphoneForActiveDevice()
        {
            if (hpCombo == null) return;
            syncingDeviceEq = true;
            var devKey = string.IsNullOrEmpty(s.OutputDeviceId) ? "default" : s.OutputDeviceId;
            var activeProf = s.DeviceEqProfiles.TryGetValue(devKey, out var pn) ? pn : "";
            hpCombo.SelectedIndex = string.IsNullOrEmpty(activeProf) ? 0
                : Math.Max(0, allProfiles.ToList().FindIndex(p => p.Name == activeProf) + 1);
            syncingDeviceEq = false;
        }

        void RefreshOutputFormatText()
        {
            devDescTb.Text = $"Active format: {AppController.Current.Engine.OutputInfo}";
        }

        var devCombo = new ComboBox { Width = 300 };
        devCombo.Items.Add(new ComboBoxItem { Content = "Windows Default Output", Tag = "" });
        foreach (var d in devices) devCombo.Items.Add(new ComboBoxItem { Content = d.Name, Tag = d.Id });
        int foundDevIdx = string.IsNullOrEmpty(s.OutputDeviceId) ? -1 : devices.FindIndex(d => d.Id == s.OutputDeviceId);
        if (!string.IsNullOrEmpty(s.OutputDeviceId) && foundDevIdx < 0)
        {
            string missingName = string.IsNullOrWhiteSpace(s.OutputDeviceName) ? "Previous output device" : s.OutputDeviceName;
            devCombo.Items.Add(new ComboBoxItem { Content = $"{missingName} (Disconnected)", Tag = s.OutputDeviceId });
            devCombo.SelectedIndex = devCombo.Items.Count - 1;
        }
        else
        {
            devCombo.SelectedIndex = Math.Max(0, foundDevIdx + 1);
            if (foundDevIdx >= 0) s.OutputDeviceName = devices[foundDevIdx].Name;
        }
        devCombo.SelectionChanged += (_, _) =>
        {
            if (devCombo.SelectedItem is ComboBoxItem ci)
            {
                s.OutputDeviceId = ci.Tag?.ToString() ?? "";
                s.OutputDeviceName = string.IsNullOrEmpty(s.OutputDeviceId) ? "" : (ci.Content?.ToString() ?? "").Replace(" (Disconnected)", "", StringComparison.Ordinal);
                s.MarkDirty();
                AppController.Current.Engine.ReopenOutputDevice();
                RefreshOutputFormatText();
                SyncHeadphoneForActiveDevice();
            }
        };
        SettingsControls.AddSettingRow(c, "Output device", $"Active format: {AppController.Current.Engine.OutputInfo}", devCombo, descriptionBlock: devDescTb);

        toggle(c, "WASAPI exclusive mode",
            "Bypass the Windows mixer for bit-perfect hardware output when supported by your DAC.",
            s.ExclusiveAudio, v =>
            {
                s.ExclusiveAudio = v;
                AppController.Current.Engine.ReopenOutputDevice();
                RefreshOutputFormatText();
            });

        toggle(c, "Volume normalization",
            "Even out loudness differences between tracks using ReplayGain / LUFS targets.",
            s.NormalizeVolume, v => s.NormalizeVolume = v);

        int lufsIdx = s.LoudnessTarget <= -17 ? 0 : s.LoudnessTarget >= -12 ? 2 : 1;
        SettingsControls.AddSettingRow(c, "Normalization target",
            "Preferred loudness level when normalization is active.",
            SettingsControls.CreateSegmentedControl(
            [
                ("-19 LUFS", () => { s.LoudnessTarget = -19; s.MarkDirty(); }),
                ("-14 LUFS", () => { s.LoudnessTarget = -14; s.MarkDirty(); }),
                ("-11 LUFS", () => { s.LoudnessTarget = -11; s.MarkDirty(); })
            ], lufsIdx));

        int trIdx = s.Transition == "gapless" ? 2 : s.Transition == "crossfade" ? 1 : 0;
        SettingsControls.AddSettingRow(c, "Track transition",
            "Choose Smart AutoMix (BPM + Linkwitz-Riley bass swap), smooth crossfade, or pure gapless.",
            SettingsControls.CreateSegmentedControl(
            [
                ("AutoMix", () => { s.Transition = "smart"; s.MarkDirty(); }),
                ("Crossfade", () => { s.Transition = "crossfade"; s.MarkDirty(); }),
                ("Gapless", () => { s.Transition = "gapless"; s.MarkDirty(); })
            ], trIdx));

        int[] cfOpts = [0, 2, 4, 6, 8, 12];
        int cfIdx = Math.Max(0, Array.IndexOf(cfOpts, s.CrossfadeSec));
        SettingsControls.AddSettingRow(c, "Crossfade duration",
            "Overlap duration between tracks when AutoMix or Crossfade is active.",
            SettingsControls.CreateSegmentedControl(
                cfOpts.Select(sec => ((sec == 0 ? "Off" : $"{sec}s"), (Action)(() => { s.CrossfadeSec = sec; s.MarkDirty(); }))).ToList(), cfIdx));

        float[] spdOpts = [0.8f, 0.9f, 1.0f, 1.1f, 1.25f, 1.5f];
        int spdIdx = Array.FindIndex(spdOpts, x => Math.Abs(x - s.MusicSpeed) < 0.05f);
        SettingsControls.AddSettingRow(c, "Playback speed",
            "WSOLA time-stretching changes tempo without altering musical pitch.",
            SettingsControls.CreateSegmentedControl(
                spdOpts.Select(sp => ($"{sp:0.##}×", (Action)(() => AppController.Current.Player.Speed = sp))).ToList(), Math.Max(0, spdIdx)));

        var eqToggle = toggle(c, "10-band equalizer",
            "Sculpt frequency bands from 32 Hz to 16 kHz with preamp gain control.",
            s.EqEnabled, v => { s.EqEnabled = v; AppController.Current.Engine.ApplySettings(); }, false);

        // EQ sliders strip + live dB sync
        bool updatingEqFromPreset = false;
        var eqPanel = new StackPanel { Margin = new Thickness(0, 6, 0, 14) };
        var eqSliders = new Slider[10];
        var bandValLabels = new TextBlock[10];
        var eqTop = new WrapPanel { Margin = new Thickness(0, 0, 0, 12), VerticalAlignment = VerticalAlignment.Center };
        var eqCombo = new ComboBox { Width = 190, Margin = new Thickness(0, 0, 16, 4) };
        foreach (var kv in Equalizer10Band.Presets) eqCombo.Items.Add(kv.Key);
        eqCombo.Items.Add("Custom");
        eqCombo.SelectedItem = Equalizer10Band.Presets.ContainsKey(s.EqPreset) ? s.EqPreset
            : string.Equals(s.EqPreset, "custom", StringComparison.OrdinalIgnoreCase) ? "Custom"
            : "flat";

        var preampLbl = new TextBlock
        {
            Text = $"Preamp: {s.EqPreampDb:+0.#;-0.#;0} dB",
            FontSize = 11.5,
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new Thickness(0, 0, 10, 0)
        }.Font("FontMono").Fg("FgSecondary");
        var autoHrLbl = new TextBlock
        {
            FontSize = 11,
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new Thickness(12, 0, 0, 0)
        }.Font("FontMono").Fg("FgTertiary");
        var eqPlotCanvas = new Canvas { Width = 540, Height = 58, ClipToBounds = true };
        var eqPlotBorder = new Border
        {
            Height = 70,
            Padding = new Thickness(6),
            Margin = new Thickness(0, 8, 0, 2),
            CornerRadius = new CornerRadius(8),
            BorderThickness = new Thickness(1),
            Child = eqPlotCanvas
        }.Bg("BgSurface").Border("HairSubtle");

        void RedrawEq10Plot()
        {
            double hr = Equalizer10Band.ComputeHeadroomDb(s.EqGains);
            autoHrLbl.Text = $"Auto headroom: {hr:+0.0;-0.0;0.0} dB";
            eqPlotCanvas.Children.Clear();
            double w = 540, h = 58;
            var zeroLine = new System.Windows.Shapes.Line { X1 = 0, X2 = w, Y1 = h * 0.5, Y2 = h * 0.5, StrokeThickness = 1, Opacity = 0.3 };
            zeroLine.SetResourceReference(System.Windows.Shapes.Shape.StrokeProperty, "FgTertiary");
            eqPlotCanvas.Children.Add(zeroLine);

            var eqTmp = new Equalizer10Band();
            eqTmp.Configure(true, s.EqGains, s.EqPreampDb, 48000);
            var poly = new System.Windows.Shapes.Polyline { StrokeThickness = 1.8 };
            poly.SetResourceReference(System.Windows.Shapes.Shape.StrokeProperty, "AccentBrush");
            const int pts = 80;
            for (int i = 0; i <= pts; i++)
            {
                double f = 20.0 * Math.Pow(1000.0, (double)i / pts);
                double db = Math.Clamp(eqTmp.EvaluateResponseDb(f, s.EqPreampDb, autoHeadroom: false), -14.0, 14.0);
                double x = i * w / pts;
                double y = h * 0.5 - (db / 14.0) * (h * 0.44);
                poly.Points.Add(new Point(x, y));
            }
            eqPlotCanvas.Children.Add(poly);
        }

        var preampSl = new Slider { Width = 150, Minimum = -12, Maximum = 12, Value = s.EqPreampDb, VerticalAlignment = VerticalAlignment.Center };
        preampSl.ValueChanged += (_, e) =>
        {
            s.EqPreampDb = (float)e.NewValue;
            preampLbl.Text = $"Preamp: {s.EqPreampDb:+0.#;-0.#;0} dB";
            if (!updatingEqFromPreset && Math.Abs(s.EqPreampDb) > 0.1f && !s.EqEnabled)
            {
                s.EqEnabled = true;
                eqToggle.SetChecked(true, animate: true);
            }
            s.MarkDirty();
            AppController.Current.Engine.ApplySettings();
            RedrawEq10Plot();
        };
        eqTop.Children.Add(eqCombo);
        eqTop.Children.Add(preampLbl);
        eqTop.Children.Add(preampSl);
        eqTop.Children.Add(autoHrLbl);
        eqPanel.Children.Add(eqTop);

        var eqGrid = new Grid { Height = 124 };
        for (int i = 0; i < 10; i++) eqGrid.ColumnDefinitions.Add(new ColumnDefinition());
        for (int i = 0; i < 10; i++)
        {
            int band = i;
            var col = new StackPanel { HorizontalAlignment = HorizontalAlignment.Center };
            var valTxt = new TextBlock
            {
                Text = $"{s.EqGains[band]:+0;-0;0}",
                FontSize = 9.5,
                HorizontalAlignment = HorizontalAlignment.Center,
                Margin = new Thickness(0, 0, 0, 3)
            }.Font("FontMono").Fg("FgTertiary");
            bandValLabels[band] = valTxt;
            var sl = new Slider { Orientation = Orientation.Vertical, Minimum = -12, Maximum = 12, Height = 82, Value = s.EqGains[band], ToolTip = $"{s.EqGains[band]:+0.0;-0.0;0.0} dB" };
            sl.ValueChanged += (_, e) =>
            {
                s.EqGains[band] = (float)e.NewValue;
                valTxt.Text = $"{s.EqGains[band]:+0;-0;0}";
                sl.ToolTip = $"{s.EqGains[band]:+0.0;-0.0;0.0} dB";
                if (!updatingEqFromPreset)
                {
                    s.EqPreset = "custom";
                    updatingEqFromPreset = true;
                    eqCombo.SelectedItem = "Custom";
                    updatingEqFromPreset = false;
                    if (!s.EqEnabled)
                    {
                        s.EqEnabled = true;
                        eqToggle.SetChecked(true, animate: true);
                    }
                }
                s.MarkDirty();
                AppController.Current.Engine.ApplySettings();
                RedrawEq10Plot();
            };
            eqSliders[band] = sl;
            col.Children.Add(valTxt);
            col.Children.Add(sl);
            col.Children.Add(new TextBlock
            {
                Text = Equalizer10Band.BandsHz[band] >= 1000 ? $"{Equalizer10Band.BandsHz[band] / 1000}k" : $"{Equalizer10Band.BandsHz[band]}",
                FontSize = 10,
                HorizontalAlignment = HorizontalAlignment.Center,
                Margin = new Thickness(0, 3, 0, 0)
            }.Font("FontMono").Fg("FgTertiary"));
            Grid.SetColumn(col, i);
            eqGrid.Children.Add(col);
        }
        eqCombo.SelectionChanged += (_, _) =>
        {
            if (updatingEqFromPreset) return;
            var pk = eqCombo.SelectedItem?.ToString();
            if (!string.IsNullOrEmpty(pk) && Equalizer10Band.Presets.TryGetValue(pk, out var arr))
            {
                updatingEqFromPreset = true;
                try
                {
                    s.EqPreset = pk;
                    if (pk != "flat" && !s.EqEnabled)
                    {
                        s.EqEnabled = true;
                        eqToggle.SetChecked(true, animate: true);
                    }
                    for (int i = 0; i < 10; i++)
                    {
                        s.EqGains[i] = arr[i];
                        eqSliders[i].Value = arr[i];
                        bandValLabels[i].Text = $"{arr[i]:+0;-0;0}";
                    }
                }
                finally { updatingEqFromPreset = false; }
                s.MarkDirty();
                AppController.Current.Engine.ApplySettings();
                RedrawEq10Plot();
            }
        };
        eqPanel.Children.Add(eqGrid);
        RedrawEq10Plot();
        eqPanel.Children.Add(eqPlotBorder);
        var eqWrap = new Border { BorderThickness = new Thickness(0, 0, 0, 1), Child = eqPanel }.Border("HairSubtle");
        c.BodyPanel.Children.Add(eqWrap);
        c.Rows.Add(new SettingsRowEntry { Container = eqWrap, SearchIndex = "equalizer eq preamp sliders bands" });

        var hpWrap = new StackPanel { Orientation = Orientation.Horizontal };
        hpCombo = new ComboBox { Width = 220, Margin = new Thickness(0, 0, 8, 0) };
        hpCombo.Items.Add("None (Flat)");
        foreach (var hp in allProfiles) hpCombo.Items.Add(hp.Name);
        SyncHeadphoneForActiveDevice();

        var peqCurveCanvas = new Canvas { Width = 540, Height = 58, ClipToBounds = true };
        var peqCurveBorder = new Border
        {
            Height = 70,
            Padding = new Thickness(6),
            Margin = new Thickness(0, 6, 0, 8),
            CornerRadius = new CornerRadius(8),
            BorderThickness = new Thickness(1),
            Child = peqCurveCanvas
        }.Bg("BgSurface").Border("HairSubtle");

        void RedrawPeqPlot()
        {
            peqCurveCanvas.Children.Clear();
            var dk = string.IsNullOrEmpty(s.OutputDeviceId) ? "default" : s.OutputDeviceId;
            s.DeviceEqProfiles.TryGetValue(dk, out var activeName);
            var activeProf = string.IsNullOrEmpty(activeName) ? null : PeqProfile.GetAllProfiles().FirstOrDefault(p => p.Name == activeName);
            if (activeProf == null || activeProf.Bands.Count == 0)
            {
                peqCurveBorder.Visibility = Visibility.Collapsed;
                return;
            }
            peqCurveBorder.Visibility = Visibility.Visible;
            double w = 540, h = 58;
            var proc = new ParametricEqProcessor();
            proc.SetProfile(activeProf, 48000);

            var zeroLine = new System.Windows.Shapes.Line { X1 = 0, X2 = w, Y1 = h * 0.5, Y2 = h * 0.5, StrokeThickness = 1, Opacity = 0.3 };
            zeroLine.SetResourceReference(System.Windows.Shapes.Shape.StrokeProperty, "FgTertiary");
            peqCurveCanvas.Children.Add(zeroLine);

            var poly = new System.Windows.Shapes.Polyline { StrokeThickness = 1.8 };
            poly.SetResourceReference(System.Windows.Shapes.Shape.StrokeProperty, "AccentBrush");
            const int pts = 96;
            for (int i = 0; i <= pts; i++)
            {
                double f = 20.0 * Math.Pow(1000.0, (double)i / pts);
                double db = Math.Clamp(proc.EvaluateResponseDb(f), -14.0, 14.0);
                double x = i * w / pts;
                double y = h * 0.5 - (db / 14.0) * (h * 0.44);
                poly.Points.Add(new Point(x, y));
            }
            peqCurveCanvas.Children.Add(poly);
        }
        RedrawPeqPlot();

        hpCombo.SelectionChanged += (_, _) =>
        {
            if (syncingDeviceEq) return;
            var dk = string.IsNullOrEmpty(s.OutputDeviceId) ? "default" : s.OutputDeviceId;
            var chosen = hpCombo.SelectedIndex == 0 ? "" : (hpCombo.SelectedItem?.ToString() ?? "");
            AutoEqCatalogService.Current.BindProfileToDevice(dk, chosen);
            AppController.Current.Engine.ApplySettings();
            RedrawPeqPlot();
        };

        var browseAutoEqBtn = SettingsControls.CreateCtaButton("Browse ~8,800...", null, false, () =>
        {
            TrackMetadataModals.ShowAutoEqBrowserDialog(Application.Current.MainWindow, prof =>
            {
                var dk = string.IsNullOrEmpty(s.OutputDeviceId) ? "default" : s.OutputDeviceId;
                AutoEqCatalogService.Current.BindProfileToDevice(dk, prof.Name);
                AppController.Current.Engine.ApplySettings();
                AppController.Current.Toast($"Applied AutoEq '{prof.Name}'");
                rebuild();
            });
        });
        browseAutoEqBtn.Margin = new Thickness(0, 0, 8, 0);

        var impApoBtn = SettingsControls.CreateCtaButton("Import APO...", null, false, () =>
        {
            var dlg = new OpenFileDialog { Filter = "Equalizer APO AutoEq|*.txt" };
            if (dlg.ShowDialog() == true)
            {
                var prof = PeqProfile.ImportApoFile(dlg.FileName);
                if (prof != null)
                {
                    var dk = string.IsNullOrEmpty(s.OutputDeviceId) ? "default" : s.OutputDeviceId;
                    AutoEqCatalogService.Current.BindProfileToDevice(dk, prof.Name);
                    AppController.Current.Engine.ApplySettings();
                    AppController.Current.Toast($"Imported AutoEq '{prof.Name}'");
                    rebuild();
                }
            }
        });
        hpWrap.Children.Add(hpCombo);
        hpWrap.Children.Add(browseAutoEqBtn);
        hpWrap.Children.Add(impApoBtn);
        SettingsControls.AddSettingRow(c, "Headphone correction (AutoEq)",
            "Per-device parametric EQ calibration profiles (biquad cascade + auto headroom).", hpWrap, false);
        c.BodyPanel.Children.Add(peqCurveBorder);
        c.Rows.Add(new SettingsRowEntry { Container = peqCurveBorder, SearchIndex = "headphone autoeq parametric eq curve plot" });
    }

    private static Action BuildAppearanceSection(SettingsCardEntry c, ToggleAdder toggle, Action rebuild)
    {
        var s = AppSettings.Current;
        bool syncing = false;

        ComboBox? themeCombo = null;
        AnimatedSegmentedControl? modeSeg = null;
        AnimatedSegmentedControl? accSeg = null;
        AccentSwatchesControl? swatches = null;
        AnimatedSegmentedControl? zoomSeg = null;
        AnimatedToggleSwitch? compactToggle = null;

        int ModeIndex() => s.Theme switch
        {
            OmniTune.Core.ThemeMode.Light => 1,
            OmniTune.Core.ThemeMode.System => 2,
            _ => 0
        };

        void SyncThemePresetSelection()
        {
            if (themeCombo == null) return;
            syncing = true;
            string activeId = ThemeManager.Instance.CurrentPalette.Id;
            int idx = ThemeManager.Instance.AllThemes.FindIndex(t => t.Id == activeId);
            if (idx < 0)
            {
                string pref = ThemeManager.Instance.CurrentPalette.IsLight ? s.ThemeLight : s.ThemeDark;
                idx = ThemeManager.Instance.AllThemes.FindIndex(t => t.Id == pref);
            }
            themeCombo.SelectedIndex = Math.Max(0, idx);
            syncing = false;
        }

        modeSeg = SettingsControls.CreateSegmentedControl(
        [
            ("Dark", () =>
            {
                if (syncing) return;
                s.Theme = OmniTune.Core.ThemeMode.Dark;
                s.MarkDirty();
                ThemeManager.Instance.ApplyCurrentSettings(animateAccent: true);
                SyncThemePresetSelection();
            }),
            ("Light", () =>
            {
                if (syncing) return;
                s.Theme = OmniTune.Core.ThemeMode.Light;
                s.MarkDirty();
                ThemeManager.Instance.ApplyCurrentSettings(animateAccent: true);
                SyncThemePresetSelection();
            }),
            ("System", () =>
            {
                if (syncing) return;
                s.Theme = OmniTune.Core.ThemeMode.System;
                s.MarkDirty();
                ThemeManager.Instance.ApplyCurrentSettings(animateAccent: true);
                SyncThemePresetSelection();
            })
        ], ModeIndex());
        SettingsControls.AddSettingRow(c, "Theme mode", "Choose Dark, Light, or follow Windows.", modeSeg);

        themeCombo = new ComboBox { Width = 240 };
        foreach (var th in ThemeManager.Instance.AllThemes)
            themeCombo.Items.Add(new ComboBoxItem { Content = $"{th.Name} ({(th.IsLight ? "Light" : "Dark")})", Tag = th });
        SyncThemePresetSelection();
        themeCombo.SelectionChanged += (_, _) =>
        {
            if (syncing) return;
            if (themeCombo.SelectedItem is ComboBoxItem ci && ci.Tag is ThemePalette tp)
            {
                s.Theme = tp.IsLight ? OmniTune.Core.ThemeMode.Light : OmniTune.Core.ThemeMode.Dark;
                if (tp.IsLight) s.ThemeLight = tp.Id; else s.ThemeDark = tp.Id;
                s.MarkDirty();
                ThemeManager.Instance.ApplyCurrentSettings(animateAccent: true);
                syncing = true;
                modeSeg?.SetIndex(tp.IsLight ? 1 : 0, animate: true);
                syncing = false;
            }
        };
        SettingsControls.AddSettingRow(c, "Theme preset", "Built-in and imported color themes.", themeCombo);

        SettingsControls.AddSettingRow(c, "Theme gallery & custom studio",
            "Preview themes visually, import JSON presets, or create your own 5-color WCAG-verified theme.",
            ThemeStudioDialogs.BuildThemeGallery(rebuild));

        int accIdx = s.AccentMode == AccentMode.Dynamic ? 0 : s.AccentMode == AccentMode.Theme ? 1 : 2;
        accSeg = SettingsControls.CreateSegmentedControl(
        [
            ("Follow cover", () =>
            {
                s.AccentMode = AccentMode.Dynamic;
                s.MarkDirty();
                ThemeManager.Instance.ApplyCurrentSettings(true);
                swatches?.SyncSelection(false, s.FixedAccent, true);
            }),
            ("Theme", () =>
            {
                s.AccentMode = AccentMode.Theme;
                s.MarkDirty();
                ThemeManager.Instance.ApplyCurrentSettings(true);
                swatches?.SyncSelection(false, s.FixedAccent, true);
            }),
            ("Fixed", () =>
            {
                s.AccentMode = AccentMode.Fixed;
                s.MarkDirty();
                ThemeManager.Instance.ApplyCurrentSettings(true);
                swatches?.SyncSelection(true, s.FixedAccent, true);
            })
        ], accIdx);
        SettingsControls.AddSettingRow(c, "Accent color",
            "Follow album art dynamically, use the theme's accent, or pick a fixed highlight color.",
            accSeg);

        swatches = SettingsControls.CreateAccentSwatches(
            SwatchHexes,
            () => (s.AccentMode == AccentMode.Fixed, s.FixedAccent),
            hex =>
            {
                s.FixedAccent = hex;
                s.AccentMode = AccentMode.Fixed;
                s.MarkDirty();
                accSeg?.SetIndex(2, animate: true);
                ThemeManager.Instance.ApplyCurrentSettings(true);
            });
        var swatchRowPanel = new StackPanel { Orientation = Orientation.Horizontal };
        swatchRowPanel.Children.Add(swatches);
        var customColorBtn = SettingsControls.CreateCtaButton("Custom...", "palette", false, () =>
        {
            var cur = RgbaColor.Parse(string.IsNullOrWhiteSpace(s.FixedAccent) ? "#7C5CFF" : s.FixedAccent);
            ThemeStudioDialogs.ShowColorPickerDialog(Application.Current.MainWindow, "Custom Accent Color", cur, ThemeManager.Instance.CurrentPalette.BgBase, chosen =>
            {
                s.FixedAccent = chosen.ToHex();
                s.AccentMode = AccentMode.Fixed;
                s.MarkDirty();
                accSeg?.SetIndex(2, animate: true);
                swatches?.SyncSelection(true, s.FixedAccent, true);
                ThemeManager.Instance.ApplyCurrentSettings(true);
            });
        });
        customColorBtn.Margin = new Thickness(10, 0, 0, 0);
        swatchRowPanel.Children.Add(customColorBtn);
        SettingsControls.AddSettingRow(c, "Custom accent swatch",
            "Pick a signature accent color (switches Accent Color to Fixed).",
            swatchRowPanel);

        int cIdx = s.CornerStyle == "sharp" ? 0 : s.CornerStyle == "round" ? 2 : 1;
        SettingsControls.AddSettingRow(c, "Corners", "Geometry across cards, album covers, and surfaces.",
            SettingsControls.CreateSegmentedControl(
            [
                ("Sharp", () => { s.CornerStyle = "sharp"; s.MarkDirty(); ThemeManager.Instance.ApplyCurrentSettings(false); }),
                ("Default", () => { s.CornerStyle = "default"; s.MarkDirty(); ThemeManager.Instance.ApplyCurrentSettings(false); }),
                ("Round", () => { s.CornerStyle = "round"; s.MarkDirty(); ThemeManager.Instance.ApplyCurrentSettings(false); })
            ], cIdx));

        var fontCombo = new ComboBox { Width = 230 };
        fontCombo.Items.Add(new ComboBoxItem { Content = "Bricolage Grotesque (Default)", Tag = "" });
        foreach (var ff in Fonts.SystemFontFamilies.OrderBy(f => f.Source).Take(50))
            fontCombo.Items.Add(new ComboBoxItem { Content = ff.Source, Tag = ff.Source });
        fontCombo.SelectedIndex = string.IsNullOrWhiteSpace(s.UiFont) ? 0
            : Math.Max(0, Enumerable.Range(0, fontCombo.Items.Count).FirstOrDefault(i => ((ComboBoxItem)fontCombo.Items[i]).Tag?.ToString()?.Equals(s.UiFont, StringComparison.OrdinalIgnoreCase) == true));
        fontCombo.SelectionChanged += (_, _) =>
        {
            if (fontCombo.SelectedItem is ComboBoxItem ci)
            {
                s.UiFont = ci.Tag?.ToString() ?? "";
                s.MarkDirty();
                ThemeManager.Instance.ApplyCurrentSettings(false);
            }
        };
        var fontRowPanel = new StackPanel { Orientation = Orientation.Horizontal };
        fontRowPanel.Children.Add(fontCombo);
        var browseFontBtn = SettingsControls.CreateCtaButton("Browse...", "search", false, () =>
        {
            ThemeStudioDialogs.ShowFontBrowserDialog(Application.Current.MainWindow, rebuild);
        });
        browseFontBtn.Margin = new Thickness(8, 0, 0, 0);
        fontRowPanel.Children.Add(browseFontBtn);
        SettingsControls.AddSettingRow(c, "Font", "Display typeface used throughout OmniTune.", fontRowPanel);

        var langCombo = new ComboBox { Width = 230 };
        var sysName = I18n.SupportedLanguages.FirstOrDefault(l => l.Code == I18n.ResolveSystemLanguage()).Name ?? "English";
        langCombo.Items.Add(new ComboBoxItem { Content = $"{I18n.Tr("System")} ({sysName})", Tag = "" });
        foreach (var (code, name) in I18n.SupportedLanguages)
            langCombo.Items.Add(new ComboBoxItem { Content = name, Tag = code });

        int selLangIdx = 0;
        if (!string.IsNullOrWhiteSpace(s.Language))
        {
            int foundIdx = Array.FindIndex(I18n.SupportedLanguages, l => l.Code == s.Language);
            if (foundIdx >= 0) selLangIdx = foundIdx + 1;
        }
        langCombo.SelectedIndex = selLangIdx;
        langCombo.SelectionChanged += (_, _) =>
        {
            if (langCombo.SelectedItem is ComboBoxItem ci)
            {
                s.Language = ci.Tag?.ToString() ?? "";
                s.MarkDirty();
                I18n.Load(s.Language);
                AppController.Current.Toast($"{I18n.Tr("Language")}: {ci.Content}");
                rebuild();
            }
        };
        SettingsControls.AddSettingRow(c, "Language",
            "Interface language (11 languages supported · System follows Windows).", langCombo);

        int[] zooms = [80, 90, 100, 110, 125, 150];
        zoomSeg = SettingsControls.CreateSegmentedControl(
            zooms.Select(z => ($"{z}%", (Action)(() => { s.UiZoom = z; s.MarkDirty(); (Application.Current.MainWindow as MainWindow)?.ApplyUiZoom(); }))).ToList(),
            Math.Max(0, Array.IndexOf(zooms, s.UiZoom)));
        SettingsControls.AddSettingRow(c, "UI scale", "Adjust overall interface magnification.", zoomSeg);

        toggle(c, "Film grain texture", "Subtle 4% film grain overlay across dark surfaces.", s.Grain, v => { s.Grain = v; ThemeManager.Instance.ApplyCurrentSettings(false); });
        compactToggle = toggle(c, "Compact lists", "Tighter row spacing in playlists, albums, and Local Files.", s.CompactLists, v => s.CompactLists = v);
        toggle(c, "Page transitions", "Slide and fade softly between pages and shared views.", s.PageTransitions, v => s.PageTransitions = v);
        toggle(c, "Reduce motion", "Page transitions and micro-animations complete immediately.", s.ReduceMotion, v => { s.ReduceMotion = v; ThemeManager.Instance.ApplyCurrentSettings(false); });
        toggle(c, "Windows 11 Mica backdrop", "Subtle translucent desktop tinting behind the main window.", s.MicaBackdrop,
            v => { s.MicaBackdrop = v; ThemeManager.ApplyWindowChromeAttributes(Application.Current.MainWindow, ThemeManager.Instance.CurrentPalette.IsLight, v); }, false);

        return () =>
        {
            syncing = true;
            modeSeg?.SetIndex(ModeIndex(), animate: true);
            SyncThemePresetSelection();
            accSeg?.SetIndex(s.AccentMode == AccentMode.Dynamic ? 0 : s.AccentMode == AccentMode.Theme ? 1 : 2, animate: true);
            swatches?.SyncSelection(s.AccentMode == AccentMode.Fixed, s.FixedAccent, animate: true);
            int zIdx = Array.IndexOf(zooms, s.UiZoom);
            if (zIdx >= 0) zoomSeg?.SetIndex(zIdx, animate: true);
            compactToggle?.SetChecked(s.CompactLists, animate: true);
            syncing = false;
        };
    }

    private static void BuildWindowSection(SettingsCardEntry c, ToggleAdder toggle)
    {
        var s = AppSettings.Current;
        toggle(c, "Close to system tray",
            "Closing the window keeps OmniTune playing in the notification area. Right-click the tray icon and choose Exit to quit.",
            s.CloseToTray, v => s.CloseToTray = v);

        toggle(c, "Monochrome tray icon",
            "Matches Windows' own notification area icons (white on dark taskbar, dark on light taskbar).",
            s.TrayIconMono, v => { s.TrayIconMono = v; (Application.Current.MainWindow as MainWindow)?.GetShell()?.RefreshTrayIcon(); });

        SettingsControls.AddSettingRow(c, "Mini player",
            "Small always-on-top window while the main window hides. Click expand to restore anytime.",
            SettingsControls.CreateCtaButton("Open", "mini-player", false, () =>
            {
                if (Application.Current.MainWindow is MainWindow mw) mw.OpenMiniPlayerFromSettings();
            }));

        toggle(c, "Show progress in taskbar",
            "Display playback progress directly on the OmniTune taskbar button.",
            s.TaskbarProgress, v => s.TaskbarProgress = v);

        toggle(c, "Song-change notifications",
            "Show a silent Windows notification when tracks change while OmniTune is not in view.",
            s.SongNotifications, v => s.SongNotifications = v);

        toggle(c, "Start with Windows",
            "Launch OmniTune automatically when you sign in to Windows.",
            s.StartWithWindows, v => { s.StartWithWindows = v; WindowsShellService.SetStartWithWindows(v); });

        toggle(c, "Start minimized to tray",
            "Start hidden in the system tray when launched via Windows autostart (--autostart).",
            s.StartInTray, v => s.StartInTray = v, false);
    }

    private static void BuildKeyboardSection(SettingsCardEntry c)
    {
        var s = AppSettings.Current;
        var shell = (Application.Current.MainWindow as MainWindow)?.GetShell();
        var refreshers = new List<Action>();
        Action? stopActiveRecording = null;

        void RefreshAll()
        {
            foreach (var r in refreshers) r();
        }

        SettingsControls.AddSettingRow(
            c,
            "Reset all shortcuts",
            "Click any shortcut pill and press a key combination. Press Esc to cancel, or Backspace / Delete to unbind.",
            SettingsControls.CreateCtaButton("Reset all", "refresh", false, () =>
            {
                stopActiveRecording?.Invoke();
                IsRecordingShortcut = false;
                ShortcutsService.ResetAll(s.Shortcuts);
                s.MarkDirty();
                shell?.ApplyGlobalHotkeys();
                RefreshAll();
                AppController.Current.Toast("Shortcuts reset to defaults");
            }));

        void AddGroup(string title, ShortcutCategory? cat, bool globalGroup, bool isLastGroup)
        {
            SettingsControls.AddSubheader(c, title);
            var actions = ShortcutsService.Actions
                .Where(a => globalGroup ? a.SupportsGlobal : (a.Category == cat && a.SupportsInApp))
                .ToList();

            for (int i = 0; i < actions.Count; i++)
            {
                var action = actions[i];
                bool isLastRow = isLastGroup && i + 1 == actions.Count;
                bool recording = false;
                bool hovered = false;

                var rightPanel = new StackPanel
                {
                    Orientation = Orientation.Horizontal,
                    VerticalAlignment = VerticalAlignment.Center
                };

                var resetBtn = new Button
                {
                    Width = 28,
                    Height = 28,
                    Padding = new Thickness(0),
                    Margin = new Thickness(0, 0, 8, 0),
                    ToolTip = globalGroup ? "Clear" : "Reset to default",
                    Content = new SvgIcon
                    {
                        IconName = globalGroup ? "close" : "refresh",
                        IconSize = 14,
                        Width = 14,
                        Height = 14
                    }
                };
                resetBtn.SetResourceReference(FrameworkElement.StyleProperty, "GhostButton");
                rightPanel.Children.Add(resetBtn);

                var pillText = new TextBlock
                {
                    FontSize = 12,
                    FontWeight = FontWeights.SemiBold,
                    HorizontalAlignment = HorizontalAlignment.Center,
                    VerticalAlignment = VerticalAlignment.Center
                }.Font("FontMono");
                var pill = new Border
                {
                    MinWidth = 104,
                    Height = 30,
                    Padding = new Thickness(12, 0, 12, 0),
                    BorderThickness = new Thickness(1),
                    Cursor = Cursors.Hand,
                    Focusable = true,
                    FocusVisualStyle = null,
                    Child = pillText
                }.Radius("RadiusTile");
                rightPanel.Children.Add(pill);

                var rowWrap = SettingsControls.AddSettingRow(
                    c,
                    action.Label,
                    globalGroup ? "Global hotkey (works while OmniTune is in the background)" : "",
                    rightPanel,
                    !isLastRow);

                TextBlock? failedTxt = null;
                if (globalGroup && rowWrap.Child is Grid rowGrid && rowGrid.Children.Count > 0 && rowGrid.Children[0] is StackPanel leftPanel)
                {
                    failedTxt = new TextBlock
                    {
                        Text = "Used by another app",
                        FontSize = 11.5,
                        FontWeight = FontWeights.SemiBold,
                        Margin = new Thickness(0, 3, 0, 0),
                        Visibility = Visibility.Collapsed
                    }.Font("FontDisplay").Fg("StatusError");
                    leftPanel.Children.Add(failedTxt);
                }

                var rowEntry = c.Rows[^1];

                void UpdateRowState()
                {
                    var binding = ShortcutsService.GetBinding(s.Shortcuts, action.Id, globalGroup);
                    var display = ShortcutsService.Display(binding);
                    bool unbound = string.IsNullOrEmpty(display);

                    if (recording)
                    {
                        pillText.Text = "Press keys...";
                        pillText.Fg("AccentBase");
                        pill.Bg("AccentTint12").Border("AccentBase");
                    }
                    else
                    {
                        pillText.Text = unbound ? "Unbound" : display;
                        pillText.Fg(unbound ? "FgTertiary" : "FgPrimary");
                        pill.Bg(hovered ? "OverlayHover" : "BgSunken").Border(hovered ? "HairStrong" : "HairControl");
                    }

                    resetBtn.Visibility = ShortcutsService.IsDefault(s.Shortcuts, action.Id, globalGroup)
                        ? Visibility.Collapsed
                        : Visibility.Visible;

                    if (failedTxt != null)
                    {
                        bool failed = !unbound && shell != null && shell.FailedGlobalHotkeys.Contains(action.Id);
                        failedTxt.Visibility = failed ? Visibility.Visible : Visibility.Collapsed;
                    }

                    rowEntry.SearchIndex = $"{action.Label} {title} {binding} {display}".ToLowerInvariant();
                }

                void StopRecording()
                {
                    if (!recording) return;
                    recording = false;
                    IsRecordingShortcut = false;
                    if (stopActiveRecording == StopRecording) stopActiveRecording = null;
                    UpdateRowState();
                }

                pill.MouseEnter += (_, _) => { hovered = true; if (!recording) UpdateRowState(); };
                pill.MouseLeave += (_, _) => { hovered = false; if (!recording) UpdateRowState(); };

                pill.MouseLeftButtonDown += (_, e) =>
                {
                    e.Handled = true;
                    if (recording)
                    {
                        StopRecording();
                        return;
                    }
                    stopActiveRecording?.Invoke();
                    recording = true;
                    IsRecordingShortcut = true;
                    stopActiveRecording = StopRecording;
                    pill.Focus();
                    Keyboard.Focus(pill);
                    UpdateRowState();
                };

                pill.LostKeyboardFocus += (_, _) => StopRecording();

                pill.PreviewKeyDown += (_, e) =>
                {
                    if (!recording) return;
                    e.Handled = true;

                    Key rawKey = e.Key == Key.System ? e.SystemKey : e.Key;
                    if (rawKey == Key.Escape)
                    {
                        StopRecording();
                        return;
                    }

                    if (Keyboard.Modifiers == ModifierKeys.None && rawKey is Key.Back or Key.Delete)
                    {
                        ShortcutsService.Assign(s.Shortcuts, action.Id, globalGroup, "");
                        s.MarkDirty();
                        if (globalGroup) shell?.ApplyGlobalHotkeys();
                        StopRecording();
                        RefreshAll();
                        return;
                    }

                    if (!MainWindow.TryBuildComboFromKeyEvent(e, out var combo))
                        return;

                    var prob = ShortcutsService.Check(combo, globalGroup);
                    if (prob != ShortcutProblem.None)
                    {
                        StopRecording();
                        AppController.Current.Toast(ShortcutsService.ProblemText(prob));
                        return;
                    }

                    string formatted = ShortcutsService.Format(combo);
                    var displaced = ShortcutsService.Assign(s.Shortcuts, action.Id, globalGroup, formatted);
                    s.MarkDirty();
                    if (globalGroup) shell?.ApplyGlobalHotkeys();
                    StopRecording();
                    RefreshAll();

                    if (displaced.Count > 0)
                    {
                        var displacedName = ShortcutsService.Find(displaced[0])?.Label ?? displaced[0];
                        AppController.Current.Toast($"Removed {ShortcutsService.Display(formatted)} from {displacedName}");
                    }
                };

                resetBtn.Click += (_, _) =>
                {
                    stopActiveRecording?.Invoke();
                    ShortcutsService.Reset(s.Shortcuts, action.Id, globalGroup);
                    s.MarkDirty();
                    if (globalGroup) shell?.ApplyGlobalHotkeys();
                    RefreshAll();
                };

                refreshers.Add(UpdateRowState);
                UpdateRowState();
            }
        }

        AddGroup("Playback", ShortcutCategory.Playback, globalGroup: false, isLastGroup: false);
        AddGroup("Navigation", ShortcutCategory.Navigation, globalGroup: false, isLastGroup: false);
        AddGroup("View", ShortcutCategory.View, globalGroup: false, isLastGroup: false);
        AddGroup("Global shortcuts", null, globalGroup: true, isLastGroup: true);
    }

    private static void BuildDownloadsSection(SettingsCardEntry c, ToggleAdder toggle, Action rebuild)
    {
        var s = AppSettings.Current;
        int curKbps = s.DownloadMp3Kbps == 0 ? 3 : s.DownloadMp3Kbps >= 320 ? 0 : s.DownloadMp3Kbps >= 256 ? 1 : 2;
        SettingsControls.AddSettingRow(c, "Download quality",
            "Tracks are saved with full cover art and ID3 tags in Artist/Album folders.",
            SettingsControls.CreateSegmentedControl(
            [
                ("MP3 320", () => { s.DownloadMp3Kbps = 320; s.MarkDirty(); }),
                ("256", () => { s.DownloadMp3Kbps = 256; s.MarkDirty(); }),
                ("192", () => { s.DownloadMp3Kbps = 192; s.MarkDirty(); }),
                ("Original", () => { s.DownloadMp3Kbps = 0; s.MarkDirty(); })
            ], curKbps));

        toggle(c, "Embed lyrics in downloads",
            "Write lyrics into ID3 tags and create a sidecar .lrc file next to downloaded audio.",
            s.LyricsInDownloads, v => s.LyricsInDownloads = v);

        var dlDirBtnRow = new StackPanel { Orientation = Orientation.Horizontal };
        dlDirBtnRow.Children.Add(SettingsControls.CreateCtaButton("Choose...", "folder", false, () =>
        {
            var dlg = new OpenFolderDialog { Title = "Select Offline Downloads Folder" };
            if (dlg.ShowDialog() == true)
            {
                s.DownloadsDir = dlg.FolderName;
                s.MarkDirty();
                rebuild();
            }
        }));
        var openDl = SettingsControls.CreateCtaButton("Open folder", null, false, () =>
        {
            var root = string.IsNullOrEmpty(s.DownloadsDir) ? AppPaths.DefaultDownloadsDir : s.DownloadsDir;
            Directory.CreateDirectory(root);
            Process.Start(new ProcessStartInfo(root) { UseShellExecute = true });
        });
        openDl.Margin = new Thickness(8, 0, 0, 0);
        dlDirBtnRow.Children.Add(openDl);
        var activeDlPath = string.IsNullOrEmpty(s.DownloadsDir) ? AppPaths.DefaultDownloadsDir : s.DownloadsDir;
        SettingsControls.AddSettingRow(c, "Downloads folder", activeDlPath, dlDirBtnRow);

        toggle(c, "Pause offline sync", "Temporarily pause automatic syncing for synced playlists and albums.", s.SyncPaused, v => s.SyncPaused = v);
        toggle(c, "Sync on metered connections", "Allow automatic offline sync downloads on metered Wi-Fi or cellular connections.", s.SyncOnMetered, v => s.SyncOnMetered = v);
        toggle(c, "Remove dropped songs", "Delete downloaded files when songs are removed from a synced collection.", s.SyncRemoveDropped, v => s.SyncRemoveDropped = v);

        int[] caps = [0, 2, 5, 10, 25];
        int capIdx = Math.Max(0, Array.IndexOf(caps, s.SyncCapGb));
        SettingsControls.AddSettingRow(c, "Offline storage limit", "Maximum disk space automatic sync may occupy.",
            SettingsControls.CreateSegmentedControl(
                caps.Select(gb => ((gb == 0 ? "Unlimited" : $"{gb} GB"), (Action)(() => { s.SyncCapGb = gb; s.MarkDirty(); }))).ToList(), capIdx), false);
    }

    private static void BuildLocalSection(SettingsCardEntry c, ToggleAdder toggle, Action rebuild)
    {
        var s = AppSettings.Current;
        var lib = AppController.Current.LocalLibrary;

        var topBtns = new StackPanel { Orientation = Orientation.Horizontal };
        topBtns.Children.Add(SettingsControls.CreateCtaButton("Add folder", "folder", true, async () =>
        {
            var dlg = new OpenFolderDialog { Title = "Add Local Music Folder" };
            if (dlg.ShowDialog() == true && !s.LocalFolders.Contains(dlg.FolderName, StringComparer.OrdinalIgnoreCase))
            {
                s.LocalFolders.Add(dlg.FolderName);
                s.MarkDirty();
                await lib.ScanFoldersAsync();
                rebuild();
            }
        }));
        var rescanBtn = SettingsControls.CreateCtaButton("Rescan", "refresh", false, async () =>
        {
            await lib.ScanFoldersAsync();
            AppController.Current.Toast($"Scanned {lib.LocalTracks.Count} local tracks");
            rebuild();
        });
        rescanBtn.Margin = new Thickness(8, 0, 0, 0);
        topBtns.Children.Add(rescanBtn);
        SettingsControls.AddSettingRow(c, "Music folders",
            $"{lib.LocalTracks.Count} local track(s) indexed across {s.LocalFolders.Count} folder(s).", topBtns);

        foreach (var folder in s.LocalFolders.ToList())
        {
            var fCopy = folder;
            var rem = SettingsControls.CreateCtaButton("Remove", "trash", false, async () =>
            {
                s.LocalFolders.Remove(fCopy);
                s.MarkDirty();
                await lib.ScanFoldersAsync();
                rebuild();
            });
            SettingsControls.AddSettingRow(c, Path.GetFileName(fCopy) is { Length: > 0 } leaf ? leaf : fCopy, fCopy, rem);
        }

        toggle(c, "BPM & harmonic key analysis", "Compute tempo (BPM) and musical key when playing or scanning tracks.", s.BpmAnalysis, v => s.BpmAnalysis = v);
        SettingsControls.AddSettingRow(c, "Key notation", "Choose Camelot DJ wheel (8A) or standard musical notation (A min).",
            SettingsControls.CreateSegmentedControl(
            [
                ("Camelot", () => { s.KeyNotation = "camelot"; s.MarkDirty(); }),
                ("Musical", () => { s.KeyNotation = "musical"; s.MarkDirty(); })
            ], s.KeyNotation == "musical" ? 1 : 0), false);
    }

    private static void BuildStorageSection(SettingsCardEntry c, Action rebuild)
    {
        var s = AppSettings.Current;
        var lib = AppController.Current.LocalLibrary;
        var spLib = AppController.Current.SpotifySession.Library;

        SettingsControls.AddSettingRow(c, "Your library on this PC",
            $"{lib.LikedTracks.Count} liked songs, {lib.LocalPlaylists.Count} local playlists, {spLib.Albums.Count} albums, {spLib.Artists.Count} followed artists, {lib.LocalTracks.Count} local tracks.",
            SettingsControls.CreateCtaButton("Open folder", "folder", false, () => Process.Start(new ProcessStartInfo(AppPaths.BaseDir) { UseShellExecute = true })));

        int[] limits = [0, 500, 1024, 2048, 5120];
        int limIdx = 0;
        for (int i = 1; i < limits.Length; i++)
            if (Math.Abs(limits[i] - s.AudioCacheMb) < Math.Abs(limits[limIdx] - s.AudioCacheMb)) limIdx = i;
        SettingsControls.AddSettingRow(c, "Song cache limit",
            "Streamed songs cached locally start instantly offline without counting against permanent downloads.",
            SettingsControls.CreateSegmentedControl(
                limits.Select(mb => ((mb == 0 ? "Off" : mb < 1000 ? $"{mb} MB" : $"{mb / 1024} GB"), (Action)(() => { s.AudioCacheMb = mb; s.MarkDirty(); }))).ToList(), limIdx));

        var audBytes = FolderBytes(AppPaths.AudioCacheDir);
        var imgBytes = FolderBytes(AppPaths.ImageCacheDir) + FolderBytes(AppPaths.YtMusicCacheDir);
        SettingsControls.AddSettingRow(c, "Cached audio & artwork",
            $"Audio cache {FmtMb(audBytes)} · Cover & catalog cache {FmtMb(imgBytes)}.",
            SettingsControls.CreateCtaButton("Clear cache", "trash", false, () =>
            {
                long freed = 0;
                foreach (var dir in new[] { AppPaths.AudioCacheDir, AppPaths.ImageCacheDir })
                {
                    if (Directory.Exists(dir))
                        foreach (var f in Directory.GetFiles(dir))
                            try { freed += new FileInfo(f).Length; File.Delete(f); } catch { }
                }
                YtMusicClient.ClearCaches();
                AppController.Current.Toast($"Cleared {FmtMb(freed)} of cached data");
                rebuild();
            }));

        int crashCount = Directory.Exists(AppPaths.CrashesDir) ? Directory.GetFiles(AppPaths.CrashesDir).Length : 0;
        SettingsControls.AddSettingRow(c, "Crash reports",
            crashCount == 0 ? "No saved crash reports." : $"{crashCount} crash report(s) saved locally.",
            SettingsControls.CreateCtaButton("Open folder", "folder", false, () =>
            {
                Directory.CreateDirectory(AppPaths.CrashesDir);
                Process.Start(new ProcessStartInfo(AppPaths.CrashesDir) { UseShellExecute = true });
            }), false);
    }

    private static void BuildRemoteSection(SettingsCardEntry c, ToggleAdder toggle)
    {
        var s = AppSettings.Current;
        var remote = AppController.Current.PhoneRemote;

        var qrImg = new Image { Width = 128, Height = 128 };
        var qrPad = new Border
        {
            Width = 140,
            Height = 140,
            CornerRadius = new CornerRadius(10),
            Background = Brushes.White,
            Padding = new Thickness(6),
            Child = qrImg
        };
        var qrDescTb = new TextBlock();
        var liveBadge = new TextBlock { FontSize = 11, FontFamily = (FontFamily)Application.Current.Resources["FontMono"], Margin = new Thickness(0, 6, 0, 0) }
            .Fg("FgSecondary");
        var codeTb = new TextBlock { FontSize = 11.5, FontFamily = (FontFamily)Application.Current.Resources["FontMono"], Margin = new Thickness(0, 4, 0, 8) }
            .Fg("FgPrimary");

        var btnCopy = SettingsControls.CreateCtaButton("Copy link", "link", false, () =>
        {
            if (!string.IsNullOrEmpty(remote.PairUrl))
            {
                Clipboard.SetText(remote.PairUrl);
                AppController.Current.Toast("Copied phone remote link");
            }
        });
        var btnRotate = SettingsControls.CreateCtaButton("New code", "refresh", false, () =>
        {
            remote.RotateSecret();
            AppController.Current.Toast("Generated a new pairing code");
        });
        btnRotate.Margin = new Thickness(8, 0, 0, 0);

        var qrStack = new StackPanel();
        qrStack.Children.Add(qrPad);
        qrStack.Children.Add(codeTb);
        qrStack.Children.Add(liveBadge);
        var qrBtns = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Left };
        qrBtns.Children.Add(btnCopy);
        qrBtns.Children.Add(btnRotate);
        qrStack.Children.Add(qrBtns);

        Border? qrRow = null;
        Border? adapterRow = null;
        var devicesHost = new StackPanel { Margin = new Thickness(0, 2, 0, 2) };
        Border? devicesRow = null;

        void RefreshRemoteUi(bool animate)
        {
            bool running = remote.IsRunning;
            if (running)
            {
                var qrBytes = remote.GenerateQrPngBytes();
                if (qrBytes.Length > 0)
                {
                    var bi = new BitmapImage();
                    bi.BeginInit();
                    bi.CacheOption = BitmapCacheOption.OnLoad;
                    bi.StreamSource = new MemoryStream(qrBytes);
                    bi.EndInit();
                    qrImg.Source = bi;
                }
                qrDescTb.Text = $"Scan this QR code or open {remote.BaseUrl} on the same Wi-Fi network.";
                codeTb.Text = $"Code: {remote.PairCode}";
                var activeNames = remote.GetConnectedStreamNames();
                liveBadge.Text = remote.PortInUse
                    ? $"Port {remote.Port} is already in use"
                    : activeNames.Count > 0
                        ? $"Connected: {string.Join(", ", activeNames)}"
                        : "Waiting for connection · SSE stream ready";
            }
            if (qrRow != null) SettingsControls.SetRowVisible(qrRow, running, animate);
            if (adapterRow != null) SettingsControls.SetRowVisible(adapterRow, running, animate);

            // Refresh paired devices list
            devicesHost.Children.Clear();
            var devs = remote.GetPairedDevices();
            if (devs.Count == 0)
            {
                devicesHost.Children.Add(new TextBlock { Text = "No paired devices yet.", FontSize = 12 }.Fg("FgTertiary"));
            }
            else
            {
                foreach (var dev in devs)
                {
                    var captured = dev;
                    var row = new Grid { Margin = new Thickness(0, 4, 0, 4) };
                    row.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
                    row.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

                    var seen = DateTimeOffset.FromUnixTimeSeconds(dev.LastSeen).ToLocalTime().ToString("g");
                    var info = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
                    info.Children.Add(new TextBlock { Text = dev.Name, FontSize = 13, FontWeight = FontWeights.SemiBold }.Fg("FgPrimary"));
                    info.Children.Add(new TextBlock { Text = $"Last seen {seen}", FontSize = 11 }.Fg("FgTertiary"));
                    Grid.SetColumn(info, 0);

                    var revokeBtn = SettingsControls.CreateCtaButton("Revoke", "trash", false, () =>
                    {
                        remote.RevokeDevice(captured.Id);
                        AppController.Current.Toast($"Disconnected {captured.Name}");
                    });
                    Grid.SetColumn(revokeBtn, 1);

                    row.Children.Add(info);
                    row.Children.Add(revokeBtn);
                    devicesHost.Children.Add(row);
                }
            }
            if (devicesRow != null) SettingsControls.SetRowVisible(devicesRow, devs.Count > 0 || running, animate);
        }

        var remSw = SettingsControls.CreateToggleSwitch(s.RemoteEnabled, v =>
        {
            s.RemoteEnabled = v;
            s.MarkDirty();
            if (v) remote.Start(); else remote.Stop();
            RefreshRemoteUi(true);
        });
        SettingsControls.AddSettingRow(c, "Phone remote server",
            "Serve a local web controller over Wi-Fi so any phone on your network can control playback and queue.",
            remSw, true);

        qrRow = SettingsControls.AddSettingRow(c, "Pair your phone",
            $"Scan this QR code or open {remote.BaseUrl} on the same Wi-Fi network.",
            qrStack, true, qrDescTb);
        c.Rows[^1].IsConditionallyVisible = () => remote.IsRunning;

        var adapterCombo = new ComboBox { Width = 280 };
        adapterCombo.Items.Add(new ComboBoxItem { Content = "Automatic (best LAN interface)", Tag = "" });
        foreach (var ad in OmniTune.Services.Social.PhoneRemoteServer.GetLanAdapters())
        {
            string label = $"{ad.Ip} · {ad.Kind} ({ad.Name}){(ad.IsVirtual ? " [Virtual]" : "")}";
            adapterCombo.Items.Add(new ComboBoxItem { Content = label, Tag = ad.Ip });
        }
        adapterCombo.SelectedIndex = 0;
        for (int i = 0; i < adapterCombo.Items.Count; i++)
        {
            if (adapterCombo.Items[i] is ComboBoxItem ci && string.Equals(ci.Tag as string, s.RemoteAddress, StringComparison.Ordinal))
            {
                adapterCombo.SelectedIndex = i;
                break;
            }
        }
        adapterCombo.SelectionChanged += (_, _) =>
        {
            if (adapterCombo.SelectedItem is ComboBoxItem ci)
            {
                s.RemoteAddress = ci.Tag as string ?? "";
                s.MarkDirty();
                remote.RefreshLanAddress();
                RefreshRemoteUi(false);
            }
        };
        adapterRow = SettingsControls.AddSettingRow(c, "Network interface",
            "Select which local IPv4 address appears in the QR code.",
            adapterCombo, true);
        c.Rows[^1].IsConditionallyVisible = () => remote.IsRunning;

        devicesRow = SettingsControls.AddSettingRow(c, "Paired devices",
            "Phones paired to control OmniTune. Revoking immediately closes that device's remote session.",
            devicesHost, true);
        c.Rows[^1].IsConditionallyVisible = () => remote.GetPairedDevices().Count > 0 || remote.IsRunning;

        SettingsControls.AddSettingRow(c, "Port", "TCP port used by the phone remote HTTP server.",
            SettingsControls.CreateTextField(s.RemotePort.ToString(), "48484", v =>
            {
                if (int.TryParse(v, out int p) && p > 1024 && p <= 65535 && p != s.RemotePort)
                {
                    s.RemotePort = p;
                    s.MarkDirty();
                    if (remote.IsRunning)
                    {
                        remote.Stop();
                        remote.Start();
                        RefreshRemoteUi(false);
                    }
                }
            }, 120), false);

        void OnRemoteChanged() => Application.Current.Dispatcher.InvokeAsync(() => RefreshRemoteUi(false));
        remote.OnClientsChanged += OnRemoteChanged;
        c.CardBorder.Unloaded += (_, _) => remote.OnClientsChanged -= OnRemoteChanged;
        RefreshRemoteUi(false);
    }

    private static void BuildJamSection(SettingsCardEntry c)
    {
        var s = AppSettings.Current;
        SettingsControls.AddSettingRow(c, "Display name",
            "The name other listeners see in Listen Together and Blend sessions (leave blank to use your system/Spotify name).",
            SettingsControls.CreateTextField(s.JamName, Environment.UserName, v => { s.JamName = v.Trim(); s.MarkDirty(); }));
        SettingsControls.AddSettingRow(c, "MQTT broker",
            "Optional custom MQTT broker hostname for Listen Together sessions (blank uses automatic public failover).",
            SettingsControls.CreateTextField(s.JamBroker, "broker.emqx.io", v => { s.JamBroker = v.Trim(); s.MarkDirty(); }), false);
    }

    private static void BuildFiltersSection(SettingsCardEntry c, ToggleAdder toggle)
    {
        var s = AppSettings.Current;
        var cf = AppController.Current.ContentFilter;
        int aiIdx = s.AiFilter == "mark" ? 1 : s.AiFilter == "hide" ? 2 : 0;
        SettingsControls.AddSettingRow(c, "AI music filter",
            "Detect suspected AI-slop catalog entries and either mark or hide them from playlists and searches.",
            SettingsControls.CreateSegmentedControl(
            [
                ("Off", () => { s.AiFilter = "off"; s.MarkDirty(); AppController.Current.RefreshCurrentRoute(); }),
                ("Mark", () => { s.AiFilter = "mark"; s.MarkDirty(); _ = cf.RefreshIfDueAsync(); AppController.Current.RefreshCurrentRoute(); }),
                ("Hide", () => { s.AiFilter = "hide"; s.MarkDirty(); _ = cf.RefreshIfDueAsync(); AppController.Current.RefreshCurrentRoute(); })
            ], aiIdx));

        var listDesc = new TextBlock { FontSize = 12, TextWrapping = TextWrapping.Wrap }.Fg("FgSecondary");
        var btnUpdate = SettingsControls.CreateCtaButton("Update now", "refresh", false, async () =>
        {
            await cf.RefreshIfDueAsync(force: true);
            var m = cf.Meta;
            AppController.Current.Toast(string.IsNullOrEmpty(m.Error)
                ? $"Updated AI artist blocklist ({cf.EntryCount:N0} entries)"
                : $"AI list update failed: {m.Error}", !string.IsNullOrEmpty(m.Error));
            AppController.Current.RefreshCurrentRoute();
        });

        var corrHost = new StackPanel { Margin = new Thickness(0, 2, 0, 2) };
        Border? corrRow = null;

        void RefreshFilterUi()
        {
            cf.EnsureLoaded();
            var m = cf.Meta;
            int cnt = cf.EntryCount;
            if (cnt > 0)
            {
                var updated = m.FetchedAt > 0
                    ? DateTimeOffset.FromUnixTimeSeconds(m.FetchedAt).ToLocalTime().ToString("d")
                    : "cached";
                listDesc.Text = $"{cnt:N0} artists · {m.Source} · updated {updated}" +
                    (string.IsNullOrEmpty(m.Error) ? "" : $" · last error: {m.Error}");
            }
            else
            {
                listDesc.Text = cf.IsRefreshing
                    ? "Downloading community AI artist list..."
                    : (string.IsNullOrEmpty(m.Error) ? "Community AI artist list not downloaded yet." : $"Download failed: {m.Error}");
            }
            btnUpdate.IsEnabled = !cf.IsRefreshing;

            corrHost.Children.Clear();
            var corrs = cf.GetCorrections();
            foreach (var item in corrs)
            {
                var captured = item;
                var row = new Grid { Margin = new Thickness(0, 3, 0, 3) };
                row.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
                row.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

                var lbl = new TextBlock
                {
                    Text = $"{(string.IsNullOrWhiteSpace(item.Name) ? item.Id : item.Name)} · {(item.IsAi ? "Marked AI" : "Marked human")}",
                    FontSize = 12.5,
                    VerticalAlignment = VerticalAlignment.Center
                }.Fg("FgPrimary");
                Grid.SetColumn(lbl, 0);

                var clrBtn = SettingsControls.CreateCtaButton("Remove", "close", false, () =>
                {
                    cf.SetCorrection(new OmniTune.Core.Models.ArtistRef { Id = captured.Id, Name = captured.Name }, null);
                });
                Grid.SetColumn(clrBtn, 1);
                row.Children.Add(lbl);
                row.Children.Add(clrBtn);
                corrHost.Children.Add(row);
            }
            if (corrRow != null) SettingsControls.SetRowVisible(corrRow, corrs.Count > 0, false);
        }

        SettingsControls.AddSettingRow(c, "Community AI blocklist",
            "Refreshes weekly with ETag caching (CennoxX / loved.music).",
            btnUpdate, true, listDesc);

        corrRow = SettingsControls.AddSettingRow(c, "Your artist overrides",
            "Manual AI / human decisions override the community blocklist.",
            corrHost, true);
        c.Rows[^1].IsConditionallyVisible = () => cf.GetCorrections().Count > 0;

        void OnCfChanged() => Application.Current.Dispatcher.InvokeAsync(RefreshFilterUi);
        cf.OnChanged += OnCfChanged;
        c.CardBorder.Unloaded += (_, _) => cf.OnChanged -= OnCfChanged;
        RefreshFilterUi();

        toggle(c, "Skip explicit songs", "Automatically skip tracks flagged with explicit lyrics.", s.SkipExplicit, v => s.SkipExplicit = v);
        toggle(c, "Genre lookup", "Resolve artist genres via MusicBrainz & YouTube tags.", s.GenreLookup, v => s.GenreLookup = v, false);
    }

    private static void BuildBlocklistSection(SettingsCardEntry c, Action rebuild)
    {
        var p = AppController.Current.Player;
        int blockedSongs = p.BlacklistedTrackIds.Count;
        int blockedArtists = p.BlacklistedArtistIds.Count;
        int snoozed = p.SnoozedUntilUnix.Count(kv => kv.Value > DateTimeOffset.UtcNow.ToUnixTimeSeconds());

        SettingsControls.AddSettingRow(c, "Blocked songs & artists",
            $"{blockedSongs} blocked track(s) · {blockedArtists} blocked artist(s).",
            SettingsControls.CreateCtaButton("Clear blocklist", "trash", false, () =>
            {
                p.BlacklistedTrackIds.Clear();
                p.BlacklistedArtistIds.Clear();
                SafeStorage.WriteJson(AppPaths.ActiveBlacklistFile, new List<string>());
                AppController.Current.Toast("Cleared song & artist blocklist");
                rebuild();
            }));

        var snListHost = new StackPanel();
        long nowUnix = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
        var activeEntries = p.SnoozedEntries.Where(e => e.UntilUnix > nowUnix).ToList();
        if (activeEntries.Count == 0 && snoozed > 0)
        {
            foreach (var kv in p.SnoozedUntilUnix.Where(k => k.Value > nowUnix))
                activeEntries.Add(new SnoozeEntry { Id = kv.Key, Name = kv.Key, UntilUnix = kv.Value });
        }
        foreach (var entry in activeEntries.Take(20))
        {
            var eCopy = entry;
            int daysLeft = Math.Max(1, (int)Math.Ceiling((eCopy.UntilUnix - nowUnix) / 86400.0));
            var snRow = new DockPanel { Margin = new Thickness(0, 2, 0, 2) };
            var unsBtn = SettingsControls.CreateCtaButton("Unsnooze", "close", false, () =>
            {
                p.UnsnoozeTrack(eCopy.Id);
                AppController.Current.Toast($"Unsnoozed {eCopy.Name}");
                rebuild();
            });
            DockPanel.SetDock(unsBtn, Dock.Right);
            snRow.Children.Add(unsBtn);
            string artDisp = !string.IsNullOrEmpty(eCopy.ArtistLine) ? eCopy.ArtistLine : eCopy.FirstArtist;
            snRow.Children.Add(new TextBlock
            {
                Text = $"{eCopy.Name}{(string.IsNullOrEmpty(artDisp) ? "" : " — " + artDisp)} ({daysLeft}d left)",
                FontSize = 12,
                VerticalAlignment = VerticalAlignment.Center,
                TextTrimming = TextTrimming.CharacterEllipsis
            }.Fg("FgSecondary"));
            snListHost.Children.Add(snRow);
        }

        var snoozeHeadBtn = SettingsControls.CreateCtaButton("Clear snoozed", "refresh", false, () =>
        {
            p.ClearSnoozed();
            AppController.Current.Toast("Cleared snoozed tracks");
            rebuild();
        });
        SettingsControls.AddSettingRow(c, "Snoozed tracks (30 days)",
            $"{snoozed} temporarily snoozed track(s).",
            snoozeHeadBtn, activeEntries.Count > 0);
        if (activeEntries.Count > 0)
            SettingsControls.AddSettingRow(c, "Snoozed items", "Re-enable any snoozed track early.", snListHost, false);
    }

    private static void BuildAboutSection(SettingsCardEntry c, ToggleAdder toggle, Action rebuild)
    {
        var s = AppSettings.Current;
        toggle(c, "Check for updates automatically",
            "Checks GitHub Releases at most once per day.", s.UpdateCheck, v => s.UpdateCheck = v);

        var slotHost = new StackPanel();
        var subLine = new TextBlock
        {
            FontSize = 12,
            Foreground = (Brush)Application.Current.Resources["FgSecondary"],
            TextWrapping = TextWrapping.Wrap,
            Margin = new Thickness(0, 2, 0, 0)
        };
        var titleLine = new TextBlock
        {
            FontSize = 14,
            FontWeight = FontWeights.SemiBold,
            Foreground = (Brush)Application.Current.Resources["FgPrimary"]
        };
        var btnBar = new StackPanel { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Center };
        var updProg = new ProgressBar
        {
            Height = 3,
            Maximum = 1.0,
            Margin = new Thickness(0, 10, 0, 0),
            Visibility = Visibility.Collapsed
        };

        void RefreshUpdateSlot()
        {
            var st = UpdaterService.GetStateSnapshot();
            var rel = st.Release;
            btnBar.Children.Clear();

            string last = s.LastUpdateCheck > 0
                ? I18n.Tr("Son denetim: {}.", DateTimeOffset.FromUnixTimeSeconds(s.LastUpdateCheck).ToLocalTime().ToString("g"))
                : I18n.Tr("Henüz denetlenmedi.");
            string skippedNote = !string.IsNullOrEmpty(s.SkippedVersion)
                ? " · " + I18n.Tr("{} sürümü atlandı.", s.SkippedVersion)
                : "";

            if (st.Phase == UpdatePhase.Downloading && rel != null)
            {
                titleLine.Text = I18n.Tr("ShadeTube {} indiriliyor…", rel.Version);
                double doneMb = st.DoneBytes / 1_048_576.0;
                double totMb = st.TotalBytes > 0 ? st.TotalBytes / 1_048_576.0 : 0.0;
                subLine.Text = totMb > 0 ? $"{doneMb:F1} / {totMb:F1} MB" : I18n.Tr("{} indirildi…", $"{doneMb:F1} MB");
                updProg.Visibility = Visibility.Visible;
                updProg.Value = st.TotalBytes > 0 ? Math.Clamp((double)st.DoneBytes / st.TotalBytes, 0.0, 1.0) : 0.35;
                btnBar.Children.Add(SettingsControls.CreateCtaButton("Cancel", "close", false, UpdaterService.CancelActiveDownload));
                return;
            }

            updProg.Visibility = Visibility.Collapsed;
            if (st.Phase == UpdatePhase.Available && rel != null)
            {
                var asset = UpdaterService.PickAsset(rel);
                string szStr = asset != null && asset.Size > 0 ? $"{asset.Size / 1_048_576.0:F1} MB" : "";
                titleLine.Text = I18n.Tr("Yeni sürüm {} hazır", rel.Version);
                subLine.Text = $"{(string.IsNullOrEmpty(szStr) ? "" : szStr + " · ")}{I18n.Tr("İndirilen dosya doğrulanır; ShadeTube kapanıp yeni sürümle açılır, çalma sırası korunur.")}";

                if (!string.IsNullOrEmpty(rel.HtmlUrl))
                {
                    var notesBtn = SettingsControls.CreateCtaButton("Release notes", "external-link", false, () =>
                    {
                        try { Process.Start(new ProcessStartInfo(rel.HtmlUrl) { UseShellExecute = true }); } catch { }
                    });
                    notesBtn.Margin = new Thickness(0, 0, 8, 0);
                    btnBar.Children.Add(notesBtn);
                }

                var skipBtn = SettingsControls.CreateCtaButton("Skip this version", "close", false, () =>
                {
                    var v = rel.Version;
                    UpdaterService.SkipAvailableVersion();
                    AppController.Current.Toast($"Skipped OmniTune v{v}. You'll be notified on a newer release.");
                });
                skipBtn.Margin = new Thickness(0, 0, 8, 0);
                btnBar.Children.Add(skipBtn);

                if (asset != null)
                {
                    btnBar.Children.Add(SettingsControls.CreateCtaButton($"Install v{rel.Version}", "download", true, async () =>
                    {
                        try
                        {
                            var target = await UpdaterService.StartDownloadAndRestartPrepAsync();
                            AppController.Current.Toast("Update verified — relaunching...");
                            UpdaterService.LaunchUpdatedAndShutdown(target, () => Application.Current.Shutdown());
                        }
                        catch (OperationCanceledException) { AppController.Current.Toast("Update cancelled"); }
                        catch (Exception ex) { AppController.Current.Toast($"Update failed: {ex.Message}", true); }
                    }));
                }
                return;
            }

            bool busy = st.Phase == UpdatePhase.Checking;
            titleLine.Text = st.Phase switch
            {
                UpdatePhase.Checking => "Checking for updates...",
                UpdatePhase.UpToDate => $"OmniTune is up to date (v{UpdaterService.CurrentVersion})",
                UpdatePhase.NoReleases => $"No public GitHub releases found · v{UpdaterService.CurrentVersion}",
                UpdatePhase.Failed => "Update check failed",
                _ => $"OmniTune Desktop · v{UpdaterService.CurrentVersion}"
            };
            subLine.Text = st.Phase == UpdatePhase.Failed
                ? $"{st.Error} · {last}{skippedNote}"
                : $"Data directory: {AppPaths.BaseDir} · {last}{skippedNote}";

            var chkBtn = SettingsControls.CreateCtaButton(
                busy ? "Checking..." : st.Phase == UpdatePhase.Failed ? "Retry check" : "Check for updates",
                "refresh", false, async () =>
                {
                    try
                    {
                        var res = await UpdaterService.RunCheckAsync(interactive: true);
                        if (res?.Status == UpdateCheckStatus.Available && res.Release != null)
                            AppController.Current.Toast($"Update available: v{res.Release.Version}");
                        else if (res?.Status == UpdateCheckStatus.NoReleases)
                            AppController.Current.Toast("No public GitHub releases found yet.");
                        else if (res != null)
                            AppController.Current.Toast($"Up to date (v{UpdaterService.CurrentVersion})");
                    }
                    catch (Exception ex) { AppController.Current.Toast($"Update check failed: {ex.Message}", true); }
                });
            chkBtn.IsEnabled = !busy;
            btnBar.Children.Add(chkBtn);
        }

        void OnUpdChanged() => Application.Current.Dispatcher.InvokeAsync(RefreshUpdateSlot);
        UpdaterService.OnStateChanged += OnUpdChanged;
        c.CardBorder.Unloaded += (_, _) => UpdaterService.OnStateChanged -= OnUpdChanged;
        RefreshUpdateSlot();

        var updGrid = new Grid();
        updGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        updGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        var leftSp = new StackPanel { VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(0, 0, 16, 0) };
        leftSp.Children.Add(titleLine);
        leftSp.Children.Add(subLine);
        Grid.SetColumn(leftSp, 0);
        Grid.SetColumn(btnBar, 1);
        updGrid.Children.Add(leftSp);
        updGrid.Children.Add(btnBar);
        slotHost.Children.Add(updGrid);
        slotHost.Children.Add(updProg);

        var updWrap = new Border
        {
            Padding = new Thickness(0, 10, 0, 10),
            BorderBrush = (Brush)Application.Current.Resources["HairSubtle"],
            BorderThickness = new Thickness(0, 0, 0, 1),
            Child = slotHost
        };
        c.BodyPanel.Children.Add(updWrap);

        var instRow = new StackPanel { Orientation = Orientation.Horizontal };
        instRow.Children.Add(SettingsControls.CreateCtaButton(InstallerService.IsRunningInstalled() ? "Installed ✓" : "Install per-user", "download", false, () =>
        {
            try
            {
                InstallerService.InstallPerUser(createDesktopShortcut: true);
                AppController.Current.Toast("Installed OmniTune to Start Menu, Desktop & Windows Apps");
                rebuild();
            }
            catch (Exception ex) { AppController.Current.Toast($"Install failed: {ex.Message}", true); }
        }));
        if (InstallerService.IsInstalled())
        {
            var uninst = SettingsControls.CreateCtaButton("Uninstall", "trash", false, () =>
            {
                InstallerService.Uninstall(removeUserData: false);
                AppController.Current.Toast("Removed shortcuts & Windows uninstall entry");
                rebuild();
            });
            uninst.Margin = new Thickness(8, 0, 0, 0);
            instRow.Children.Add(uninst);
        }
        SettingsControls.AddSettingRow(c, "Windows installation",
            "Per-user install in %LOCALAPPDATA%\\Programs\\OmniTune with Start Menu shortcut & AUMID.", instRow, false);
    }
}
