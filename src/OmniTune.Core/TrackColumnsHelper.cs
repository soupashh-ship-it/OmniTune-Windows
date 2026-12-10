using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using System.Text.RegularExpressions;

namespace OmniTune.Core;

[Flags]
public enum TrackColumn
{
    None = 0,
    Album = 1,
    Added = 2,
    Year = 4,
    Plays = 8,
    Bpm = 16,
    Key = 32,
    Default = Album | Added | Plays,
    All = Album | Added | Year | Plays | Bpm | Key
}

public enum TrackSortKey
{
    None,
    Title,
    Album,
    Added,
    Year,
    Plays,
    Bpm,
    Key,
    Duration
}

public sealed record BpmPreset(string Id, string Label, double Min, double Max);

public sealed class TrackColumnLayout
{
    public const double PadX = 12;
    public const double Gap = 16;
    public const double NumW = 40;
    public const double ArtW = 40;
    public const double ArtCompactW = 32;
    public const double AddedW = 120;
    public const double YearW = 52;
    public const double PlaysW = 88;
    public const double BpmW = 48;
    public const double KeyW = 52;
    public const double ActionW = 28;
    public const double DurW = 56;
    public const double AlbumMin = 140;
    public const double AlbumMax = 320;

    public bool ShowAlbum { get; init; }
    public bool ShowYear { get; init; }
    public bool ShowAdded { get; init; }
    public bool ShowPlays { get; init; }
    public bool ShowBpm { get; init; }
    public bool ShowKey { get; init; }
    public bool ShowQueueButton { get; init; } = true;
    public double AlbumWidth { get; init; }
}

public static partial class TrackColumnsHelper
{
    public static readonly IReadOnlyList<BpmPreset> Presets =
    [
        new("calm", "Calm (60–90)", 60, 90),
        new("walk", "Walk (100–125)", 100, 125),
        new("upbeat", "Upbeat (125–145)", 125, 145),
        new("run", "Run (150–175)", 150, 175)
    ];

    public static TrackColumn Parse(string? raw)
    {
        if (string.IsNullOrWhiteSpace(raw)) return TrackColumn.Default;
        var trimmed = raw.Trim();
        if (trimmed == "-") return TrackColumn.None;

        var cols = TrackColumn.None;
        foreach (var token in trimmed.Split(',', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries))
        {
            cols |= token.ToLowerInvariant() switch
            {
                "album" => TrackColumn.Album,
                "added" => TrackColumn.Added,
                "year" => TrackColumn.Year,
                "plays" => TrackColumn.Plays,
                "bpm" => TrackColumn.Bpm,
                "key" => TrackColumn.Key,
                _ => TrackColumn.None
            };
        }
        return cols;
    }

    public static string Serialize(TrackColumn cols)
    {
        if (cols == TrackColumn.Default) return "";
        if (cols == TrackColumn.None) return "-";
        var parts = new List<string>(6);
        if (cols.HasFlag(TrackColumn.Album)) parts.Add("album");
        if (cols.HasFlag(TrackColumn.Added)) parts.Add("added");
        if (cols.HasFlag(TrackColumn.Year)) parts.Add("year");
        if (cols.HasFlag(TrackColumn.Plays)) parts.Add("plays");
        if (cols.HasFlag(TrackColumn.Bpm)) parts.Add("bpm");
        if (cols.HasFlag(TrackColumn.Key)) parts.Add("key");
        return string.Join(',', parts);
    }

    public static TrackColumnLayout ComputeLayout(double totalWidth, TrackColumn requested, bool hasPlays, bool compact)
    {
        bool showAlbum = requested.HasFlag(TrackColumn.Album);
        bool showAdded = requested.HasFlag(TrackColumn.Added);
        bool showYear = requested.HasFlag(TrackColumn.Year);
        bool showPlays = hasPlays && requested.HasFlag(TrackColumn.Plays);
        bool showBpm = requested.HasFlag(TrackColumn.Bpm);
        bool showKey = requested.HasFlag(TrackColumn.Key);
        bool showQueue = true;

        double titleMin = compact ? 200 : 240;
        double artW = compact ? TrackColumnLayout.ArtCompactW : TrackColumnLayout.ArtW;

        double FixedWidth()
        {
            double w = TrackColumnLayout.PadX * 2
                + TrackColumnLayout.NumW + TrackColumnLayout.Gap
                + artW + 12 + titleMin
                + TrackColumnLayout.ActionW // heart
                + TrackColumnLayout.Gap + TrackColumnLayout.DurW
                + TrackColumnLayout.Gap + TrackColumnLayout.ActionW; // more
            if (showQueue) w += TrackColumnLayout.ActionW + 4;
            if (showAdded) w += TrackColumnLayout.Gap + TrackColumnLayout.AddedW;
            if (showYear) w += TrackColumnLayout.Gap + TrackColumnLayout.YearW;
            if (showPlays) w += TrackColumnLayout.Gap + TrackColumnLayout.PlaysW;
            if (showBpm) w += TrackColumnLayout.Gap + TrackColumnLayout.BpmW;
            if (showKey) w += TrackColumnLayout.Gap + TrackColumnLayout.KeyW;
            if (showAlbum) w += TrackColumnLayout.Gap + TrackColumnLayout.AlbumMin;
            return w;
        }

        // Collapse order: Plays -> Key -> Bpm -> Year -> Added -> Album -> Queue button
        if (FixedWidth() > totalWidth && showPlays) showPlays = false;
        if (FixedWidth() > totalWidth && showKey) showKey = false;
        if (FixedWidth() > totalWidth && showBpm) showBpm = false;
        if (FixedWidth() > totalWidth && showYear) showYear = false;
        if (FixedWidth() > totalWidth && showAdded) showAdded = false;
        if (FixedWidth() > totalWidth && showAlbum) showAlbum = false;
        if (FixedWidth() > totalWidth && showQueue) showQueue = false;

        double albumW = 0;
        if (showAlbum)
        {
            double rem = Math.Max(0, totalWidth - (FixedWidth() - TrackColumnLayout.AlbumMin));
            albumW = Math.Clamp(rem * 0.36, TrackColumnLayout.AlbumMin, TrackColumnLayout.AlbumMax);
        }

        return new TrackColumnLayout
        {
            ShowAlbum = showAlbum,
            ShowAdded = showAdded,
            ShowYear = showYear,
            ShowPlays = showPlays,
            ShowBpm = showBpm,
            ShowKey = showKey,
            ShowQueueButton = showQueue,
            AlbumWidth = albumW
        };
    }

    public static string ExtractSearchFilters(string query, out (double Min, double Max)? bpmRange, out string? genreFilter)
    {
        bpmRange = null;
        genreFilter = null;
        if (string.IsNullOrWhiteSpace(query)) return "";

        var rem = query;
        var bpmMatch = Regex.Match(rem, @"(?:^|\s)bpm:([<>]?\d+(?:-\d+)?)", RegexOptions.IgnoreCase);
        if (bpmMatch.Success)
        {
            var raw = bpmMatch.Groups[1].Value;
            if (raw.Contains('-'))
            {
                var p = raw.Split('-');
                if (double.TryParse(p[0], NumberStyles.Any, CultureInfo.InvariantCulture, out var a) &&
                    double.TryParse(p[1], NumberStyles.Any, CultureInfo.InvariantCulture, out var b))
                    bpmRange = (Math.Min(a, b), Math.Max(a, b));
            }
            else if (raw.StartsWith('>') && double.TryParse(raw[1..], NumberStyles.Any, CultureInfo.InvariantCulture, out var gt))
            {
                bpmRange = (gt + 0.5, 999);
            }
            else if (raw.StartsWith('<') && double.TryParse(raw[1..], NumberStyles.Any, CultureInfo.InvariantCulture, out var lt))
            {
                bpmRange = (1, Math.Max(1, lt - 0.5));
            }
            else if (double.TryParse(raw, NumberStyles.Any, CultureInfo.InvariantCulture, out var exact))
            {
                bpmRange = (exact * 0.98, exact * 1.02);
            }
            rem = (rem[..bpmMatch.Index] + " " + rem[(bpmMatch.Index + bpmMatch.Length)..]).Trim();
        }

        var gMatch = Regex.Match(rem, @"(?:^|\s)(?:genre|tür):(""[^""]+""|\S+)", RegexOptions.IgnoreCase);
        if (gMatch.Success)
        {
            genreFilter = gMatch.Groups[1].Value.Trim('"');
            rem = (rem[..gMatch.Index] + " " + rem[(gMatch.Index + gMatch.Length)..]).Trim();
        }
        return Regex.Replace(rem, @"\s+", " ").Trim();
    }
}
