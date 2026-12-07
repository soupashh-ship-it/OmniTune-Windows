using System;
using System.Collections.Generic;
using System.Net.Http;
using System.Text.Json;
using System.Threading;
using System.Threading.Tasks;
using OmniTune.Core;
using OmniTune.Core.Models;

namespace OmniTune.Services.MusicBrainz;

public sealed class MusicBrainzClient
{
    private const string MbBase = "https://musicbrainz.org/ws/2";
    private DateTime _lastReqUtc = DateTime.MinValue;
    private readonly SemaphoreSlim _rateGate = new(1, 1);

    private async Task<JsonDocument?> GetMbAsync(string path, CancellationToken ct)
    {
        await _rateGate.WaitAsync(ct);
        try
        {
            var elapsed = (DateTime.UtcNow - _lastReqUtc).TotalMilliseconds;
            if (elapsed < 1050) await Task.Delay((int)(1050 - elapsed), ct);
            _lastReqUtc = DateTime.UtcNow;

            using var req = new HttpRequestMessage(HttpMethod.Get, $"{MbBase}/{path}&fmt=json");
            req.Headers.UserAgent.ParseAdd("OmniTune/0.14.6 (https://github.com/soupashh-ship-it/OmniTune-Windows)");
            using var resp = await HttpHelper.Client.SendAsync(req, ct);
            if (!resp.IsSuccessStatusCode) return null;
            return JsonDocument.Parse(await resp.Content.ReadAsStringAsync(ct));
        }
        catch { return null; }
        finally { _rateGate.Release(); }
    }

    public async Task<List<Track>> SearchRecordingsAsync(string query, int limit = 20, CancellationToken ct = default)
    {
        var list = new List<Track>();
        using var doc = await GetMbAsync($"recording/?query={Uri.EscapeDataString(query)}&limit={limit}", ct);
        if (doc == null) return list;

        if (doc.RootElement.TryGetProperty("recordings", out var recs))
        {
            foreach (var r in recs.EnumerateArray())
            {
                var id = r.GetProperty("id").GetString() ?? "";
                var title = r.GetProperty("title").GetString() ?? "";
                int dur = r.TryGetProperty("length", out var len) && len.ValueKind == JsonValueKind.Number ? len.GetInt32() : 0;

                var artists = new List<ArtistRef>();
                if (r.TryGetProperty("artist-credit", out var ac))
                {
                    foreach (var c in ac.EnumerateArray())
                    {
                        if (c.TryGetProperty("artist", out var art))
                        {
                            artists.Add(new ArtistRef
                            {
                                Id = art.GetProperty("id").GetString() ?? "",
                                Name = art.GetProperty("name").GetString() ?? ""
                            });
                        }
                    }
                }

                var album = new AlbumRef();
                if (r.TryGetProperty("releases", out var rels) && rels.GetArrayLength() > 0)
                {
                    var rel = rels[0];
                    album.Name = rel.TryGetProperty("title", out var rt) ? (rt.GetString() ?? "") : "";
                    if (rel.TryGetProperty("release-group", out var rg) && rg.TryGetProperty("id", out var rgId))
                    {
                        album.Id = rgId.GetString() ?? "";
                        album.Images = CoverArt(album.Id);
                    }
                }

                list.Add(new Track { Id = id, Name = title, DurationMs = dur, Artists = artists, Album = album });
            }
        }
        return list;
    }

    public async Task<Album?> GetAlbumAsync(string releaseGroupMbid, CancellationToken ct = default)
    {
        using var rgDoc = await GetMbAsync($"release-group/{releaseGroupMbid}?inc=releases+artists", ct);
        if (rgDoc == null) return null;
        var root = rgDoc.RootElement;
        var album = new Album
        {
            Id = releaseGroupMbid,
            Name = root.TryGetProperty("title", out var t) ? (t.GetString() ?? "Album") : "Album",
            FirstReleaseDate = root.TryGetProperty("first-release-date", out var d) ? (d.GetString() ?? "") : "",
            Images = CoverArt(releaseGroupMbid)
        };
        if (root.TryGetProperty("releases", out var rels) && rels.GetArrayLength() > 0)
        {
            var relId = rels[0].GetProperty("id").GetString() ?? "";
            using var relDoc = await GetMbAsync($"release/{relId}?inc=recordings+artist-credits", ct);
            if (relDoc != null && relDoc.RootElement.TryGetProperty("media", out var media))
            {
                int num = 1;
                foreach (var med in media.EnumerateArray())
                {
                    if (!med.TryGetProperty("tracks", out var trs)) continue;
                    foreach (var tr in trs.EnumerateArray())
                    {
                        var title = tr.TryGetProperty("title", out var tn) ? (tn.GetString() ?? "Track") : "Track";
                        int len = tr.TryGetProperty("length", out var lp) && lp.ValueKind == JsonValueKind.Number ? lp.GetInt32() : 0;
                        album.Tracks.Add(new Track
                        {
                            Id = tr.TryGetProperty("id", out var tid) ? (tid.GetString() ?? "") : "",
                            Name = title,
                            DurationMs = len,
                            TrackNumber = num++,
                            Album = new AlbumRef { Id = album.Id, Name = album.Name, Images = album.Images }
                        });
                    }
                }
            }
        }
        album.TotalTracks = album.Tracks.Count;
        return album;
    }

    public async Task<List<Shelf>> GetOpenCatalogHomeAsync(CancellationToken ct = default)
    {
        var shelves = new List<Shelf>();
        try
        {
            var json = await HttpHelper.Client.GetStringAsync("https://api.listenbrainz.org/1/explore/fresh-releases?days=14", ct);
            using var doc = JsonDocument.Parse(json);
            if (doc.RootElement.TryGetProperty("payload", out var payload) &&
                payload.TryGetProperty("releases", out var releases))
            {
                var shelf = new Shelf { Title = "Fresh Releases", Label = "LISTENBRAINZ · OPEN CATALOG" };
                foreach (var rel in releases.EnumerateArray())
                {
                    var title = rel.TryGetProperty("release_name", out var rn) ? (rn.GetString() ?? "") : "";
                    var artist = rel.TryGetProperty("artist_credit_name", out var an) ? (an.GetString() ?? "") : "";
                    var rgId = rel.TryGetProperty("release_group_mbid", out var rg) ? (rg.GetString() ?? "") : "";
                    if (string.IsNullOrEmpty(title) || string.IsNullOrEmpty(rgId)) continue;
                    shelf.Items.Add(new CardItem
                    {
                        Kind = CardKind.Album,
                        Id = rgId,
                        Title = title,
                        Subtitle = artist,
                        Images = CoverArt(rgId)
                    });
                    if (shelf.Items.Count >= 18) break;
                }
                if (shelf.Items.Count > 0) shelves.Add(shelf);
            }
        }
        catch { }
        return shelves;
    }

    public static List<MediaImage> CoverArt(string releaseGroupMbid)
    {
        if (string.IsNullOrEmpty(releaseGroupMbid)) return [];
        return
        [
            new MediaImage { Url = $"https://coverartarchive.org/release-group/{releaseGroupMbid}/front-250", Width = 250, Height = 250 },
            new MediaImage { Url = $"https://coverartarchive.org/release-group/{releaseGroupMbid}/front-500", Width = 500, Height = 500 },
            new MediaImage { Url = $"https://coverartarchive.org/release-group/{releaseGroupMbid}/front-1200", Width = 1200, Height = 1200 }
        ];
    }

    public async Task<string> GetWikipediaBioAsync(string artistName, CancellationToken ct = default)
    {
        try
        {
            var url = $"https://en.wikipedia.org/api/rest_v1/page/summary/{Uri.EscapeDataString(artistName)}";
            var json = await HttpHelper.Client.GetStringAsync(url, ct);
            using var doc = JsonDocument.Parse(json);
            return doc.RootElement.TryGetProperty("extract", out var ex) ? (ex.GetString() ?? "") : "";
        }
        catch { return ""; }
    }
}
