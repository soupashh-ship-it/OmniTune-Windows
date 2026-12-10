using System;
using System.Collections.Generic;
using System.Linq;
using System.Text.Json.Serialization;

namespace OmniTune.Core.Models;

public sealed class MediaImage
{
    public string Url { get; set; } = "";
    public int Width { get; set; }
    public int Height { get; set; }

    public static MediaImage? Pick(IReadOnlyList<MediaImage>? images, int minWidth)
    {
        if (images == null || images.Count == 0) return null;
        var sorted = images.Where(i => !string.IsNullOrEmpty(i.Url)).OrderBy(i => i.Width).ToList();
        if (sorted.Count == 0) return null;
        return sorted.FirstOrDefault(i => i.Width >= minWidth) ?? sorted.Last();
    }
}

public sealed class ArtistRef
{
    public string Id { get; set; } = "";
    public string Name { get; set; } = "";
}

public sealed class AlbumRef
{
    public string Id { get; set; } = "";
    public string Name { get; set; } = "";
    public List<MediaImage> Images { get; set; } = [];
}

public sealed class Track
{
    public string Id { get; set; } = "";
    public string VideoId { get; set; } = "";
    public string Name { get; set; } = "";
    public List<ArtistRef> Artists { get; set; } = [];
    public AlbumRef Album { get; set; } = new();
    public int DurationMs { get; set; }
    public bool ExplicitContent { get; set; }
    public bool Playable { get; set; } = true;
    public long AddedAt { get; set; }
    public int TrackNumber { get; set; }
    public int DiscNumber { get; set; }
    public int Year { get; set; }
    public string AlbumArtist { get; set; } = "";
    public long ListenCount { get; set; }
    public string Uid { get; set; } = "";
    public bool Recommended { get; set; }
    public bool Queued { get; set; }

    // Extended local/metadata fields
    public string? LocalPath { get; set; }
    public double? Bpm { get; set; }
    public string? MusicalKey { get; set; } // e.g. "A min"
    public string? CamelotKey { get; set; } // e.g. "8A"
    public double? Energy { get; set; }
    public float? ReplayGainDb { get; set; }
    public float? ReplayGainPeak { get; set; }
    public List<string> Genres { get; set; } = [];
    public bool IsAiArtist { get; set; }
    public bool IsPodcast { get; set; }
    public bool IsRadio { get; set; }
    public string? PodcastFeedUrl { get; set; }
    public string? StreamUrl { get; set; }
    public string AddedBy { get; set; } = "";

    [JsonIgnore]
    public string ArtistLine => Artists.Count > 0
        ? string.Join(", ", Artists.Select(a => a.Name).Where(n => !string.IsNullOrWhiteSpace(n)))
        : "Unknown Artist";

    public Track Clone(bool? queued = null, bool? recommended = null) => new()
    {
        Id = Id,
        VideoId = VideoId,
        Name = Name,
        Artists = Artists.Select(a => new ArtistRef { Id = a.Id, Name = a.Name }).ToList(),
        Album = new AlbumRef { Id = Album.Id, Name = Album.Name, Images = [.. Album.Images] },
        DurationMs = DurationMs,
        ExplicitContent = ExplicitContent,
        Playable = Playable,
        AddedAt = AddedAt,
        TrackNumber = TrackNumber,
        DiscNumber = DiscNumber,
        Year = Year,
        AlbumArtist = AlbumArtist,
        ListenCount = ListenCount,
        Uid = Uid,
        Recommended = recommended ?? Recommended,
        Queued = queued ?? Queued,
        LocalPath = LocalPath,
        Bpm = Bpm,
        MusicalKey = MusicalKey,
        CamelotKey = CamelotKey,
        Energy = Energy,
        ReplayGainDb = ReplayGainDb,
        ReplayGainPeak = ReplayGainPeak,
        Genres = [.. Genres],
        IsAiArtist = IsAiArtist,
        IsPodcast = IsPodcast,
        IsRadio = IsRadio,
        PodcastFeedUrl = PodcastFeedUrl,
        StreamUrl = StreamUrl,
        AddedBy = AddedBy
    };
}

public sealed class Artist
{
    public string Id { get; set; } = "";
    public string Name { get; set; } = "";
    public string Type { get; set; } = "";
    public string Country { get; set; } = "";
    public string Disambiguation { get; set; } = "";
    public string BeginYear { get; set; } = "";
    public List<string> Tags { get; set; } = [];
    public List<MediaImage> Images { get; set; } = [];
    public long ListenCount { get; set; }
    public string Bio { get; set; } = "";
    public long MonthlyListeners { get; set; }
    public bool IsVerified { get; set; }
}

public sealed class Album
{
    public string Id { get; set; } = "";
    public string ReleaseId { get; set; } = "";
    public string Name { get; set; } = "";
    public string PrimaryType { get; set; } = "Album";
    public List<string> SecondaryTypes { get; set; } = [];
    public List<ArtistRef> Artists { get; set; } = [];
    public List<MediaImage> Images { get; set; } = [];
    public string FirstReleaseDate { get; set; } = "";
    public string Label { get; set; } = "";
    public int TotalTracks { get; set; }
    public List<Track> Tracks { get; set; } = [];

    [JsonIgnore]
    public string Year => FirstReleaseDate.Length >= 4 ? FirstReleaseDate[..4] : "";

    [JsonIgnore]
    public string ArtistLine => Artists.Count > 0
        ? string.Join(", ", Artists.Select(a => a.Name))
        : "";
}

public sealed class Playlist
{
    public string Id { get; set; } = "";
    public string Name { get; set; } = "";
    public string Description { get; set; } = "";
    public List<MediaImage> Images { get; set; } = [];
    public int TotalTracks { get; set; }
    public long CreatedAt { get; set; }
    public bool CountKnown { get; set; } = true;
    public string OwnerId { get; set; } = "";
    public string OwnerName { get; set; } = "";
    public bool Editable { get; set; }
    public bool Owned { get; set; }
    public string? FolderId { get; set; }
    public string ContinuationToken { get; set; } = "";
    public bool ContinuationInUrl { get; set; } = true;
    public List<Track> Tracks { get; set; } = [];
}

public sealed class PlaylistFolder
{
    public string Id { get; set; } = "";
    public string Name { get; set; } = "";
    public List<string> PlaylistIds { get; set; } = [];
}

public sealed class PodcastShow
{
    public string Id { get; set; } = "";
    public string FeedUrl { get; set; } = "";
    public string Name { get; set; } = "";
    public string Publisher { get; set; } = "";
    public string Description { get; set; } = "";
    public List<MediaImage> Images { get; set; } = [];
    public string MediaType { get; set; } = "AUDIO";
    public bool Subscribed { get; set; }
    public bool? TrimSilenceOverride { get; set; }
    public bool? VoiceBoostOverride { get; set; }
    public float? SpeedOverride { get; set; }
    public long SavedTimeMs { get; set; }
    public bool AllowLocal { get; set; }
    public List<PodcastEpisode> Episodes { get; set; } = [];
}

public sealed class PodcastChapter
{
    public string Title { get; set; } = "";
    public long StartMs { get; set; }
    public long EndMs { get; set; }
    public string? ImageUrl { get; set; }
    public string? Url { get; set; }
}

public sealed class TranscriptCue
{
    public long StartMs { get; set; }
    public long EndMs { get; set; }
    public string Speaker { get; set; } = "";
    public string Text { get; set; } = "";
}

public sealed class TranscriptLink
{
    public string Url { get; set; } = "";
    public string MimeType { get; set; } = "";
    public string Language { get; set; } = "";
}

public sealed class PodcastEpisode
{
    public string Id { get; set; } = "";
    public string ShowId { get; set; } = "";
    public string ShowName { get; set; } = "";
    public string Title { get; set; } = "";
    public string Description { get; set; } = "";
    public string AudioUrl { get; set; } = "";
    public string MimeType { get; set; } = "";
    public long LengthBytes { get; set; }
    public long PublishedAt { get; set; }
    public int SeasonNumber { get; set; }
    public int EpisodeNumber { get; set; }
    public bool ExplicitContent { get; set; }
    public int DurationMs { get; set; }
    public long ProgressMs { get; set; }
    public bool Completed { get; set; }
    public string? LocalFile { get; set; }
    public List<MediaImage> Images { get; set; } = [];
    public List<PodcastChapter> Chapters { get; set; } = [];
    public string? ChaptersUrl { get; set; }
    public string? TranscriptUrl { get; set; }
    public List<TranscriptLink> Transcripts { get; set; } = [];

    public Track ToTrack() => new()
    {
        Id = Id,
        Name = Title,
        Artists = [new ArtistRef { Id = ShowId, Name = ShowName }],
        Album = new AlbumRef { Id = ShowId, Name = ShowName, Images = Images },
        DurationMs = DurationMs,
        IsPodcast = true,
        PodcastFeedUrl = ShowId,
        StreamUrl = AudioUrl,
        LocalPath = LocalFile
    };
}

public sealed class RadioStation
{
    public string Uuid { get; set; } = "";
    public string Name { get; set; } = "";
    public string StreamUrl { get; set; } = "";
    public string Homepage { get; set; } = "";
    public string Favicon { get; set; } = "";
    public string Country { get; set; } = "";
    public string CountryCode { get; set; } = "";
    public string State { get; set; } = "";
    public string Language { get; set; } = "";
    public string Codec { get; set; } = "";
    public int Bitrate { get; set; }
    public bool IsHls { get; set; }
    public List<string> Tags { get; set; } = [];
    public int Votes { get; set; }
    public int ClickCount { get; set; }

    public Track ToTrack() => new()
    {
        Id = $"radio:{Uuid}",
        Name = Name,
        Artists = [new ArtistRef { Name = string.IsNullOrEmpty(Country) ? Codec : $"{Country} · {Codec}" }],
        Album = new AlbumRef
        {
            Name = "Live Radio",
            Images = string.IsNullOrEmpty(Favicon) ? [] : [new MediaImage { Url = Favicon }]
        },
        IsRadio = true,
        StreamUrl = StreamUrl
    };
}

public sealed class Profile
{
    public string Id { get; set; } = "";
    public string Username { get; set; } = "";
    public string Name { get; set; } = "";
    public List<MediaImage> Images { get; set; } = [];
    public long Followers { get; set; } = -1;
    public long Following { get; set; } = -1;
    public int PublicPlaylists { get; set; } = -1;
    public bool IsVerified { get; set; }
}

public enum CardKind { Track, Album, Artist, Playlist, Podcast, Radio }

public sealed class CardItem
{
    public CardKind Kind { get; set; } = CardKind.Album;
    public string Id { get; set; } = "";
    public string Title { get; set; } = "";
    public string Subtitle { get; set; } = "";
    public int TrackCount { get; set; } = -1;
    public long RecentAt { get; set; }
    public List<MediaImage> Images { get; set; } = [];
    public Track? Track { get; set; }
    public List<ArtistRef> Artists { get; set; } = [];
}

public sealed class Shelf
{
    public string Id { get; set; } = "";
    public string Title { get; set; } = "";
    public string Label { get; set; } = "";
    public List<CardItem> Items { get; set; } = [];
}

public sealed class ArtistLink
{
    public string Kind { get; set; } = "";
    public string Url { get; set; } = "";
}

public sealed class ArtistPick
{
    public CardItem? Item { get; set; }
    public string Comment { get; set; } = "";
}

public sealed class CityListeners
{
    public string City { get; set; } = "";
    public string Country { get; set; } = "";
    public long Listeners { get; set; }
}

public sealed class Concert
{
    public string Id { get; set; } = "";
    public string Title { get; set; } = "";
    public string StartsAt { get; set; } = "";
    public string City { get; set; } = "";
    public string Venue { get; set; } = "";
    public bool Festival { get; set; }
    public List<string> Artists { get; set; } = [];
    public string TicketUrl { get; set; } = "";
}

public sealed class UpcomingRelease
{
    public string Id { get; set; } = "";
    public string Title { get; set; } = "";
    public string ArtistName { get; set; } = "";
    public string ReleaseDate { get; set; } = "";
    public List<MediaImage> Images { get; set; } = [];
}

public sealed class ArtistPageData
{
    public Artist Artist { get; set; } = new();
    public List<Track> TopTracks { get; set; } = [];
    public List<Album> Albums { get; set; } = [];
    public List<Album> Singles { get; set; } = [];
    public List<Album> Other { get; set; } = [];
    public List<Artist> Similar { get; set; } = [];
    public List<Album> Popular { get; set; } = [];
    public List<Album> Compilations { get; set; } = [];
    public List<Album> AppearsOn { get; set; } = [];
    public Album? LatestRelease { get; set; }
    public ArtistPick? Pick { get; set; }
    public List<ArtistLink> Links { get; set; } = [];
    public List<CityListeners> TopCities { get; set; } = [];
    public List<Concert> Concerts { get; set; } = [];
    public List<UpcomingRelease> Upcoming { get; set; } = [];
    public List<CardItem> FeaturedPlaylists { get; set; } = [];
    public List<MediaImage> HeaderImage { get; set; } = [];
    public List<MediaImage> Gallery { get; set; } = [];
    public List<string> MbGenres { get; set; } = [];
    public int WorldRank { get; set; }
    public long Followers { get; set; }
    public bool Verified { get; set; }
    public int TotalAlbums { get; set; }
    public int TotalSingles { get; set; }
    public int TotalCompilations { get; set; }
    public int TotalAppearsOn { get; set; }
    public string RadioPlaylistId { get; set; } = "";
    public string RadioVideoId { get; set; } = "";
    public string Subscribers { get; set; } = "";
    public string AlbumsBrowseId { get; set; } = "";
    public string AlbumsBrowseParams { get; set; } = "";
    public string SinglesBrowseId { get; set; } = "";
    public string SinglesBrowseParams { get; set; } = "";
    public string SongsPlaylistId { get; set; } = "";
}

public sealed class CreditEntry
{
    public string Name { get; set; } = "";
    public string ArtistId { get; set; } = "";
    public List<string> Roles { get; set; } = [];
}

public sealed class TrackCredits
{
    public string Title { get; set; } = "";
    public string Provider { get; set; } = "";
    public List<string> Performers { get; set; } = [];
    public List<string> Writers { get; set; } = [];
    public List<string> Producers { get; set; } = [];
    public List<CreditEntry> PerformerEntries { get; set; } = [];
    public List<CreditEntry> WriterEntries { get; set; } = [];
    public List<CreditEntry> ProducerEntries { get; set; } = [];
    public List<CreditEntry> EngineerEntries { get; set; } = [];
    public List<CreditEntry> OtherEntries { get; set; } = [];
    public List<string> Sources { get; set; } = [];
    public string Label { get; set; } = "";
    public string Copyright { get; set; } = "";
}

public enum SongRelationKind
{
    Samples,
    SampledIn,
    Interpolates,
    InterpolatedBy,
    CoverOf,
    CoveredBy,
    RemixOf,
    RemixedBy,
    LiveVersionOf,
    PerformedLiveAs
}

public sealed class RelatedSong
{
    public string Title { get; set; } = "";
    public string Artist { get; set; } = "";
    public string MainArtist { get; set; } = "";
    public string ImageUrl { get; set; } = "";
    public int Year { get; set; }
    public string Url { get; set; } = "";
}

public sealed class SongRelationGroup
{
    public SongRelationKind Kind { get; set; }
    public string Label { get; set; } = "";
    public List<RelatedSong> Songs { get; set; } = [];
}

public sealed class SongInfoData
{
    public string Source { get; set; } = "";
    public string Title { get; set; } = "";
    public string Artist { get; set; } = "";
    public string Url { get; set; } = "";
    public string Description { get; set; } = "";
    public List<SongRelationGroup> Relations { get; set; } = [];
}

public enum LyricVoice
{
    One = 0,
    Two = 1,
    Both = 2
}

public sealed class LyricWord
{
    public long StartMs { get; set; }
    public long EndMs { get; set; } = -1;
    public string Text { get; set; } = "";
    public bool IsBackground { get; set; }
}

public sealed class LyricLine
{
    public long TimeMs { get; set; }
    public long EndMs { get; set; } = -1;
    public string Text { get; set; } = "";
    public string? Translation { get; set; }
    public string? Romanization { get; set; }
    public string? Singer { get; set; } // v1 / v2 / both for duets
    public LyricVoice Voice { get; set; } = LyricVoice.One;
    public List<LyricWord> Words { get; set; } = [];
    public string BackgroundText { get; set; } = "";
    public List<LyricWord> BackgroundWords { get; set; } = [];
}

public sealed class LyricsData
{
    public string Source { get; set; } = "";
    public long LrclibId { get; set; }
    public string Language { get; set; } = "";
    public bool Synced { get; set; }
    public bool WordSynced { get; set; }
    public bool Instrumental { get; set; }
    public int OffsetMs { get; set; }
    public List<LyricLine> Lines { get; set; } = [];
    public Dictionary<string, List<string>> Translations { get; set; } = new(StringComparer.OrdinalIgnoreCase);
    public string PlainText { get; set; } = "";

    public bool IsDuet => Lines.Any(l => l.Voice == LyricVoice.Two);
    public bool HasWordTiming => Synced && (WordSynced || Lines.Any(l => l.Words.Count > 0));
}

public enum LyricsChoiceKind { Auto, Lrclib, Spotify, File, None, Source }

public sealed class LyricsChoice
{
    public LyricsChoiceKind Kind { get; set; } = LyricsChoiceKind.Auto;
    public long LrclibId { get; set; }
    public string File { get; set; } = "";
    public string Source { get; set; } = "";
}

public sealed class LyricsSearchHit
{
    public long Id { get; set; }
    public string Title { get; set; } = "";
    public string Artist { get; set; } = "";
    public string Album { get; set; } = "";
    public int DurationSec { get; set; }
    public bool Synced { get; set; }
    public bool Instrumental { get; set; }
    public LyricsData Lyrics { get; set; } = new();
}

public sealed class PlayContext
{
    public string Kind { get; set; } = ""; // "playlist", "album", "artist", "search", "liked", "radio", "local", "smart", "podcast"
    public string Id { get; set; } = "";
    public string Name { get; set; } = "";
}

public sealed class NamedQueue
{
    public string Id { get; set; } = Guid.NewGuid().ToString("N")[..8];
    public string Name { get; set; } = "Queue 1";
    public List<Track> Items { get; set; } = [];
    public List<int> Order { get; set; } = [];
    public int CurrentOrderIndex { get; set; } = -1;
    public long PositionMs { get; set; }
    public bool Shuffle { get; set; }
    public string Repeat { get; set; } = "Off";
    public PlayContext Context { get; set; } = new();
}

public sealed class SmartRule
{
    public string Field { get; set; } = "plays";
    public string Operator { get; set; } = "lt";
    public string Value1 { get; set; } = "10";
    public string Value2 { get; set; } = "";
}

public sealed class SmartRuleGroup
{
    public bool MatchAny { get; set; }
    public List<SmartRule> Rules { get; set; } = [];
}

public sealed class SmartRuleList
{
    public string Id { get; set; } = Guid.NewGuid().ToString("N")[..8];
    public string Name { get; set; } = "New Rule Playlist";
    public bool MatchAll { get; set; } = true;
    public int Limit { get; set; } = 100;
    public string LimitKind { get; set; } = "songs"; // none | songs | minutes
    public string SortBy { get; set; } = "addedAt";
    public bool Descending { get; set; } = true;
    public List<string> Sources { get; set; } = ["liked", "playlists", "albums", "local", "downloads", "history"];
    public List<SmartRule> Rules { get; set; } = [];
    public List<SmartRuleGroup> Groups { get; set; } = [];
    public long CreatedUnix { get; set; } = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
    public long UpdatedUnix { get; set; } = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
    public int LastCount { get; set; }
    public long LastMs { get; set; }
    public List<string> LastCovers { get; set; } = [];
    public bool LastComplete { get; set; } = true;
}

public enum SmartMixKind
{
    Month,
    Best,
    Rediscover,
    Discoveries,
    Forgotten,
    Mix,
    Year
}

public sealed class SmartMix
{
    public string Id { get; set; } = "";
    public SmartMixKind Kind { get; set; }
    public int Number { get; set; }
    public string Name { get; set; } = "";
    public string Subtitle { get; set; } = "";
    public List<Track> Tracks { get; set; } = [];
    public List<bool> FreshFlags { get; set; } = [];
    public List<string> Artists { get; set; } = [];
    public string SeedTrackId { get; set; } = "";
    public string SeedArtistId { get; set; } = "";
    public int Streams { get; set; }
    public int Day { get; set; }
}

public enum StationSeedKind
{
    Artist,
    Track,
    Tag,
    Mood
}

public sealed class StationSeed
{
    public StationSeedKind Kind { get; set; } = StationSeedKind.Artist;
    public string Id { get; set; } = "";
    public string Mbid { get; set; } = "";
    public string Name { get; set; } = "";
    public string ArtistName { get; set; } = "";
    public string ImageUrl { get; set; } = "";
}

public sealed class CustomStation
{
    public string Id { get; set; } = Guid.NewGuid().ToString("N")[..8];
    public string Name { get; set; } = "";
    public List<StationSeed> Seeds { get; set; } = [];
    public double Discovery { get; set; } = 0.45;
    public int EraFrom { get; set; }
    public int EraTo { get; set; }
    public long CreatedUnix { get; set; } = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
    public long UpdatedUnix { get; set; } = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
    public List<string> Covers { get; set; } = [];
}

public sealed class SnoozeEntry
{
    public string Id { get; set; } = "";
    public string Name { get; set; } = "";
    public string ArtistLine { get; set; } = "";
    public string FirstArtist { get; set; } = "";
    public int DurationMs { get; set; }
    public long SnoozedAtUnix { get; set; }
    public long UntilUnix { get; set; }
}

public sealed class ListeningEvent
{
    public string TrackId { get; set; } = "";
    public string TrackName { get; set; } = "";
    public string ArtistName { get; set; } = "";
    public string ArtistId { get; set; } = "";
    public string AlbumName { get; set; } = "";
    public string AlbumId { get; set; } = "";
    public string CoverUrl { get; set; } = "";
    public long StartedAtUnix { get; set; }
    public long PlayedMs { get; set; }
    public int DurationMs { get; set; }
    public string Source { get; set; } = "omnitune";
}

public sealed class YouTubeMatch
{
    public string VideoId { get; set; } = "";
    public string Title { get; set; } = "";
    public string Author { get; set; } = "";
    public int DurationMs { get; set; }
    public double Score { get; set; }
    public string ThumbnailUrl { get; set; } = "";
    public string SourceProvider { get; set; } = "YouTube"; // YouTube | Piped | Invidious | SoundCloud
    public bool UserPinned { get; set; }
    public float? LoudnessDb { get; set; }
    public int Itag { get; set; }
    public string Codec { get; set; } = "";
    public int BitrateKbps { get; set; }
    public long ContentLength { get; set; }
}

public sealed class MoodTile
{
    public string Title { get; set; } = "";
    public string Params { get; set; } = "";
    public string AccentHex { get; set; } = "#2A2A32";
}

public sealed class RecentSearchEntry
{
    public string Kind { get; set; } = "query"; // query | artist | album | playlist | track
    public string Id { get; set; } = "";
    public string Title { get; set; } = "";
    public string Subtitle { get; set; } = "";
    public List<MediaImage> Images { get; set; } = [];
    public long TimestampUnix { get; set; }
}

public sealed class HomeLayoutConfig
{
    public List<CardItem> Pinned { get; set; } = [];
    public List<string> HiddenShelves { get; set; } = [];
    public List<string> ShelfOrder { get; set; } = [];
}
