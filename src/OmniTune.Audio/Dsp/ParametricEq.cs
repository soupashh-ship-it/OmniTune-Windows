using System;
using System.Collections.Generic;
using System.Globalization;
using System.Text.RegularExpressions;

namespace OmniTune.Audio.Dsp;

public sealed record PeqBand(string Kind, double FreqHz, double GainDb, double Q);

public sealed class PeqProfile
{
    public string Name { get; set; } = "";
    public double PreampDb { get; set; }
    public List<PeqBand> Bands { get; set; } = [];

    public static PeqProfile ParseApo(string name, string text)
    {
        var profile = new PeqProfile { Name = name };
        var preampMatch = Regex.Match(text, @"Preamp:\s*([-+]?\d+(?:\.\d+)?)\s*dB", RegexOptions.IgnoreCase);
        if (preampMatch.Success && double.TryParse(preampMatch.Groups[1].Value, CultureInfo.InvariantCulture, out var pre))
            profile.PreampDb = pre;

        var filterRegex = new Regex(
            @"Filter\s*\d*:\s*ON\s+(PK|LSC|HSC|LS|HS)\s+Fc\s+(\d+(?:\.\d+)?)\s*Hz\s+Gain\s+([-+]?\d+(?:\.\d+)?)\s*dB(?:\s+Q\s+(\d+(?:\.\d+)?))?",
            RegexOptions.IgnoreCase);

        foreach (Match m in filterRegex.Matches(text))
        {
            var kind = m.Groups[1].Value.ToUpperInvariant();
            var fc = double.Parse(m.Groups[2].Value, CultureInfo.InvariantCulture);
            var gain = double.Parse(m.Groups[3].Value, CultureInfo.InvariantCulture);
            var q = m.Groups[4].Success ? double.Parse(m.Groups[4].Value, CultureInfo.InvariantCulture) : 0.707;
            profile.Bands.Add(new PeqBand(kind, fc, gain, q));
        }
        return profile;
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
                    var prof = ParseApo(name, System.IO.File.ReadAllText(file));
                    if (prof.Bands.Count > 0) list.Insert(0, prof);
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
    private readonly List<BiquadFilter> _filters = [];
    private float _preampGain = 1.0f;
    private bool _active;

    public void SetProfile(PeqProfile? profile, int sampleRate)
    {
        _filters.Clear();
        if (profile == null || profile.Bands.Count == 0)
        {
            _active = false;
            return;
        }
        _preampGain = (float)Math.Pow(10.0, profile.PreampDb / 20.0);
        foreach (var b in profile.Bands)
        {
            var f = new BiquadFilter();
            if (b.Kind.StartsWith("LS", StringComparison.OrdinalIgnoreCase))
                f.SetLowShelf(sampleRate, b.FreqHz, b.Q, b.GainDb);
            else if (b.Kind.StartsWith("HS", StringComparison.OrdinalIgnoreCase))
                f.SetHighShelf(sampleRate, b.FreqHz, b.Q, b.GainDb);
            else
                f.SetPeakingEq(sampleRate, b.FreqHz, b.Q, b.GainDb);
            _filters.Add(f);
        }
        _active = true;
    }

    public void Process(Span<float> interleavedStereo)
    {
        if (!_active) return;
        for (int i = 0; i < interleavedStereo.Length; i++)
            interleavedStereo[i] *= _preampGain;
        foreach (var f in _filters)
            f.ProcessStereo(interleavedStereo);
    }
}
