using System;
using System.Collections.Generic;
using System.Globalization;
using System.Text.RegularExpressions;

namespace OmniTune.Audio.Dsp;

public sealed record PeqBand(string Kind, double FreqHz, double GainDb, double Q, char Channel = 'A');

public sealed class PeqProfile
{
    public string Name { get; set; } = "";
    public double PreampDb { get; set; }
    public double EffectivePreampDb { get; set; }
    public List<PeqBand> Bands { get; set; } = [];
    public string RawApoText { get; set; } = "";

    private static readonly Regex FilterRegex = new(
        @"Filter\s*\d*\s*:\s*(ON|OFF)\s+(PK|PEQ|MODAL|PEAKING|LSC|LS|LOWSHELF|HSC|HS|HIGHSHELF|LPQ|LP|LOWPASS|HPQ|HP|HIGHPASS)\s+Fc\s+(\d+(?:[.,]\d+)?)\s*Hz(?:\s+Gain\s+([-+]?\d+(?:[.,]\d+)?)\s*dB)?(?:\s+(Q|BW\s*Oct|BW)\s+(\d+(?:[.,]\d+)?))?",
        RegexOptions.IgnoreCase | RegexOptions.Compiled);

    public static PeqProfile ParseApo(string name, string text)
    {
        var profile = new PeqProfile { Name = name, RawApoText = text };
        char curChannel = 'A';
        double explicitPreamp = 0;
        bool hasExplicitPreamp = false;

        foreach (var rawLine in text.Split('\n'))
        {
            var line = rawLine.Trim();
            if (line.Length == 0 || line.StartsWith('#')) continue;

            if (line.StartsWith("Channel:", StringComparison.OrdinalIgnoreCase))
            {
                var chSpec = line[8..].Trim();
                curChannel = chSpec.Equals("L", StringComparison.OrdinalIgnoreCase) || chSpec == "1" ? 'L'
                    : chSpec.Equals("R", StringComparison.OrdinalIgnoreCase) || chSpec == "2" ? 'R'
                    : 'A';
                continue;
            }

            if (line.StartsWith("Preamp:", StringComparison.OrdinalIgnoreCase))
            {
                var pm = Regex.Match(line, @"([-+]?\d+(?:[.,]\d+)?)");
                if (pm.Success && double.TryParse(pm.Groups[1].Value.Replace(',', '.'), CultureInfo.InvariantCulture, out var pre))
                {
                    explicitPreamp += pre;
                    hasExplicitPreamp = true;
                }
                continue;
            }

            if (line.StartsWith("GraphicEQ:", StringComparison.OrdinalIgnoreCase))
            {
                var pairs = line[10..].Split(';', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries);
                foreach (var pair in pairs)
                {
                    var parts = pair.Split((char[]?)null, StringSplitOptions.RemoveEmptyEntries);
                    if (parts.Length >= 2
                        && double.TryParse(parts[0].Replace(',', '.'), CultureInfo.InvariantCulture, out var f)
                        && double.TryParse(parts[1].Replace(',', '.'), CultureInfo.InvariantCulture, out var g))
                    {
                        if (Math.Abs(g) >= 0.05 && f >= 10 && f <= 22000)
                            profile.Bands.Add(new PeqBand("PK", f, g, 1.41, curChannel));
                    }
                }
                continue;
            }

            var m = FilterRegex.Match(line);
            if (!m.Success) continue;
            if (m.Groups[1].Value.Equals("OFF", StringComparison.OrdinalIgnoreCase)) continue;

            var kindRaw = m.Groups[2].Value.ToUpperInvariant();
            string kind = kindRaw switch
            {
                "PK" or "PEQ" or "MODAL" or "PEAKING" => "PK",
                "LS" or "LSC" or "LOWSHELF" => "LSC",
                "HS" or "HSC" or "HIGHSHELF" => "HSC",
                "LP" or "LPQ" or "LOWPASS" => "LP",
                "HP" or "HPQ" or "HIGHPASS" => "HP",
                _ => "PK"
            };
            double fc = double.Parse(m.Groups[3].Value.Replace(',', '.'), CultureInfo.InvariantCulture);
            double gain = m.Groups[4].Success
                ? double.Parse(m.Groups[4].Value.Replace(',', '.'), CultureInfo.InvariantCulture)
                : 0.0;
            double q = 0.7071;
            if (m.Groups[6].Success)
            {
                double val = double.Parse(m.Groups[6].Value.Replace(',', '.'), CultureInfo.InvariantCulture);
                if (m.Groups[5].Value.StartsWith("BW", StringComparison.OrdinalIgnoreCase) && val > 0)
                {
                    // Convert octave bandwidth N -> Q: Q = sqrt(2^N) / (2^N - 1)
                    double pow2n = Math.Pow(2.0, val);
                    q = pow2n > 1.0001 ? Math.Sqrt(pow2n) / (pow2n - 1.0) : 0.7071;
                }
                else
                {
                    q = Math.Max(0.1, val);
                }
            }
            profile.Bands.Add(new PeqBand(kind, fc, gain, q, curChannel));
        }

        double peakHeadroom = ComputePeqPeakHeadroomDb(profile.Bands);
        profile.PreampDb = hasExplicitPreamp ? explicitPreamp : peakHeadroom;
        profile.EffectivePreampDb = Math.Min(profile.PreampDb, peakHeadroom);
        return profile;
    }

    public static double ComputePeqPeakHeadroomDb(IReadOnlyList<PeqBand> bands, int sampleRate = 48000)
    {
        if (bands.Count == 0) return 0;
        var filters = new List<BiquadFilter>(bands.Count);
        foreach (var b in bands)
        {
            var f = new BiquadFilter();
            ConfigureBiquad(f, b, sampleRate);
            filters.Add(f);
        }

        double maxDb = 0.0;
        // 1/48-octave sweep over 20 Hz..20 kHz matching ShadeTube peqPeakDb()
        double step = Math.Pow(2.0, 1.0 / 48.0);
        for (double f = 20.0; f <= 20000.0; f *= step)
        {
            double magSq = 1.0;
            for (int i = 0; i < filters.Count; i++)
                magSq *= filters[i].EvaluateMagnitudeSquared(f, sampleRate);
            double db = 10.0 * Math.Log10(Math.Max(1e-12, magSq));
            if (db > maxDb) maxDb = db;
        }
        return -maxDb;
    }

    internal static void ConfigureBiquad(BiquadFilter f, PeqBand b, int sampleRate)
    {
        switch (b.Kind)
        {
            case "LSC":
            case "LS":
                f.SetLowShelf(sampleRate, b.FreqHz, b.Q, b.GainDb);
                break;
            case "HSC":
            case "HS":
                f.SetHighShelf(sampleRate, b.FreqHz, b.Q, b.GainDb);
                break;
            case "LP":
            case "LPQ":
                f.SetLowPass(sampleRate, b.FreqHz, b.Q);
                break;
            case "HP":
            case "HPQ":
                f.SetHighPass(sampleRate, b.FreqHz, b.Q);
                break;
            default:
                f.SetPeakingEq(sampleRate, b.FreqHz, b.Q, b.GainDb);
                break;
        }
    }

    public static readonly IReadOnlyList<PeqProfile> BuiltInHeadphones =
    [
        ParseApo("Harman Over-Ear 2018 (Reference)", "Preamp: -4.0 dB\nFilter 1: ON LSC Fc 105 Hz Gain 4.0 dB Q 0.71\nFilter 2: ON PK Fc 2500 Hz Gain 2.5 dB Q 1.2"),
        ParseApo("Sony WH-1000XM5 (AutoEq)", "Preamp: -5.4 dB\nFilter 1: ON PK Fc 120 Hz Gain -5.2 dB Q 0.8\nFilter 2: ON PK Fc 1400 Hz Gain 3.4 dB Q 1.1\nFilter 3: ON PK Fc 4800 Hz Gain 4.8 dB Q 1.6"),
        ParseApo("Sony WH-1000XM4 (AutoEq)", "Preamp: -6.1 dB\nFilter 1: ON PK Fc 135 Hz Gain -5.8 dB Q 0.75\nFilter 2: ON PK Fc 2900 Hz Gain 4.2 dB Q 1.4\nFilter 3: ON PK Fc 6200 Hz Gain 3.1 dB Q 1.8"),
        ParseApo("Apple AirPods Pro 2 (AutoEq)", "Preamp: -3.2 dB\nFilter 1: ON PK Fc 210 Hz Gain -1.8 dB Q 1.1\nFilter 2: ON PK Fc 3200 Hz Gain 2.8 dB Q 1.5\nFilter 3: ON PK Fc 7800 Hz Gain -2.4 dB Q 2.0"),
        ParseApo("Apple AirPods Max (AutoEq)", "Preamp: -4.8 dB\nFilter 1: ON PK Fc 90 Hz Gain 2.2 dB Q 0.8\nFilter 2: ON PK Fc 3100 Hz Gain 4.5 dB Q 1.4\nFilter 3: ON PK Fc 6500 Hz Gain -3.5 dB Q 1.9"),
        ParseApo("Sennheiser HD 600 (AutoEq)", "Preamp: -5.5 dB\nFilter 1: ON LSC Fc 105 Hz Gain 5.5 dB Q 0.70\nFilter 2: ON PK Fc 3400 Hz Gain -2.2 dB Q 2.1\nFilter 3: ON HSC Fc 9500 Hz Gain 2.0 dB Q 0.71"),
        ParseApo("Sennheiser HD 650 / HD 6XX (AutoEq)", "Preamp: -5.8 dB\nFilter 1: ON LSC Fc 105 Hz Gain 5.8 dB Q 0.70\nFilter 2: ON PK Fc 220 Hz Gain -2.0 dB Q 1.0\nFilter 3: ON HSC Fc 8000 Hz Gain 3.2 dB Q 0.71"),
        ParseApo("Audio-Technica ATH-M50x (AutoEq)", "Preamp: -4.9 dB\nFilter 1: ON PK Fc 140 Hz Gain -3.2 dB Q 0.9\nFilter 2: ON PK Fc 1800 Hz Gain 3.4 dB Q 1.3\nFilter 3: ON PK Fc 9800 Hz Gain -3.8 dB Q 1.7"),
        ParseApo("Beyerdynamic DT 770 Pro 80 Ohm (AutoEq)", "Preamp: -5.2 dB\nFilter 1: ON PK Fc 210 Hz Gain 2.4 dB Q 1.1\nFilter 2: ON PK Fc 3900 Hz Gain 3.2 dB Q 1.4\nFilter 3: ON PK Fc 8300 Hz Gain -5.4 dB Q 2.6"),
        ParseApo("Beyerdynamic DT 990 Pro 250 Ohm (AutoEq)", "Preamp: -6.2 dB\nFilter 1: ON LSC Fc 105 Hz Gain 3.5 dB Q 0.71\nFilter 2: ON PK Fc 8600 Hz Gain -6.5 dB Q 2.4"),
        ParseApo("Bose QuietComfort Ultra (AutoEq)", "Preamp: -4.5 dB\nFilter 1: ON PK Fc 110 Hz Gain -3.4 dB Q 0.85\nFilter 2: ON PK Fc 2700 Hz Gain 3.6 dB Q 1.3"),
        ParseApo("Moondrop Blessing 3 (AutoEq)", "Preamp: -2.8 dB\nFilter 1: ON LSC Fc 110 Hz Gain 2.6 dB Q 0.71\nFilter 2: ON PK Fc 11500 Hz Gain -2.1 dB Q 2.2")
    ];

    public static IReadOnlyList<PeqProfile> GetAllProfiles()
    {
        var list = new List<PeqProfile>(BuiltInHeadphones);
        try
        {
            var dir = System.IO.Path.Combine(Core.Storage.AppPaths.BaseDir, "autoeq");
            if (System.IO.Directory.Exists(dir))
            {
                foreach (var file in System.IO.Directory.GetFiles(dir, "*.txt"))
                {
                    var name = System.IO.Path.GetFileNameWithoutExtension(file);
                    if (list.Exists(p => p.Name.Equals(name, StringComparison.OrdinalIgnoreCase))) continue;
                    var p = ParseApo(name, System.IO.File.ReadAllText(file));
                    if (p.Bands.Count > 0) list.Add(p);
                }
            }
            if (System.IO.Directory.Exists(Core.Storage.AppPaths.AutoEqCacheDir))
            {
                foreach (var file in System.IO.Directory.GetFiles(Core.Storage.AppPaths.AutoEqCacheDir, "*.txt"))
                {
                    var text = System.IO.File.ReadAllText(file);
                    string name = "";
                    var firstLine = text.Split('\n')[0].Trim();
                    if (firstLine.StartsWith("# Profile:", StringComparison.OrdinalIgnoreCase))
                        name = firstLine[10..].Trim();
                    if (string.IsNullOrEmpty(name))
                        name = System.IO.Path.GetFileNameWithoutExtension(file);
                    if (list.Exists(p => p.Name.Equals(name, StringComparison.OrdinalIgnoreCase))) continue;
                    var p = ParseApo(name, text);
                    if (p.Bands.Count > 0) list.Add(p);
                }
            }
        }
        catch { }
        return list;
    }

    public static PeqProfile? ImportApoFile(string sourcePath)
    {
        try
        {
            var name = System.IO.Path.GetFileNameWithoutExtension(sourcePath);
            var text = System.IO.File.ReadAllText(sourcePath);
            var prof = ParseApo(name, text);
            if (prof.Bands.Count == 0) return null;
            var dir = System.IO.Path.Combine(Core.Storage.AppPaths.BaseDir, "autoeq");
            System.IO.Directory.CreateDirectory(dir);
            System.IO.File.Copy(sourcePath, System.IO.Path.Combine(dir, System.IO.Path.GetFileName(sourcePath)), true);
            return prof;
        }
        catch { return null; }
    }
}

public sealed class ParametricEqProcessor
{
    private readonly List<(BiquadFilter Filter, char Channel)> _filters = [];
    private float _preampGain = 1.0f;
    private double _preampDb;
    private int _sampleRate = 48000;
    private bool _active;

    public bool IsActive => _active;
    public double EffectivePreampDb => _preampDb;

    public void SetProfile(PeqProfile? profile, int sampleRate)
    {
        _sampleRate = Math.Max(8000, sampleRate);
        _filters.Clear();
        if (profile == null || profile.Bands.Count == 0)
        {
            _active = false;
            _preampDb = 0;
            _preampGain = 1.0f;
            return;
        }
        _preampDb = profile.EffectivePreampDb != 0 ? profile.EffectivePreampDb : profile.PreampDb;
        _preampGain = (float)Math.Pow(10.0, _preampDb / 20.0);
        foreach (var b in profile.Bands)
        {
            var f = new BiquadFilter();
            PeqProfile.ConfigureBiquad(f, b, _sampleRate);
            _filters.Add((f, b.Channel));
        }
        _active = true;
    }

    public double EvaluateResponseDb(double freqHz)
    {
        if (!_active) return 0.0;
        double magSq = 1.0;
        for (int i = 0; i < _filters.Count; i++)
            magSq *= _filters[i].Filter.EvaluateMagnitudeSquared(freqHz, _sampleRate);
        return 10.0 * Math.Log10(Math.Max(1e-12, magSq)) + _preampDb;
    }

    public void Process(Span<float> interleavedStereo)
    {
        if (!_active) return;
        for (int i = 0; i < interleavedStereo.Length; i++)
            interleavedStereo[i] *= _preampGain;
        for (int i = 0; i < _filters.Count; i++)
            _filters[i].Filter.ProcessStereo(interleavedStereo, _filters[i].Channel);
    }
}
