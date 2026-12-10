using System;
using System.IO;
using System.Linq;
using System.Threading;
using System.Windows;
using OmniTune.App.Theme;
using OmniTune.App.Views;
using OmniTune.Core;
using OmniTune.Core.Storage;

namespace OmniTune.App;

public partial class App : Application
{
    private Mutex? _singleInstanceMutex;

    protected override void OnStartup(StartupEventArgs e)
    {
        base.OnStartup(e);
        if (e.Args.Contains("--uninstall", StringComparer.OrdinalIgnoreCase))
        {
            bool quiet = e.Args.Contains("--quiet", StringComparer.OrdinalIgnoreCase) ||
                         e.Args.Contains("/S", StringComparer.OrdinalIgnoreCase) ||
                         e.Args.Contains("/SILENT", StringComparer.OrdinalIgnoreCase);
            bool removeData = e.Args.Contains("--removedata", StringComparer.OrdinalIgnoreCase) ||
                              e.Args.Contains("/REMOVEDATA", StringComparer.OrdinalIgnoreCase);

            if (!quiet)
            {
                bool confirmed = false;
                var dlg = new Window
                {
                    Title = "Uninstall OmniTune",
                    Width = 430,
                    Height = 225,
                    WindowStartupLocation = WindowStartupLocation.CenterScreen,
                    ResizeMode = ResizeMode.NoResize,
                    Background = new System.Windows.Media.SolidColorBrush(System.Windows.Media.Color.FromRgb(17, 17, 20)),
                    Foreground = System.Windows.Media.Brushes.White
                };
                var panel = new System.Windows.Controls.StackPanel { Margin = new Thickness(24) };
                panel.Children.Add(new System.Windows.Controls.TextBlock
                {
                    Text = "Uninstall OmniTune?",
                    FontSize = 18,
                    FontWeight = FontWeights.Bold
                });
                panel.Children.Add(new System.Windows.Controls.TextBlock
                {
                    Text = "Application files, shortcuts, and Windows Apps registration will be removed. Downloaded music tracks remain untouched.",
                    TextWrapping = TextWrapping.Wrap,
                    Margin = new Thickness(0, 8, 0, 14),
                    Foreground = new System.Windows.Media.SolidColorBrush(System.Windows.Media.Color.FromRgb(161, 163, 170))
                });
                var chk = new System.Windows.Controls.CheckBox
                {
                    Content = "Also delete settings, cache, and Spotify session",
                    IsChecked = removeData,
                    Foreground = System.Windows.Media.Brushes.White,
                    Margin = new Thickness(0, 0, 0, 18)
                };
                panel.Children.Add(chk);
                var row = new System.Windows.Controls.StackPanel { Orientation = System.Windows.Controls.Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right };
                var cancel = new System.Windows.Controls.Button { Content = "Cancel", Width = 90, Height = 32, Margin = new Thickness(0, 0, 10, 0) };
                cancel.Click += (_, _) => dlg.Close();
                var ok = new System.Windows.Controls.Button { Content = "Uninstall", Width = 100, Height = 32 };
                ok.Click += (_, _) => { removeData = chk.IsChecked == true; confirmed = true; dlg.Close(); };
                row.Children.Add(cancel);
                row.Children.Add(ok);
                panel.Children.Add(row);
                dlg.Content = panel;
                dlg.ShowDialog();
                if (!confirmed)
                {
                    Shutdown(1602);
                    return;
                }
            }

            OmniTune.Services.Shipping.InstallerService.Uninstall(removeUserData: removeData);
            Shutdown(0);
            return;
        }

        CrashDumpService.Install();
        Services.WindowsShellService.InitializeProcessIdentity();
        if (OmniTune.Services.Shipping.UpdaterService.CleanupAfterUpdate() &&
            OmniTune.Services.Shipping.InstallerService.IsRunningInstalled() &&
            Environment.ProcessPath != null)
        {
            OmniTune.Services.Shipping.InstallerService.WriteUninstallRegistration(Environment.ProcessPath);
        }

        string? forwardArg = e.Args.FirstOrDefault(a =>
            a.StartsWith("omnitune://", StringComparison.OrdinalIgnoreCase) ||
            a.StartsWith("spotify:", StringComparison.OrdinalIgnoreCase) ||
            a.StartsWith("https://", StringComparison.OrdinalIgnoreCase));
        int cmdIdx = Array.FindIndex(e.Args, a => a.Equals("--command", StringComparison.OrdinalIgnoreCase));
        if (cmdIdx >= 0 && cmdIdx + 1 < e.Args.Length)
            forwardArg = $"--command {e.Args[cmdIdx + 1]}";

        bool isScreenshotRun = e.Args.Contains("--screenshot", StringComparer.OrdinalIgnoreCase);
        if (!isScreenshotRun)
        {
            var customData = Environment.GetEnvironmentVariable("OMNITUNE_DATA_DIR");
            var mutexName = string.IsNullOrWhiteSpace(customData)
                ? "OmniTune.SingleInstance.Mutex"
                : $"OmniTune.SingleInstance.Mutex.{customData.Trim().GetHashCode():X8}";
            _singleInstanceMutex = new Mutex(true, mutexName, out bool isFirst);
            if (!isFirst)
            {
                Services.WindowsShellService.SignalExistingInstance(forwardArg);
                Shutdown();
                return;
            }
        }

        DispatcherUnhandledException += (_, args) =>
        {
            CrashDumpService.RecordDispatcherException(args.Exception);
            args.Handled = true;
        };

        if (e.Args.Contains("--test-stream", StringComparer.OrdinalIgnoreCase))
        {
            Task.Run(RunStreamDiagnosticAsync).GetAwaiter().GetResult();
            Shutdown();
            return;
        }

        ThemeManager.Instance.Initialize();
        var main = new MainWindow();
        MainWindow = main;

        int openCardIdx = Array.FindIndex(e.Args, a => a.Equals("--open-card", StringComparison.OrdinalIgnoreCase));
        if (openCardIdx >= 0 && openCardIdx + 1 < e.Args.Length)
            SettingsPage.OpenCardForTest(e.Args[openCardIdx + 1]);

        int routeIdx = Array.FindIndex(e.Args, a => string.Equals(a, "--route", StringComparison.OrdinalIgnoreCase));
        if (routeIdx >= 0 && routeIdx + 2 < e.Args.Length &&
            Enum.TryParse<RouteKind>(e.Args[routeIdx + 1], true, out var rk))
        {
            var rId = e.Args[routeIdx + 2] == "_" ? "" : e.Args[routeIdx + 2];
            main.NavigateForTest(rk, rId, e.Args.Length > routeIdx + 3 ? e.Args[routeIdx + 3] : "");
        }
        else if (e.Args.Contains("--home", StringComparer.OrdinalIgnoreCase))
            main.DismissConnectForTest();
        else if (e.Args.Contains("--connect", StringComparer.OrdinalIgnoreCase))
            main.ShowConnectForTest();

        int shotIdx = Array.FindIndex(e.Args, a => a.Equals("--screenshot", StringComparison.OrdinalIgnoreCase));
        if (shotIdx >= 0 && shotIdx + 1 < e.Args.Length)
            main.ScheduleScreenshotAndExit(e.Args[shotIdx + 1]);

        if (!e.Args.Contains("--autostart", StringComparer.OrdinalIgnoreCase) || !AppSettings.Current.StartInTray)
            main.Show();

        if (e.Args.Contains("--updated", StringComparer.OrdinalIgnoreCase))
            Dispatcher.InvokeAsync(() => AppController.Current.Toast($"Updated to OmniTune v{OmniTune.Services.Shipping.UpdaterService.CurrentVersion}"));
        else if (e.Args.Contains("--installed", StringComparer.OrdinalIgnoreCase))
            Dispatcher.InvokeAsync(() => AppController.Current.Toast("OmniTune installed. Open from the Start menu anytime."));

        if (!string.IsNullOrEmpty(forwardArg))
            main.HandleForwardedArg(forwardArg);
    }

    protected override void OnExit(ExitEventArgs e)
    {
        OmniTune.Services.Shipping.UpdaterService.CancelActiveDownload();
        AppController.Current.Dispose();
        _singleInstanceMutex?.Dispose();
        base.OnExit(e);
    }

    private static async System.Threading.Tasks.Task RunStreamDiagnosticAsync()
    {
        var log = new System.Text.StringBuilder();
        try
        {
            var ytm = new OmniTune.Services.YouTube.YtMusicClient();
            var shelves = await ytm.GetHomeShelvesAsync();
            log.AppendLine($"Home shelves: {shelves.Count}");
            var firstPl = shelves.SelectMany(s => s.Items).FirstOrDefault(i => i.Kind == OmniTune.Core.Models.CardKind.Playlist);
            if (firstPl != null)
            {
                var plData = await ytm.GetPlaylistAsync(firstPl.Id);
                log.AppendLine($"Playlist '{firstPl.Title}' ({firstPl.Id}): tracks={plData?.Tracks.Count ?? -1}");
            }
            else
            {
                log.AppendLine("No CardKind.Playlist item found on Home shelves");
            }

            var yt = new OmniTune.Services.YouTube.YouTubeStreamService();
            var track = new OmniTune.Core.Models.Track { Id = "yt:frIxzllegWg", VideoId = "frIxzllegWg", Name = "Tum Se Hi" };
            var res = await yt.ResolveAudioStreamAsync(track, OmniTune.Core.AudioQuality.High, default);
            log.AppendLine(res == null ? "ResolveAudioStreamAsync: NULL" : $"Resolved: mime={res.Value.MimeType} urlLen={res.Value.Url.Length}");
            if (res != null)
            {
                var ext = res.Value.MimeType.Contains("webm", StringComparison.OrdinalIgnoreCase) ? ".webm" : ".m4a";
                var tmpPath = Path.Combine(AppPaths.AudioCacheDir, $"diag_test{ext}");
                await OmniTune.Audio.AudioEngine.DownloadStreamAsync(res.Value.Url, tmpPath, null, default);
                var fi = new FileInfo(tmpPath);
                log.AppendLine($"Full DownloadStreamAsync: file={fi.Name} bytes={fi.Length}");
                using var mfr = new NAudio.Wave.MediaFoundationReader(tmpPath);
                var buf = new byte[4096];
                int read = mfr.Read(buf, 0, buf.Length);
                log.AppendLine($"NAudio MediaFoundationReader: rate={mfr.WaveFormat.SampleRate} ch={mfr.WaveFormat.Channels} totalTime={mfr.TotalTime} readBytes={read}");
            }

            // Verify KaiserResampler (44100 -> endpoint MixRate) and DirectWasapiOutput
            int mixRate = OmniTune.Audio.DirectWasapiOutput.GetEndpointMixRate(AppSettings.Current.OutputDeviceId);
            log.AppendLine($"Endpoint native MixRate: {mixRate} Hz");
            var eng = new OmniTune.Audio.AudioEngine();
            log.AppendLine($"AudioEngine initial format: {eng.WaveFormat}, OutputInfo={eng.OutputInfo}");
            var testProv = new SineVerifyProvider(44100, 1000.0, 440.0);
            var resamp = new OmniTune.Audio.Dsp.KaiserResamplerSampleProvider(testProv, mixRate);
            var outSamples = new float[mixRate / 2 * 2]; // 0.5 sec stereo
            int got = resamp.Read(outSamples, 0, outSamples.Length);
            double sumSqL = 0, sumSqR = 0;
            float maxAbs = 0;
            int nFrames = got / 2;
            for (int i = 0; i < nFrames; i++)
            {
                float l = outSamples[2 * i], r = outSamples[2 * i + 1];
                sumSqL += l * l;
                sumSqR += r * r;
                maxAbs = Math.Max(maxAbs, Math.Max(Math.Abs(l), Math.Abs(r)));
            }
            double rmsL = Math.Sqrt(sumSqL / Math.Max(1, nFrames));
            double rmsR = Math.Sqrt(sumSqR / Math.Max(1, nFrames));
            log.AppendLine($"KaiserResampler 44100->{mixRate}: got={got}, rmsL={rmsL:0.0000} (expected ~0.3536), rmsR={rmsR:0.0000}, maxAbs={maxAbs:0.0000}");
            eng.Volume = 0f;
            var diagSrc = Path.Combine(AppPaths.AudioCacheDir, "diag_test.m4a");
            if (File.Exists(diagSrc))
            {
                await eng.OpenAsync(new OmniTune.Audio.StreamSource { LocalPath = diagSrc, Tag = 999 });
                await System.Threading.Tasks.Task.Delay(250);
                log.AppendLine($"Live AudioEngine + DirectWasapiOutput: state={eng.State}, posMs={eng.PositionMs}, durMs={eng.DurationMs}, out={eng.OutputInfo}");
                eng.Stop();
            }
            eng.Dispose();

            // Verify WSOLA time-stretch (1.25x), Chromagram Key/BPM, and AutoMix LR4 bass-swap
            var wsola = new OmniTune.Audio.Dsp.WsolaTimeStretchSampleProvider(
                new SineVerifyProvider(mixRate, 1500.0, 440.0), 1.25);
            var wsolaBuf = new float[mixRate / 2 * 2];
            int wGot = wsola.Read(wsolaBuf, 0, wsolaBuf.Length);
            double wMax = 0; bool wFinite = true;
            for (int i = 0; i < wGot; i++)
            {
                if (!float.IsFinite(wsolaBuf[i])) { wFinite = false; break; }
                wMax = Math.Max(wMax, Math.Abs(wsolaBuf[i]));
            }
            log.AppendLine($"WsolaTimeStretch 1.25x: got={wGot}, finite={wFinite}, maxAbs={wMax:0.0000}");

            var chordMono = new float[mixRate * 5];
            for (int i = 0; i < chordMono.Length; i++)
            {
                double t = (double)i / mixRate;
                chordMono[i] = (float)(0.25 * Math.Sin(2 * Math.PI * 220.0 * t)
                                     + 0.25 * Math.Sin(2 * Math.PI * 261.63 * t)
                                     + 0.25 * Math.Sin(2 * Math.PI * 329.63 * t));
            }
            var (bpm, mKey, cKey, energy) = OmniTune.Audio.Dsp.BpmKeyAnalyzer.AnalyzePcm(chordMono, mixRate);
            log.AppendLine($"Chromagram A-minor chord: key={mKey} ({cKey}), bpm={bpm:0.0}, energy={energy:0.000}");

            var mixer = new OmniTune.Audio.Dsp.AutoMixBassSwapMixer();
            mixer.Reset(mixRate);
            var inMix = new float[2048];
            var outMix = new float[2048];
            var dstMix = new float[2048];
            for (int i = 0; i < 1024; i++)
            {
                double t = (double)i / mixRate;
                float a = (float)(0.4 * Math.Sin(2 * Math.PI * 80.0 * t));
                float b = (float)(0.4 * Math.Sin(2 * Math.PI * 1000.0 * t));
                inMix[i * 2] = inMix[i * 2 + 1] = a;
                outMix[i * 2] = outMix[i * 2 + 1] = b;
            }
            float prog = mixRate * 2f;
            mixer.MixStereo(dstMix, inMix, 1024, outMix, 1024, ref prog, mixRate * 4f, 1.0f, true);
            double mMax = 0; bool mFinite = true;
            for (int i = 0; i < dstMix.Length; i++)
            {
                if (!float.IsFinite(dstMix[i])) { mFinite = false; break; }
                mMax = Math.Max(mMax, Math.Abs(dstMix[i]));
            }
            log.AppendLine($"AutoMixBassSwapMixer (bassSwap=true): finite={mFinite}, maxAbs={mMax:0.0000}");

            var moods = await ytm.GetMoodsAsync();
            log.AppendLine($"Moods & Genres tiles: {moods.Count}");
            var (sSongs, sAlbums, sArtists, sPls) = await ytm.SearchAllAsync("Daft Punk");
            log.AppendLine($"SearchAll 'Daft Punk': songs={sSongs.Count}, albums={sAlbums.Count}, artists={sArtists.Count}, playlists={sPls.Count}");
            var scored = await yt.SearchMatchesAsync(new OmniTune.Core.Models.Track
            {
                Name = "Tum Se Hi",
                Artists = [new OmniTune.Core.Models.ArtistRef { Name = "Mohit Chauhan" }],
                DurationMs = 321000
            });
            log.AppendLine($"Scored SearchMatches 'Tum Se Hi': count={scored.Count}, topScore={(scored.Count > 0 ? scored[0].Score : 0):0.0} ({scored.FirstOrDefault()?.VideoId})");
            var rad = await ytm.GetCollectionRadioAsync("yt:frIxzllegWg", 15);
            log.AppendLine($"Collection Radio yt:frIxzllegWg: count={rad.Count}");

            // Spotify Integration offline verification
            var totpCode = OmniTune.Services.Spotify.SpotifySessionService.GenerateTotp("GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ", 1700000000);
            var gidHex = OmniTune.Services.Spotify.SpotifyApiClient.Base62ToGidHex("4uLU6hMCjMI75M1A2tKUQC");
            var backB62 = OmniTune.Services.Spotify.SpotifyApiClient.GidHexToBase62(gidHex);
            var hHome = OmniTune.Services.Spotify.SpotifyHashRegistry.Instance.GetHash("home");
            var hArtist = OmniTune.Services.Spotify.SpotifyHashRegistry.Instance.GetHash("queryArtistOverview");
            using var rootDoc = System.Text.Json.JsonDocument.Parse("""
            {"contents":{"items":[
              {"uri":"spotify:start-group:f1:My%20Rock"},
              {"uri":"spotify:playlist:p1"},
              {"uri":"spotify:end-group:f1"},
              {"uri":"spotify:playlist:p2"}
            ]}}
            """);
            var spTree = OmniTune.Services.Spotify.SpotifyPlaylistTreeBuilder.ParseRootlist(rootDoc.RootElement);
            var spPls = new List<OmniTune.Core.Models.Playlist>
            {
                new() { Id = "spotify:playlist:p1", Name = "Rock" },
                new() { Id = "spotify:playlist:p2", Name = "Chill" }
            };
            var rowsClosed = OmniTune.Services.Spotify.SpotifyPlaylistTreeBuilder.BuildTreeRows(spPls, spTree, _ => false);
            var rowsOpen = OmniTune.Services.Spotify.SpotifyPlaylistTreeBuilder.BuildTreeRows(spPls, spTree, _ => true);
            var spLyr = OmniTune.Services.Lyrics.LyricsService.ParseSpotifyColorLyrics("""
            {"lyrics":{"syncType":"LINE_SYNCED","lines":[{"startTimeMs":"1200","words":"First line"},{"startTimeMs":"4500","words":"Second line"}],"alternatives":[{"language":"es","lines":["Primera linea","Segunda linea"]}]}}
            """);
            log.AppendLine($"Spotify verify: totpLen={totpCode.Length} ({totpCode}), gidRoundTrip={backB62 == "4uLU6hMCjMI75M1A2tKUQC"}, homeHashLen={hHome.Length}, artistHashLen={hArtist.Length}, treeFolders={spTree.Folders.Count}, closedRows={rowsClosed.Count}, openRows={rowsOpen.Count}, spLyricsSynced={spLyr?.Synced}, spLyricsLines={spLyr?.Lines.Count}, spAlts={spLyr?.Translations.Count}");

            // Full Lyrics parity offline verification (TTML, KRC, YRC, Enhanced LRC, MatchScore, Romanize, PoW, SponsorTime)
            var ttmlSample = """
            <tt xmlns="http://www.w3.org/ns/ttml" xmlns:itunes="http://music.apple.com/lyric-ttml-internal" xmlns:ttm="http://www.w3.org/ns/ttml#metadata" itunes:timing="Word" xml:lang="en">
              <head>
                <metadata>
                  <ttm:agent xml:id="v1" type="person"/>
                  <ttm:agent xml:id="v2" type="person"/>
                  <translation xml:lang="es"><text for="L1">Hola mundo</text></translation>
                </metadata>
              </head>
              <body dur="3:20.000">
                <div>
                  <p begin="0:01.000" end="0:04.000" ttm:agent="v1" itunes:key="L1"><span begin="0:01.000" end="0:02.000">Hello </span><span begin="0:02.000" end="0:04.000">world</span><span ttm:role="x-bg">(oh)</span></p>
                  <p begin="0:05.000" end="0:08.000" ttm:agent="v2" itunes:key="L2"><span begin="0:05.000" end="0:08.000">Duet reply</span></p>
                </div>
              </body>
            </tt>
            """;
            var parsedTtml = OmniTune.Services.Lyrics.LyricsWordSources.ParseTtml(ttmlSample, out int ttmlDur);
            var krcPlain = "[ti:Song]\n[ar:Artist]\n[0,3000]<0,1000,0>Word <1000,2000,0>Sync";
            byte[] krcRaw;
            using (var ms = new MemoryStream())
            {
                ms.Write(System.Text.Encoding.ASCII.GetBytes("krc1"));
                byte[] zBytes;
                using (var zms = new MemoryStream())
                {
                    using (var zs = new System.IO.Compression.ZLibStream(zms, System.IO.Compression.CompressionLevel.Optimal, true))
                        zs.Write(System.Text.Encoding.UTF8.GetBytes(krcPlain));
                    zBytes = zms.ToArray();
                }
                byte[] key = [0x40, 0x47, 0x61, 0x77, 0x5e, 0x32, 0x74, 0x47, 0x51, 0x36, 0x31, 0x2d, 0xce, 0xd2, 0x6e, 0x69];
                for (int i = 0; i < zBytes.Length; i++) zBytes[i] ^= key[i % key.Length];
                ms.Write(zBytes);
                krcRaw = ms.ToArray();
            }
            var krcDec = OmniTune.Services.Lyrics.LyricsWordSources.DecryptKrc(krcRaw);
            var parsedKrc = OmniTune.Services.Lyrics.LyricsWordSources.ParseKrc(krcDec ?? "");
            var parsedYrc = OmniTune.Services.Lyrics.LyricsWordSources.ParseYrc("{\"t\":0,\"c\":[]}\n[1000,2500](1000,1000,0)Net(2000,1500,0)Ease");
            var elrc = OmniTune.Services.Lyrics.LyricsService.ParseLrc("[offset:500]\n[00:05.00][00:25.00]<00:05.00>Hi <00:05.50>there<00:06.00>");
            int matchOk = OmniTune.Services.Lyrics.LyricsWordSources.MatchScore(
                new OmniTune.Core.Models.Track { Name = "Blinding Lights", Artists = [new() { Name = "The Weeknd" }], DurationMs = 200000 },
                "Blinding Lights (Radio Edit)", "Weeknd", 200000);
            int matchBad = OmniTune.Services.Lyrics.LyricsWordSources.MatchScore(
                new OmniTune.Core.Models.Track { Name = "Blinding Lights", Artists = [new() { Name = "The Weeknd" }], DurationMs = 200000 },
                "Blinding Lights (Live)", "The Weeknd", 200000);
            var romKo = OmniTune.Services.Lyrics.LyricsRomanizer.Romanize("같이 국물 설날");
            var romJa = OmniTune.Services.Lyrics.LyricsRomanizer.Romanize("さくら コーヒー");
            long powNonce = OmniTune.Services.Lyrics.LrclibPublisher.SolveProofOfWork("test", "00ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff");
            long songPos = OmniTune.Services.Lyrics.LyricsStore.SongTime(25000, [new OmniTune.Services.YouTube.SponsorSegment(5.0, 15.0, "music_offtopic")]);
            log.AppendLine($"Lyrics parity verify: ttmlLines={parsedTtml?.Lines.Count}, ttmlDur={ttmlDur}, ttmlDuet={parsedTtml?.IsDuet}, ttmlBg='{parsedTtml?.Lines[0].BackgroundText}', ttmlEs={parsedTtml?.Translations.ContainsKey("es")}, krcWords={parsedKrc?.Lines[0].Words.Count}, yrcWords={parsedYrc?.Lines[0].Words.Count}, elrcCount={elrc.Lines.Count} (t0={elrc.Lines[0].TimeMs}), matchOk={matchOk}, matchBad={matchBad}, romKo='{romKo}', romJa='{romJa}', powNonce={powNonce}, songPos={songPos}");

            // Downloads, Local Files, Podcasts, Radio parity offline verification
            var natOrder = OmniTune.Services.LocalLibrary.LocalLibraryService.NaturalCompare("Track 2", "Track 10") < 0;
            var chJson = OmniTune.Services.Podcasts.PodcastExtras.ParseChaptersJson("""{"version":"1.2.0","chapters":[{"startTime":0,"title":"Intro"},{"startTime":95.5,"title":"Main Topic"}]}""");
            OmniTune.Services.Podcasts.PodcastExtras.FinishChapters(chJson, 300000);
            var vttTx = OmniTune.Services.Podcasts.PodcastExtras.ParseTranscriptToLyrics("WEBVTT\n\n00:01.000 --> 00:04.500\n<v Host>Welcome back", "text/vtt", "t.vtt");
            bool radMp3Ok = OmniTune.Services.Radio.RadioService.IsPlayable(new OmniTune.Core.Models.RadioStation { StreamUrl = "https://s.example/a.mp3", Codec = "MP3" });
            bool radOggFlacBlocked = !OmniTune.Services.Radio.RadioService.IsPlayable(new OmniTune.Core.Models.RadioStation { StreamUrl = "https://s.example/a.flac", Codec = "OGG", Name = "Radio FLAC" });
            long estBytes = OmniTune.Services.Downloads.DownloadSyncService.EstimateBytes(180000, 320);
            log.AppendLine($"DL/Local/Pod/Radio verify: natOrder={natOrder}, podChapters={chJson.Count}, vttLines={vttTx?.Lines.Count}, vttSynced={vttTx?.Synced}, radMp3Ok={radMp3Ok}, radFlacBlocked={radOggFlacBlocked}, dlEst320={estBytes}");

            // Social, Cast, Stats, Shell, Shipping parity offline verification
            var jamInv = OmniTune.Services.Social.ListenTogetherService.FormatInvite([1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12], new byte[32], "broker.emqx.io");
            bool jamInvOk = OmniTune.Services.Social.ListenTogetherService.TryParseInvite(jamInv, out var jId, out var jKey, out var jBr) && jBr == "broker.emqx.io" && jId.Length == 12 && jKey.Length == 32;
            var bp1 = new OmniTune.Services.Social.BlendProfile { MemberId = "m1", Name = "A", Tracks = [new() { Key = "k1", Title = "S1", Weight = 100 }, new() { Key = "k2", Title = "S2", Weight = 80 }, new() { Key = "k3", Title = "S3", Weight = 60 }, new() { Key = "k4", Title = "S4", Weight = 50 }, new() { Key = "k5", Title = "S5", Weight = 40 }], Artists = [new() { Key = "a1", Name = "Art1", Weight = 100 }] };
            var bp2 = new OmniTune.Services.Social.BlendProfile { MemberId = "m2", Name = "B", Tracks = [new() { Key = "k1", Title = "S1", Weight = 90 }, new() { Key = "k6", Title = "S6", Weight = 80 }, new() { Key = "k7", Title = "S7", Weight = 60 }, new() { Key = "k8", Title = "S8", Weight = 50 }, new() { Key = "k9", Title = "S9", Weight = 40 }], Artists = [new() { Key = "a1", Name = "Art1", Weight = 90 }] };
            var mix = OmniTune.Services.Social.BlendService.BuildMix([bp1, bp2]);
            var sClock = new OmniTune.Services.Social.ScrobbleListenClock();
            sClock.Reset(200000, 1000);
            sClock.Update(0, true, 1000);
            sClock.Update(99000, true, 100000);
            bool scrHalf = sClock.Update(121000, true, 122000);
            var castWire = OmniTune.Services.Cast.CastProtocol.EncodeCastMessage("s", "r", "urn:x-cast:com.google.cast.tp.heartbeat", """{"type":"PING"}""");
            var castBody = new byte[castWire.Length - 4];
            Array.Copy(castWire, 4, castBody, 0, castBody.Length);
            var castDec = OmniTune.Services.Cast.CastProtocol.DecodeCastMessage(castBody);
            var yrRev = OmniTune.Services.Analytics.YearReviewService.Build(
                [new() { TrackName = "S1", ArtistName = "Art1", PlayedMs = 60000, StartedAtUnix = DateTimeOffset.UtcNow.ToUnixTimeSeconds() }],
                DateTime.Now.Year);
            int upCmp = OmniTune.Services.Shipping.UpdaterService.CompareVersions("0.1.0", "0.2.0");
            log.AppendLine($"Social/Cast/Stats/Shell/Ship verify: jamInvOk={jamInvOk}, blendMatch={mix.MatchPercent}, blendShared={mix.SharedCount}, scrobbleHalf={scrHalf}, castProtoOk={castDec?.Namespace.Contains("heartbeat")}, revStreams={yrRev.Streams}, revStreak={yrRev.LongestStreakDays}, upCmp={upCmp}");

            // Keyboard Shortcuts rebinding offline verification
            var scMap = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
            var scDisplaced = ShortcutsService.Assign(scMap, "play-pause", false, "K");
            bool scOk = ShortcutsService.GetBinding(scMap, "play-pause") == "K"
                     && ShortcutsService.Display(ShortcutsService.GetBinding(scMap, "seek-forward")) == "\u2192"
                     && ShortcutsService.Check(ShortcutsService.Parse("Esc"), false) == ShortcutProblem.Reserved
                     && ShortcutsService.Check(ShortcutsService.Parse("A"), true) == ShortcutProblem.NeedsModifier
                     && ShortcutsService.Check(ShortcutsService.Parse("Win+P"), false) == ShortcutProblem.WinKey
                     && ShortcutsService.Check(ShortcutsService.Parse("Ctrl+Alt+P"), true) == ShortcutProblem.None;
            var scSteal = ShortcutsService.Assign(scMap, "next", false, "K");
            bool scStole = scSteal.Contains("play-pause")
                        && ShortcutsService.GetBinding(scMap, "play-pause") == ""
                        && ShortcutsService.GetBinding(scMap, "next") == "K"
                        && ShortcutsService.ActionFor(scMap, ShortcutsService.Parse("Ctrl+K"), false, inText: true) == "command-palette"
                        && ShortcutsService.Fallback(ShortcutsService.Parse("Ctrl+Num+")) == "zoom-in";
            ShortcutsService.Reset(scMap, "next", false);
            bool scResetOk = ShortcutsService.GetBinding(scMap, "next") == "N";
            scMap["play-pause"] = "N";
            ShortcutsService.Normalize(scMap);
            bool scNormOk = ShortcutsService.GetBinding(scMap, "play-pause") == "N"
                         && ShortcutsService.GetBinding(scMap, "next") == "";
            ShortcutsService.ResetAll(scMap);
            bool scAllOk = scMap.Count == 0 && ShortcutsService.GetBinding(scMap, "play-pause") == "Space";
            log.AppendLine($"Shortcuts verify: count={ShortcutsService.Actions.Count}, ok={scOk}, stole={scStole}, reset={scResetOk}, norm={scNormOk}, all={scAllOk}, displaced0={scDisplaced.Count}");

            // Acoustic Song Recognition offline verification
            var chord16k = new float[16000 * 5];
            for (int i = 0; i < chord16k.Length; i++)
            {
                double t = i / 16000.0;
                double env = 0.6 + 0.4 * Math.Sin(2 * Math.PI * 3.0 * t);
                chord16k[i] = (float)(env * (0.28 * Math.Sin(2 * Math.PI * 440.0 * t)
                                          + 0.25 * Math.Sin(2 * Math.PI * 1100.0 * t)
                                          + 0.22 * Math.Sin(2 * Math.PI * 2400.0 * t)
                                          + 0.18 * Math.Sin(2 * Math.PI * 4200.0 * t)));
            }
            var sig = OmniTune.Services.Recognition.ShazamSignatureGenerator.MakeSignature(chord16k);
            var sigBytes = sig.Encode();
            var sigDec = OmniTune.Services.Recognition.ShazamSignature.Decode(sigBytes);
            bool sigRoundTrip = sigDec != null && sigDec.PeakCount == sig.PeakCount && sig.PeakCount > 0 && sig.ToDataUri().StartsWith("data:audio/vnd.shazam.sig;base64,", StringComparison.Ordinal);
            var mockAns = OmniTune.Services.Recognition.ShazamRecognizer.ParseAnswer("""
                {"tagid":"T1","matches":[{"id":"1","offset":42.5,"timeskew":0.0001,"frequencyskew":-0.0001}],
                 "track":{"key":"123","title":"Instant Crush (feat. Julian Casablancas)","subtitle":"Daft Punk","isrc":"USQX91300108",
                 "genres":{"primary":"Electronic"},"images":{"coverarthq":"https://example.com/c.jpg"},
                 "sections":[{"type":"SONG","metadata":[{"title":"Album","text":"Random Access Memories"},{"title":"Released","text":"2013"}]}]}}
                """);
            bool parseOk = mockAns.Song != null && mockAns.Song.Album == "Random Access Memories" && mockAns.Song.Year == "2013";
            int bmIdx = OmniTune.Services.Recognition.ShazamRecognizer.BestMatch(
                [new OmniTune.Core.Models.Track { Name = "Other" }, new OmniTune.Core.Models.Track { Name = "Instant Crush", Artists = [new() { Name = "Daft Punk" }] }],
                mockAns.Song!);
            var recDone = new TaskCompletionSource<OmniTune.Services.Recognition.RecognitionPhase>();
            using (var recSess = new OmniTune.Services.Recognition.RecognitionSession(
                new OmniTune.Services.Recognition.RecognitionOptions
                {
                    TestAudio16k = chord16k,
                    TestSpeed = 25.0,
                    Checkpoints = [1.5, 3.0],
                    Service = (_, _) => Task.FromResult(mockAns)
                },
                ev => { if (ev.IsFinal) recDone.TrySetResult(ev.Phase); }))
            {
                var phase = await recDone.Task.WaitAsync(TimeSpan.FromSeconds(5));
                log.AppendLine($"Recognition verify: peaks={sig.PeakCount}, sigRoundTrip={sigRoundTrip}, parseOk={parseOk}, bestMatch={bmIdx}, sessionPhase={phase}");
            }

            // Progressive Streaming Buffer local HTTP range-server + seek-ahead + tail verification
            var payload = new byte[2_500_000];
            for (int i = 0; i < payload.Length; i++) payload[i] = (byte)((i * 31 + 7) & 0xFF);
            var tcp = new System.Net.Sockets.TcpListener(System.Net.IPAddress.Loopback, 0);
            tcp.Start();
            int srvPort = ((System.Net.IPEndPoint)tcp.LocalEndpoint).Port;
            using var srvCts = new CancellationTokenSource();
            var srvTask = Task.Run(async () =>
            {
                while (!srvCts.IsCancellationRequested)
                {
                    try
                    {
                        var cli = await tcp.AcceptTcpClientAsync(srvCts.Token);
                        _ = Task.Run(async () =>
                        {
                            using (cli)
                            await using (var s = cli.GetStream())
                            {
                                var reqBuf = new byte[4096];
                                int n = await s.ReadAsync(reqBuf);
                                var reqStr = System.Text.Encoding.ASCII.GetString(reqBuf, 0, n);
                                long r0 = 0, r1 = payload.Length - 1;
                                var rm = System.Text.RegularExpressions.Regex.Match(reqStr, @"Range:\s*bytes=(\d+)-(\d+)", System.Text.RegularExpressions.RegexOptions.IgnoreCase);
                                if (rm.Success)
                                {
                                    r0 = long.Parse(rm.Groups[1].Value);
                                    r1 = Math.Min(payload.Length - 1, long.Parse(rm.Groups[2].Value));
                                }
                                long len = r1 - r0 + 1;
                                var hdr = $"HTTP/1.1 206 Partial Content\r\nContent-Range: bytes {r0}-{r1}/{payload.Length}\r\nContent-Length: {len}\r\nConnection: close\r\n\r\n";
                                await s.WriteAsync(System.Text.Encoding.ASCII.GetBytes(hdr));
                                await s.WriteAsync(payload.AsMemory((int)r0, (int)len));
                            }
                        });
                    }
                    catch { break; }
                }
            });

            long cachedLen = 0;
            bool cachedExact = false;
            using (var pb = new OmniTune.Audio.ProgressiveBuffer(
                $"http://127.0.0.1:{srvPort}/stream.m4a",
                "audio/mp4",
                0,
                tmp =>
                {
                    var got = File.ReadAllBytes(tmp);
                    cachedLen = got.Length;
                    cachedExact = got.AsSpan().SequenceEqual(payload);
                }))
            {
                pb.Start();
                long total = await pb.WaitForLengthAsync();
                await using var view = pb.OpenView();
                var jumpBuf = new byte[4096];
                view.Position = 2_000_000;
                int jumpGot = view.Read(jumpBuf, 0, jumpBuf.Length);
                bool jumpExact = jumpGot == jumpBuf.Length && jumpBuf.AsSpan().SequenceEqual(payload.AsSpan(2_000_000, 4096));
                var swPb = System.Diagnostics.Stopwatch.StartNew();
                while (!pb.Finished && swPb.ElapsedMilliseconds < 5000) await Task.Delay(25);
                log.AppendLine($"ProgressiveBuffer verify: len={total}, jumpExact={jumpExact}, frac={pb.Fraction:0.00}, cachedLen={cachedLen}, cachedExact={cachedExact}");
            }
            srvCts.Cancel();
            tcp.Stop();
            await Task.WhenAny(srvTask, Task.Delay(500));
        }
        catch (Exception ex) { log.AppendLine("EXC: " + ex); }
        File.WriteAllText(Path.Combine(AppPaths.BaseDir, "stream_diag.txt"), log.ToString());
    }

    private sealed class SineVerifyProvider(int sampleRate, double freqL, double freqR) : NAudio.Wave.ISampleProvider
    {
        private long _idx;
        public NAudio.Wave.WaveFormat WaveFormat { get; } = NAudio.Wave.WaveFormat.CreateIeeeFloatWaveFormat(sampleRate, 2);
        public int Read(float[] buffer, int offset, int count)
        {
            for (int i = 0; i + 1 < count; i += 2)
            {
                double t = (double)_idx++ / sampleRate;
                buffer[offset + i] = (float)(0.5 * Math.Sin(2.0 * Math.PI * freqL * t));
                buffer[offset + i + 1] = (float)(0.5 * Math.Sin(2.0 * Math.PI * freqR * t));
            }
            return count;
        }
    }
}
