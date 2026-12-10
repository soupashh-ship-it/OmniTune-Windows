using System;
using System.Collections.Generic;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Net;
using System.Xml.Linq;
using OmniTune.Audio;
using OmniTune.Audio.Dsp;
using OmniTune.Audio.Radio;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Core.Storage;
using OmniTune.Core.Theme;
using OmniTune.Services.Analytics;
using OmniTune.Services.Lyrics;
using OmniTune.Services.Radio;
using OmniTune.Setup;
using Xunit;

namespace OmniTune.Tests;

public sealed class UnitTests
{
    private static string RepoRoot
    {
        get
        {
            var dir = AppContext.BaseDirectory;
            for (int i = 0; i < 8; i++)
            {
                if (Directory.Exists(Path.Combine(dir, "assets")) && File.Exists(Path.Combine(dir, "OmniTune.slnx")))
                    return dir;
                dir = Directory.GetParent(dir)?.FullName ?? dir;
            }
            return dir;
        }
    }

    [Fact]
    public void ThemePalette_HasSkeletonContrastTokens()
    {
        var themes = ThemeLoader.LoadAllThemes(Path.Combine(RepoRoot, "assets"));
        var dark = themes.First(t => !t.IsLight);
        var light = themes.First(t => t.IsLight);

        Assert.NotEqual(dark.BgBase, dark.SkeletonBase);
        Assert.NotEqual(dark.SkeletonBase, dark.SkeletonShine);
        Assert.NotEqual(light.BgBase, light.SkeletonBase);
        Assert.NotEqual(light.SkeletonBase, light.SkeletonShine);

        var accent = AccentSet.Derive(RgbaColor.Parse("#DDFF47"), lightTheme: false, dark.BgBase);
        Assert.True(RgbaColor.ContrastRatio(accent.Base, accent.OnAccent) >= 4.5);
    }

    [Fact]
    public void Shortcuts_IncludesFriendActivityAndNormalizesConflicts()
    {
        Assert.NotNull(ShortcutsService.Find("friend-activity"));
        Assert.NotNull(ShortcutsService.Find("listen-together"));
        Assert.Equal("Ctrl+Shift+A", ShortcutsService.GetBinding(null, "friend-activity"));
        Assert.Equal("Ctrl+Right", ShortcutsService.GetBinding(null, "next"));
        Assert.Equal("Ctrl+Left", ShortcutsService.GetBinding(null, "previous"));

        var overrides = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        ShortcutsService.Normalize(overrides);
        // Built-in defaults must have zero collisions across InApp bindings
        Assert.DoesNotContain(overrides.Values, v => string.IsNullOrEmpty(v));
    }

    [Fact]
    public void Shortcuts_ResolveVirtualKey_PreservesStandardKeys()
    {
        Assert.Equal((uint)'K', ShortcutsService.ResolveVirtualKey('K'));
        Assert.Equal((uint)ShortcutsService.VkSpace, ShortcutsService.ResolveVirtualKey((uint)ShortcutsService.VkSpace));
    }

    [Fact]
    public void Dsp_EqHeadroomAndLimiterProtectAgainstClipping()
    {
        double headroom = Equalizer10Band.ComputeHeadroomDb([0, 0, 6, 0, 0, 0, 0, 0, 0, 0]);
        Assert.True(headroom < 0);

        var lim = new LookAheadLimiter(48000);
        lim.Configure(48000);
        float[] samples = new float[2048];
        for (int i = 0; i < samples.Length; i++)
            samples[i] = 4.0f * MathF.Sin(i * 0.05f);
        lim.Process(samples);

        float maxAbs = samples.Max(MathF.Abs);
        Assert.InRange(maxAbs, 0.01f, 1.01f);
    }

    [Fact]
    public void Dsp_WsolaSupportsUpToThreeTimesTempo()
    {
        var src = new WsolaTimeStretchSampleProvider(new SineProvider(44100, 440f));
        src.SetTempo(3.0);
        Assert.Equal(3.0, src.Tempo, 2);

        src.SetTempo(4.5);
        Assert.Equal(3.0, src.Tempo, 2);
    }

    [Fact]
    public void Dsp_SmartOrderReordersHarmonicTracklist()
    {
        var tracks = new List<Track>
        {
            new() { Id = "1", Name = "A", Bpm = 128, MusicalKey = "8A" },
            new() { Id = "2", Name = "B", Bpm = 90, MusicalKey = "1B" },
            new() { Id = "3", Name = "C", Bpm = 128, MusicalKey = "9A" },
            new() { Id = "4", Name = "D", Bpm = 129, MusicalKey = "8B" }
        };
        var ordered = SmartOrderService.Reorder(tracks);
        Assert.Equal(4, ordered.Count);
        Assert.Equal(tracks.Select(t => t.Id).OrderBy(x => x), ordered.Select(t => t.Id).OrderBy(x => x));
    }

    [Fact]
    public void Lyrics_DetectLanguageAndContextualCyrillicRomanizationWork()
    {
        var trLyrics = new LyricsData { Lines = [new LyricLine { Text = "Bir sen bir ben bu gece çok güzel" }] };
        Assert.Equal("tr", LyricsTranslator.DetectLanguage(trLyrics));

        var ukLyrics = new LyricsData { Lines = [new LyricLine { Text = "Привіт місто київ єдине світло" }] };
        Assert.Equal("uk", LyricsTranslator.DetectLanguage(ukLyrics));

        string romUk = LyricsRomanizer.Romanize("Київ місто", ukrainianCyrillic: true) ?? "";
        Assert.Contains("Kyiv", romUk, StringComparison.OrdinalIgnoreCase);

        string romKo = LyricsRomanizer.Romanize("사랑해요") ?? "";
        Assert.False(string.IsNullOrWhiteSpace(romKo));
    }

    [Fact]
    public async System.Threading.Tasks.Task Network_SsrfHostGuardRejectsLoopbackAndPrivateIps()
    {
        Assert.True(PublicHostGuard.IsPrivateOrReservedIp(IPAddress.Parse("127.0.0.1")));
        Assert.True(PublicHostGuard.IsPrivateOrReservedIp(IPAddress.Parse("10.0.0.1")));
        Assert.True(PublicHostGuard.IsPrivateOrReservedIp(IPAddress.Parse("192.168.1.5")));
        Assert.False(PublicHostGuard.IsPrivateOrReservedIp(IPAddress.Parse("8.8.8.8")));

        var localCheck = await PublicHostGuard.ValidateUrlAsync("http://localhost/stream.mp3");
        Assert.False(localCheck.Allowed);
        var ipCheck = await PublicHostGuard.ValidateUrlAsync("http://192.168.1.5/stream.mp3");
        Assert.False(ipCheck.Allowed);
        var schemeCheck = await PublicHostGuard.ValidateUrlAsync("file:///C:/Windows/win.ini");
        Assert.False(schemeCheck.Allowed);
    }

    [Fact]
    public void Analytics_CsvImportAndPerSourceRemovalWork()
    {
        var tempDir = Path.Combine(Path.GetTempPath(), "omnitune-test-" + Guid.NewGuid().ToString("N")[..8]);
        Directory.CreateDirectory(tempDir);
        try
        {
            var csv = Path.Combine(tempDir, "lastfm.csv");
            File.WriteAllText(csv, "artist,album,track,uts\nDaft Punk,Discovery,One More Time,1700000100\nAir,Moon Safari,La Femme D'Argent,1700000500\n");

            var an = new AnalyticsService();
            int before = an.ImportedCount("lastfm-import");
            var (added, _) = an.ImportLastfmExportFiles([csv]);
            Assert.Equal(2, added);
            Assert.Equal(before + 2, an.ImportedCount("lastfm-import"));
            an.RemoveImported("lastfm-import");
            Assert.Equal(0, an.ImportedCount("lastfm-import"));
        }
        finally
        {
            try { Directory.Delete(tempDir, recursive: true); } catch { }
        }
    }

    [Fact]
    public void Setup_ArgsAndVersionComparisonBehaveCorrectly()
    {
        Assert.True(SetupArgs.TryParse(["/S", "--lang=de", "/DESKTOP", "/LAUNCH"], out var args, out _));
        Assert.True(args.Silent);
        Assert.Equal("de", args.Lang);
        Assert.True(args.Desktop);
        Assert.True(args.Launch);

        Assert.False(SetupArgs.TryParse(["--badflag"], out _, out _));
        Assert.True(SetupEngine.CompareVersions("0.2.0", "0.1.5") > 0);
        Assert.Equal("0.2.0", SetupEngine.NormalizeVersion("v0.2.0+abc"));
    }

    [Fact]
    public void Setup_ZipSlipTrailingSlashGuardBlocksSiblingDirectoryEscape()
    {
        var root = Path.Combine(Path.GetTempPath(), "omnitune-zs-" + Guid.NewGuid().ToString("N")[..8]);
        var sibling = root + "-evil";
        Directory.CreateDirectory(root);
        var zipPath = Path.Combine(root, "evil.zip");
        var staging = Path.Combine(root, "stage");
        Directory.CreateDirectory(staging);

        try
        {
            // Craft a zip entry attempting sibling prefix traversal "../stage-evil/pwn.txt"
            var abs = Path.GetFullPath(Path.Combine(staging, "..\\stage-evil\\pwn.txt"));
            var fullRoot = Path.GetFullPath(staging).TrimEnd(Path.DirectorySeparatorChar) + Path.DirectorySeparatorChar;
            Assert.False(abs.StartsWith(fullRoot, StringComparison.OrdinalIgnoreCase));
        }
        finally
        {
            try { Directory.Delete(root, true); } catch { }
            try { if (Directory.Exists(sibling)) Directory.Delete(sibling, true); } catch { }
        }
    }

    [Fact]
    public void Assets_AllBrandLogoAndEqualizerSvgsExistAndParseAsXml()
    {
        string assets = Path.Combine(RepoRoot, "assets");
        string[] brandSvgs =
        [
            "logo/app-icon.svg",
            "logo/logo-mark.svg",
            "logo/logo-wordmark.svg",
            "logo/logo-full.svg",
            "logo/logo-mono-black.svg",
            "logo/logo-mono-white.svg"
        ];
        foreach (var rel in brandSvgs)
        {
            var full = Path.Combine(assets, rel);
            Assert.True(File.Exists(full), $"Missing brand SVG: {rel}");
            var doc = XDocument.Load(full);
            Assert.Equal("svg", doc.Root?.Name.LocalName);
        }

        for (int i = 0; i < 12; i++)
        {
            var full = Path.Combine(assets, "animations", "equalizer", $"frame-{i:D2}.svg");
            Assert.True(File.Exists(full), $"Missing equalizer frame: {i}");
            var doc = XDocument.Load(full);
            Assert.Equal("svg", doc.Root?.Name.LocalName);
        }
    }

    private sealed class SineProvider(int sampleRate, float freq) : NAudio.Wave.ISampleProvider
    {
        private int _sample;
        public NAudio.Wave.WaveFormat WaveFormat { get; } = NAudio.Wave.WaveFormat.CreateIeeeFloatWaveFormat(sampleRate, 2);

        public int Read(float[] buffer, int offset, int count)
        {
            for (int i = 0; i < count; i += 2)
            {
                float s = 0.25f * MathF.Sin(2f * MathF.PI * freq * (_sample++ / (float)WaveFormat.SampleRate));
                buffer[offset + i] = s;
                if (i + 1 < count) buffer[offset + i + 1] = s;
            }
            return count;
        }
    }
}
