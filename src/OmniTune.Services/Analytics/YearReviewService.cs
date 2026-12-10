using System;
using System.Collections.Generic;
using System.Linq;
using OmniTune.Core.Models;

namespace OmniTune.Services.Analytics;

public sealed class YearReviewSummary
{
    public int Year { get; set; } // 0 = Rolling last 12 months
    public bool Rolling { get; set; }
    public long TotalMs { get; set; }
    public int Streams { get; set; }
    public int DaysInPeriod { get; set; }
    public int ActiveDays { get; set; }
    public int DistinctTracks { get; set; }
    public int DistinctArtists { get; set; }
    public int DistinctAlbums { get; set; }
    public List<(Track Track, int Streams, long ListenedMs)> TopTracks { get; set; } = [];
    public List<(string Name, int Streams, long ListenedMs)> TopArtists { get; set; } = [];
    public List<(string AlbumName, string ArtistLine, string CoverUrl, int Streams, long ListenedMs)> TopAlbums { get; set; } = [];
    public List<(string Genre, long ListenedMs, int Streams)> TopGenres { get; set; } = [];
    public List<Track> TopPlaylistTracks { get; set; } = [];
    public long[] MonthMs { get; set; } = new long[12];
    public string[] MonthLabels { get; set; } = new string[12];
    public int TopMonthIndex { get; set; } = -1;
    public long[] HourMs { get; set; } = new long[24];
    public int TopHour { get; set; } = -1;
    public long[] DaypartMs { get; set; } = new long[4]; // Night 0-6, Morning 6-12, Afternoon 12-18, Evening 18-24
    public int TopDaypart { get; set; } = -1;
    public long[] WeekdayMs { get; set; } = new long[7]; // Monday=0 .. Sunday=6
    public int TopWeekday { get; set; } = -1;
    public long WeekMs { get; set; }
    public int LongestStreakDays { get; set; }
    public DateTime? StreakStart { get; set; }
    public DateTime? StreakEnd { get; set; }
    public DateTime? BusiestDay { get; set; }
    public long BusiestDayMs { get; set; }
    public int BusiestDayStreams { get; set; }
    public int NewTracksCount { get; set; }
    public int NewArtistsCount { get; set; }
    public (string Name, int Streams)? TopNewArtist { get; set; }
    public long TopNewArtistMs { get; set; }
    public ListeningEvent? FirstStream { get; set; }
}

public static class YearReviewService
{
    public const int RollingYear = 0;
    public const int MinStreams = 30;
    public const int MaxGenres = 5;
    public const int GenresPerArtist = 3;
    public const double MinGenreCoverage = 0.25;
    public const int MinGenres = 3;

    public static List<int> GetAvailableYears(IReadOnlyList<ListeningEvent> events, int minStreams = MinStreams)
    {
        var result = new List<int>();
        if (events.Count == 0) return result;
        var now = DateTimeOffset.UtcNow;
        long rollingCutoff = now.AddMonths(-12).ToUnixTimeSeconds();
        if (events.Count(e => e.StartedAtUnix >= rollingCutoff && AnalyticsService.CountsAsStream(e.PlayedMs, e.DurationMs)) >= minStreams)
            result.Add(RollingYear);

        var years = events
            .Where(e => AnalyticsService.CountsAsStream(e.PlayedMs, e.DurationMs))
            .GroupBy(e => DateTimeOffset.FromUnixTimeSeconds(e.StartedAtUnix).ToLocalTime().Year)
            .Where(g => g.Count() >= minStreams)
            .Select(g => g.Key)
            .OrderByDescending(y => y);
        result.AddRange(years);
        return result;
    }

    public static YearReviewSummary Build(
        IReadOnlyList<ListeningEvent> allEvents,
        int year,
        Func<string, IReadOnlyList<string>>? artistGenresLookup = null)
    {
        var nowLocal = DateTimeOffset.Now;
        DateTime fromDate, toDate;
        if (year == 0)
        {
            toDate = nowLocal.Date.AddDays(1);
            fromDate = new DateTime(nowLocal.Year, nowLocal.Month, 1).AddMonths(-11);
        }
        else
        {
            fromDate = new DateTime(year, 1, 1);
            toDate = year == nowLocal.Year ? nowLocal.Date.AddDays(1) : new DateTime(year + 1, 1, 1);
        }

        long fromUnix = new DateTimeOffset(fromDate).ToUnixTimeSeconds();
        long toUnix = new DateTimeOffset(toDate).ToUnixTimeSeconds();

        // First-seen date per song & artist across ALL history for discoveries
        var firstTrackSeen = new Dictionary<string, long>(StringComparer.OrdinalIgnoreCase);
        var firstArtistSeen = new Dictionary<string, long>(StringComparer.OrdinalIgnoreCase);
        foreach (var ev in allEvents.Where(e => AnalyticsService.CountsAsStream(e.PlayedMs, e.DurationMs)))
        {
            var tk = $"{ev.TrackName.Trim()}|{ev.ArtistName.Split(',')[0].Trim()}";
            var ak = ev.ArtistName.Split(',')[0].Trim();
            if (!firstTrackSeen.ContainsKey(tk) || ev.StartedAtUnix < firstTrackSeen[tk])
                firstTrackSeen[tk] = ev.StartedAtUnix;
            if (!string.IsNullOrEmpty(ak) && (!firstArtistSeen.ContainsKey(ak) || ev.StartedAtUnix < firstArtistSeen[ak]))
                firstArtistSeen[ak] = ev.StartedAtUnix;
        }

        var inPeriod = allEvents.Where(e => e.StartedAtUnix >= fromUnix && e.StartedAtUnix < toUnix).ToList();
        var streams = inPeriod.Where(e => AnalyticsService.CountsAsStream(e.PlayedMs, e.DurationMs)).OrderBy(e => e.StartedAtUnix).ToList();

        var summary = new YearReviewSummary
        {
            Year = year,
            Rolling = year == 0,
            TotalMs = inPeriod.Sum(e => e.PlayedMs),
            Streams = streams.Count,
            DaysInPeriod = Math.Max(1, (int)(toDate - fromDate).TotalDays),
            FirstStream = streams.FirstOrDefault()
        };

        // Top lists
        var trackGroups = streams
            .GroupBy(e => $"{e.TrackName.Trim().ToLowerInvariant()}|{e.ArtistName.Split(',')[0].Trim().ToLowerInvariant()}")
            .Select(g =>
            {
                var rep = g.OrderByDescending(x => x.CoverUrl.Length).First();
                return (Track: new Track
                {
                    Id = rep.TrackId,
                    Name = rep.TrackName,
                    Artists = [new ArtistRef { Id = rep.ArtistId, Name = rep.ArtistName }],
                    Album = new AlbumRef
                    {
                        Id = rep.AlbumId,
                        Name = rep.AlbumName,
                        Images = string.IsNullOrEmpty(rep.CoverUrl) ? [] : [new MediaImage { Url = rep.CoverUrl, Width = 300, Height = 300 }]
                    }
                }, Streams: g.Count(), ListenedMs: g.Sum(x => x.PlayedMs));
            })
            .OrderByDescending(x => x.Streams).ThenByDescending(x => x.ListenedMs).ToList();

        var artistGroups = streams
            .GroupBy(e => e.ArtistName.Split(',')[0].Trim(), StringComparer.OrdinalIgnoreCase)
            .Where(g => !string.IsNullOrWhiteSpace(g.Key))
            .Select(g => (Name: g.Key, Streams: g.Count(), ListenedMs: g.Sum(x => x.PlayedMs)))
            .OrderByDescending(x => x.Streams).ThenByDescending(x => x.ListenedMs).ToList();

        var albumGroups = streams
            .Where(e => !string.IsNullOrWhiteSpace(e.AlbumName))
            .GroupBy(e => string.IsNullOrEmpty(e.AlbumId) ? e.AlbumName.ToLowerInvariant() : e.AlbumId)
            .Select(g => (
                AlbumName: g.First().AlbumName,
                ArtistLine: g.First().ArtistName,
                CoverUrl: g.FirstOrDefault(x => !string.IsNullOrEmpty(x.CoverUrl))?.CoverUrl ?? "",
                Streams: g.Count(),
                ListenedMs: g.Sum(x => x.PlayedMs)))
            .OrderByDescending(x => x.Streams).ThenByDescending(x => x.ListenedMs).ToList();

        summary.DistinctTracks = trackGroups.Count;
        summary.DistinctArtists = artistGroups.Count;
        summary.DistinctAlbums = albumGroups.Count;
        summary.TopTracks = trackGroups.Take(5).ToList();
        summary.TopPlaylistTracks = trackGroups.Take(50).Select(x => x.Track).ToList();
        summary.TopArtists = artistGroups.Take(5).ToList();
        summary.TopAlbums = albumGroups.Take(5).ToList();

        // Month labels
        for (int i = 0; i < 12; i++)
        {
            var dt = year == 0 ? fromDate.AddMonths(i) : new DateTime(year, i + 1, 1);
            summary.MonthLabels[i] = dt.ToString("MMM");
        }

        // Day-by-day stats, streak, hours, months
        var dailyMs = new Dictionary<DateTime, long>();
        var dailyStreams = new Dictionary<DateTime, int>();
        foreach (var ev in inPeriod)
        {
            var dt = DateTimeOffset.FromUnixTimeSeconds(ev.StartedAtUnix).ToLocalTime().DateTime;
            int wd = ((int)dt.DayOfWeek + 6) % 7;
            summary.WeekdayMs[wd] += ev.PlayedMs;
            summary.HourMs[dt.Hour] += ev.PlayedMs;
            summary.DaypartMs[dt.Hour / 6] += ev.PlayedMs;
            int mIdx = year == 0
                ? (dt.Year - fromDate.Year) * 12 + (dt.Month - fromDate.Month)
                : dt.Month - 1;
            if (mIdx is >= 0 and < 12) summary.MonthMs[mIdx] += ev.PlayedMs;

            dailyMs[dt.Date] = dailyMs.GetValueOrDefault(dt.Date) + ev.PlayedMs;
            if (AnalyticsService.CountsAsStream(ev.PlayedMs))
                dailyStreams[dt.Date] = dailyStreams.GetValueOrDefault(dt.Date) + 1;
        }

        summary.ActiveDays = dailyStreams.Count;
        var sortedStreamDays = dailyStreams.Keys.OrderBy(d => d).ToList();
        int curRun = 0, bestRun = 0;
        DateTime? curStart = null, bestStart = null, bestEnd = null, prevDay = null;
        foreach (var d in sortedStreamDays)
        {
            if (prevDay.HasValue && (d - prevDay.Value).Days == 1)
                curRun++;
            else
            {
                curRun = 1;
                curStart = d;
            }
            if (curRun > bestRun) { bestRun = curRun; bestStart = curStart; bestEnd = d; }
            prevDay = d;
        }
        summary.LongestStreakDays = bestRun;
        summary.StreakStart = bestStart;
        summary.StreakEnd = bestEnd;

        if (dailyMs.Count > 0)
        {
            var busiest = dailyMs.OrderByDescending(kv => kv.Value).First();
            summary.BusiestDay = busiest.Key;
            summary.BusiestDayMs = busiest.Value;
            summary.BusiestDayStreams = dailyStreams.GetValueOrDefault(busiest.Key);
        }

        summary.TopMonthIndex = ArgMax(summary.MonthMs);
        summary.TopHour = ArgMax(summary.HourMs);
        summary.TopDaypart = ArgMax(summary.DaypartMs);
        summary.TopWeekday = ArgMax(summary.WeekdayMs);

        summary.NewTracksCount = firstTrackSeen.Count(kv => kv.Value >= fromUnix && kv.Value < toUnix);
        var newArtists = firstArtistSeen.Where(kv => kv.Value >= fromUnix && kv.Value < toUnix).Select(kv => kv.Key).ToHashSet(StringComparer.OrdinalIgnoreCase);
        summary.NewArtistsCount = newArtists.Count;
        var topNew = artistGroups.FirstOrDefault(a => newArtists.Contains(a.Name));
        if (!string.IsNullOrEmpty(topNew.Name))
        {
            summary.TopNewArtist = (topNew.Name, topNew.Streams);
            summary.TopNewArtistMs = topNew.ListenedMs;
        }

        // Top Genres across artist tags (requires >= 25% stream coverage and >= 3 genres)
        if (artistGenresLookup != null && streams.Count > 0)
        {
            var genreTotals = new Dictionary<string, (long Ms, int Streams)>(StringComparer.OrdinalIgnoreCase);
            int taggedStreams = 0;
            foreach (var ag in artistGroups)
            {
                var tags = artistGenresLookup(ag.Name).Where(t => !string.IsNullOrWhiteSpace(t)).Take(GenresPerArtist).ToList();
                if (tags.Count == 0) continue;
                taggedStreams += ag.Streams;
                long shareMs = Math.Max(1, ag.ListenedMs / tags.Count);
                foreach (var gTag in tags)
                {
                    var key = System.Globalization.CultureInfo.InvariantCulture.TextInfo.ToTitleCase(gTag.Trim().ToLowerInvariant());
                    var cur = genreTotals.GetValueOrDefault(key);
                    genreTotals[key] = (cur.Ms + shareMs, cur.Streams + ag.Streams);
                }
            }
            if ((double)taggedStreams / streams.Count >= MinGenreCoverage && genreTotals.Count >= MinGenres)
            {
                summary.TopGenres = genreTotals
                    .Select(kv => (Genre: kv.Key, kv.Value.Ms, kv.Value.Streams))
                    .OrderByDescending(x => x.Ms)
                    .ThenByDescending(x => x.Streams)
                    .Take(MaxGenres)
                    .ToList();
            }
        }

        summary.WeekMs = summary.TotalMs * 7 / Math.Max(1, summary.DaysInPeriod);
        return summary;
    }

    private static int ArgMax(long[] arr)
    {
        int best = -1;
        long max = 0;
        for (int i = 0; i < arr.Length; i++)
            if (arr[i] > max) { max = arr[i]; best = i; }
        return best;
    }
}
