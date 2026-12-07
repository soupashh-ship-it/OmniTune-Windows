using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Threading.Tasks;
using MQTTnet;
using MQTTnet.Client;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Core.Storage;

namespace OmniTune.Services.Social;

public sealed class BlendTasteTrack
{
    public string Key { get; set; } = "";
    public string Id { get; set; } = "";
    public string Title { get; set; } = "";
    public List<ArtistRef> Artists { get; set; } = [];
    public string Album { get; set; } = "";
    public string AlbumId { get; set; } = "";
    public string Cover { get; set; } = "";
    public int DurationMs { get; set; }
    public int Weight { get; set; } // 1..100
}

public sealed class BlendTasteArtist
{
    public string Key { get; set; } = "";
    public string Id { get; set; } = "";
    public string Name { get; set; } = "";
    public int Weight { get; set; } // 1..100
}

public sealed class BlendProfile
{
    public int Version { get; set; } = 1;
    public string MemberId { get; set; } = "";
    public string Name { get; set; } = "";
    public long AtUnix { get; set; }
    public int WindowDays { get; set; } = 180;
    public List<BlendTasteTrack> Tracks { get; set; } = [];
    public List<BlendTasteArtist> Artists { get; set; } = [];
    public bool Usable => Tracks.Count >= 5;
}

public sealed class BlendRow
{
    public Track Track { get; set; } = new();
    public List<int> FromMembers { get; set; } = [];
}

public sealed class BlendMix
{
    public List<string> Members { get; set; } = [];
    public List<string> Names { get; set; } = [];
    public List<BlendRow> Rows { get; set; } = [];
    public int SharedCount { get; set; }
    public int MatchPercent { get; set; } = -1;
}

public sealed class BlendRecord
{
    public string Id { get; set; } = "";
    public string Link { get; set; } = "";
    public string MyMemberId { get; set; } = "";
    public BlendProfile? Mine { get; set; }
    public List<BlendProfile> Others { get; set; } = [];
    public List<string> LeftMembers { get; set; } = [];
    public bool Creator { get; set; }
    public long CreatedAt { get; set; }
    public long SyncedAt { get; set; }

    public List<BlendProfile> ActiveProfiles()
    {
        var list = new List<BlendProfile>();
        if (Mine != null && !LeftMembers.Contains(Mine.MemberId)) list.Add(Mine);
        foreach (var o in Others)
            if (!LeftMembers.Contains(o.MemberId)) list.Add(o);
        return list;
    }
}

public sealed class BlendService
{
    public const int WindowDays = 180;
    public const int HalfLifeDays = 60;
    public const int MaxProfileTracks = 50;
    public const int MaxProfileArtists = 30;
    public const int MaxMixRows = 50;

    public List<BlendRecord> Blends { get; private set; } = [];
    public event Action? OnChanged;

    public BlendService() => Load();

    public void Load()
    {
        try
        {
            var raw = SafeStorage.ReadProtected(AppPaths.BlendsDatFile);
            if (!string.IsNullOrEmpty(raw))
                Blends = JsonSerializer.Deserialize<List<BlendRecord>>(raw, SafeStorage.JsonOpts) ?? [];
        }
        catch { Blends = []; }
    }

    private void Save()
    {
        try
        {
            SafeStorage.WriteProtected(AppPaths.BlendsDatFile, JsonSerializer.Serialize(Blends, SafeStorage.JsonOpts));
        }
        catch { }
    }

    public static string FnvKey(string text)
    {
        var s = (text ?? "").Trim().ToLowerInvariant();
        ulong hash = 14695981039346656037UL;
        foreach (byte b in Encoding.UTF8.GetBytes(s))
        {
            hash ^= b;
            hash *= 1099511628211UL;
        }
        return hash.ToString("x16");
    }

    public static BlendProfile MakeProfile(IEnumerable<ListeningEvent> history, IEnumerable<Track> libraryFallback, long nowUnix, string memberId, string name)
    {
        long cutoff = nowUnix - (long)WindowDays * 86400;
        var windowPlays = history.Where(e => e.StartedAtUnix >= cutoff && e.PlayedMs >= 30_000).ToList();
        int usedWindow = WindowDays;
        if (windowPlays.Select(p => FnvKey($"{p.TrackName}|{p.ArtistName}")).Distinct().Count() < 15)
        {
            windowPlays = history.Where(e => e.PlayedMs >= 30_000).ToList();
            usedWindow = 0;
        }

        var trackAcc = new Dictionary<string, (BlendTasteTrack Track, double Score)>(StringComparer.Ordinal);
        var artistAcc = new Dictionary<string, (BlendTasteArtist Artist, double Score)>(StringComparer.Ordinal);

        double decayFactor = usedWindow == 0 ? 365.0 : HalfLifeDays;
        foreach (var ev in windowPlays)
        {
            double ageDays = Math.Max(0, (nowUnix - ev.StartedAtUnix) / 86400.0);
            double w = Math.Pow(0.5, ageDays / decayFactor);
            var firstArtist = ev.ArtistName.Split(',')[0].Trim();
            var tKey = FnvKey($"{ev.TrackName}|{firstArtist}");
            if (trackAcc.TryGetValue(tKey, out var curT))
                trackAcc[tKey] = (curT.Track, curT.Score + w);
            else
                trackAcc[tKey] = (new BlendTasteTrack
                {
                    Key = tKey,
                    Id = ev.TrackId,
                    Title = ev.TrackName,
                    Artists = [new ArtistRef { Id = ev.ArtistId, Name = ev.ArtistName }],
                    Album = ev.AlbumName,
                    AlbumId = ev.AlbumId,
                    Cover = ev.CoverUrl
                }, w);

            if (!string.IsNullOrEmpty(firstArtist))
            {
                var aKey = FnvKey(firstArtist);
                if (artistAcc.TryGetValue(aKey, out var curA))
                    artistAcc[aKey] = (curA.Artist, curA.Score + w);
                else
                    artistAcc[aKey] = (new BlendTasteArtist { Key = aKey, Id = ev.ArtistId, Name = firstArtist }, w);
            }
        }

        if (trackAcc.Count < 5)
        {
            foreach (var tr in libraryFallback.Take(35))
            {
                var firstArtist = tr.Artists.FirstOrDefault()?.Name ?? tr.ArtistLine;
                var tKey = FnvKey($"{tr.Name}|{firstArtist}");
                if (!trackAcc.ContainsKey(tKey))
                {
                    trackAcc[tKey] = (new BlendTasteTrack
                    {
                        Key = tKey,
                        Id = tr.Id,
                        Title = tr.Name,
                        Artists = [.. tr.Artists],
                        Album = tr.Album.Name,
                        AlbumId = tr.Album.Id,
                        Cover = MediaImage.Pick(tr.Album.Images, 250)?.Url ?? "",
                        DurationMs = tr.DurationMs
                    }, 1.0);
                }
                if (!string.IsNullOrEmpty(firstArtist))
                {
                    var aKey = FnvKey(firstArtist);
                    if (!artistAcc.ContainsKey(aKey))
                        artistAcc[aKey] = (new BlendTasteArtist { Key = aKey, Name = firstArtist }, 1.0);
                }
            }
        }

        double maxT = trackAcc.Count > 0 ? trackAcc.Values.Max(x => x.Score) : 1.0;
        double maxA = artistAcc.Count > 0 ? artistAcc.Values.Max(x => x.Score) : 1.0;

        var topTracks = trackAcc.Values.OrderByDescending(x => x.Score).ThenBy(x => x.Track.Key)
            .Take(MaxProfileTracks)
            .Select(x => { x.Track.Weight = Math.Clamp((int)Math.Round(100.0 * x.Score / maxT), 1, 100); return x.Track; })
            .ToList();
        var topArtists = artistAcc.Values.OrderByDescending(x => x.Score).ThenBy(x => x.Artist.Key)
            .Take(MaxProfileArtists)
            .Select(x => { x.Artist.Weight = Math.Clamp((int)Math.Round(100.0 * x.Score / maxA), 1, 100); return x.Artist; })
            .ToList();

        return new BlendProfile
        {
            MemberId = memberId,
            Name = name,
            AtUnix = nowUnix - (nowUnix % 3600),
            WindowDays = usedWindow,
            Tracks = topTracks,
            Artists = topArtists
        };
    }

    public static int ComputeTasteMatch(IReadOnlyList<BlendProfile> profiles)
    {
        if (profiles.Count < 2) return -1;
        double pairSum = 0;
        int pairs = 0;
        for (int i = 0; i < profiles.Count; i++)
        {
            for (int j = i + 1; j < profiles.Count; j++)
            {
                double ao = WeightedOverlap(
                    profiles[i].Artists.ToDictionary(a => a.Key, a => (double)a.Weight),
                    profiles[j].Artists.ToDictionary(a => a.Key, a => (double)a.Weight));
                double to = WeightedOverlap(
                    profiles[i].Tracks.ToDictionary(t => t.Key, t => (double)t.Weight),
                    profiles[j].Tracks.ToDictionary(t => t.Key, t => (double)t.Weight));
                double combined = 0.70 * ao + 0.30 * to;
                double curved = 1.0 - Math.Pow(1.0 - Math.Clamp(combined, 0, 1), 3.0);
                pairSum += curved;
                pairs++;
            }
        }
        return (int)Math.Round(100.0 * (pairSum / Math.Max(1, pairs)));
    }

    private static double WeightedOverlap(Dictionary<string, double> a, Dictionary<string, double> b)
    {
        if (a.Count == 0 || b.Count == 0) return 0;
        double minSum = 0, maxSum = 0;
        foreach (var k in a.Keys.Union(b.Keys))
        {
            double va = a.GetValueOrDefault(k, 0);
            double vb = b.GetValueOrDefault(k, 0);
            minSum += Math.Min(va, vb);
            maxSum += Math.Max(va, vb);
        }
        return maxSum <= 0 ? 0 : minSum / maxSum;
    }

    public static BlendMix BuildMix(IEnumerable<BlendProfile> inputProfiles)
    {
        var profiles = inputProfiles.GroupBy(p => p.MemberId)
            .Select(g => g.OrderByDescending(p => p.AtUnix).First())
            .OrderBy(p => p.MemberId, StringComparer.Ordinal)
            .Take(10)
            .ToList();

        var mix = new BlendMix
        {
            Members = profiles.Select(p => p.MemberId).ToList(),
            Names = profiles.Select(p => p.Name).ToList(),
            MatchPercent = ComputeTasteMatch(profiles)
        };
        if (profiles.Count == 0) return mix;

        var bySong = new Dictionary<string, (BlendTasteTrack Sample, List<int> Who, int CombinedWeight)>(StringComparer.Ordinal);
        for (int mi = 0; mi < profiles.Count; mi++)
        {
            foreach (var tr in profiles[mi].Tracks)
            {
                if (!bySong.TryGetValue(tr.Key, out var entry))
                {
                    entry = (tr, [mi], tr.Weight);
                    bySong[tr.Key] = entry;
                }
                else
                {
                    if (!entry.Who.Contains(mi)) entry.Who.Add(mi);
                    bySong[tr.Key] = (entry.Sample, entry.Who, entry.CombinedWeight + tr.Weight);
                }
            }
        }

        var chosen = new HashSet<string>(StringComparer.Ordinal);
        foreach (var kv in bySong.Where(x => x.Value.Who.Count >= 2)
                                 .OrderByDescending(x => x.Value.Who.Count)
                                 .ThenByDescending(x => x.Value.CombinedWeight)
                                 .ThenBy(x => x.Key, StringComparer.Ordinal))
        {
            if (mix.Rows.Count >= MaxMixRows) break;
            chosen.Add(kv.Key);
            mix.Rows.Add(new BlendRow { Track = ToCatalogTrack(kv.Value.Sample), FromMembers = kv.Value.Who });
            mix.SharedCount++;
        }

        int[] cursors = new int[profiles.Count];
        bool progressed = true;
        while (mix.Rows.Count < MaxMixRows && progressed)
        {
            progressed = false;
            for (int mi = 0; mi < profiles.Count && mix.Rows.Count < MaxMixRows; mi++)
            {
                while (cursors[mi] < profiles[mi].Tracks.Count)
                {
                    var tr = profiles[mi].Tracks[cursors[mi]++];
                    if (chosen.Add(tr.Key))
                    {
                        mix.Rows.Add(new BlendRow { Track = ToCatalogTrack(tr), FromMembers = bySong[tr.Key].Who });
                        progressed = true;
                        break;
                    }
                }
            }
        }
        return mix;
    }

    private static Track ToCatalogTrack(BlendTasteTrack t) => new()
    {
        Id = string.IsNullOrEmpty(t.Id) ? $"blend:{t.Key}" : t.Id,
        Name = t.Title,
        Artists = t.Artists.Count > 0 ? t.Artists : [new ArtistRef { Name = "Unknown" }],
        Album = new AlbumRef
        {
            Id = t.AlbumId,
            Name = t.Album,
            Images = string.IsNullOrEmpty(t.Cover) ? [] : [new MediaImage { Url = t.Cover, Width = 300, Height = 300 }]
        },
        DurationMs = t.DurationMs
    };

    public async Task<BlendRecord> CreateBlendAsync(BlendProfile myProfile)
    {
        var blendIdBytes = RandomNumberGenerator.GetBytes(12);
        var blendKey = RandomNumberGenerator.GetBytes(32);
        var broker = string.IsNullOrWhiteSpace(AppSettings.Current.JamBroker) ? "broker.emqx.io" : AppSettings.Current.JamBroker;
        var link = ListenTogetherService.FormatInvite(blendIdBytes, blendKey, broker).Replace("://jam/", "://blend/");
        var topicId = Convert.ToHexString(SHA256.HashData(blendIdBytes)).ToLowerInvariant()[..24];

        var rec = new BlendRecord
        {
            Id = topicId,
            Link = link,
            MyMemberId = myProfile.MemberId,
            Mine = myProfile,
            Creator = true,
            CreatedAt = DateTimeOffset.UtcNow.ToUnixTimeSeconds()
        };
        Blends.Insert(0, rec);
        Save();
        await SyncBlendWithBrokerAsync(rec, blendIdBytes, blendKey, broker);
        OnChanged?.Invoke();
        return rec;
    }

    public async Task<BlendRecord?> JoinOrSyncInviteAsync(string inviteLink, BlendProfile myProfile)
    {
        var clean = inviteLink.Trim().Replace("://blend/", "://jam/");
        if (!ListenTogetherService.TryParseInvite(clean, out var idBytes, out var keyBytes, out var broker))
            return null;
        if (string.IsNullOrWhiteSpace(broker)) broker = "broker.emqx.io";
        var topicId = Convert.ToHexString(SHA256.HashData(idBytes)).ToLowerInvariant()[..24];

        var rec = Blends.FirstOrDefault(b => b.Id == topicId);
        if (rec == null)
        {
            rec = new BlendRecord
            {
                Id = topicId,
                Link = inviteLink.Trim(),
                MyMemberId = myProfile.MemberId,
                Mine = myProfile,
                Creator = false,
                CreatedAt = DateTimeOffset.UtcNow.ToUnixTimeSeconds()
            };
            Blends.Insert(0, rec);
        }
        else
        {
            rec.Mine = myProfile;
        }
        Save();
        await SyncBlendWithBrokerAsync(rec, idBytes, keyBytes, broker);
        OnChanged?.Invoke();
        return rec;
    }

    public async Task RefreshBlendAsync(string blendId, BlendProfile updatedProfile)
    {
        var rec = Blends.FirstOrDefault(b => b.Id == blendId);
        if (rec == null) return;
        updatedProfile.MemberId = rec.MyMemberId;
        rec.Mine = updatedProfile;
        Save();
        if (ListenTogetherService.TryParseInvite(rec.Link.Replace("://blend/", "://jam/"), out var idBytes, out var keyBytes, out var broker))
            await SyncBlendWithBrokerAsync(rec, idBytes, keyBytes, string.IsNullOrEmpty(broker) ? "broker.emqx.io" : broker);
        OnChanged?.Invoke();
    }

    public void LeaveBlend(string blendId)
    {
        var rec = Blends.FirstOrDefault(b => b.Id == blendId);
        if (rec == null) return;
        Blends.Remove(rec);
        Save();
        OnChanged?.Invoke();
    }

    private async Task SyncBlendWithBrokerAsync(BlendRecord rec, byte[] blendId, byte[] blendKey, string broker)
    {
        try
        {
            var baseTopic = $"omnitune/blend/v1/{rec.Id}";
            var factory = new MqttFactory();
            using var client = factory.CreateMqttClient();
            var opts = new MqttClientOptionsBuilder()
                .WithTcpServer(broker, 1883)
                .WithClientId($"ot_bl_{rec.MyMemberId[..8]}")
                .WithTimeout(TimeSpan.FromSeconds(5))
                .Build();

            client.ApplicationMessageReceivedAsync += e =>
            {
                try
                {
                    var plain = DecryptWithKey(blendKey, e.ApplicationMessage.Topic, e.ApplicationMessage.PayloadSegment.ToArray());
                    if (plain == null) return Task.CompletedTask;
                    var prof = JsonSerializer.Deserialize<BlendProfile>(plain, SafeStorage.JsonOpts);
                    if (prof != null && prof.MemberId != rec.MyMemberId && prof.Usable)
                    {
                        rec.Others.RemoveAll(o => o.MemberId == prof.MemberId);
                        rec.Others.Add(prof);
                        rec.SyncedAt = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
                        Save();
                        OnChanged?.Invoke();
                    }
                }
                catch { }
                return Task.CompletedTask;
            };

            using var cts = new CancellationTokenSource(TimeSpan.FromSeconds(6));
            await client.ConnectAsync(opts, cts.Token);
            await client.SubscribeAsync($"{baseTopic}/p/+");

            if (rec.Mine != null)
            {
                var pTopic = $"{baseTopic}/p/{rec.MyMemberId}";
                var sealedBytes = EncryptWithKey(blendKey, pTopic, JsonSerializer.Serialize(rec.Mine, SafeStorage.JsonOpts));
                var msg = new MqttApplicationMessageBuilder()
                    .WithTopic(pTopic)
                    .WithPayload(sealedBytes)
                    .WithRetainFlag(true)
                    .Build();
                await client.PublishAsync(msg);
                rec.SyncedAt = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
            }

            await Task.Delay(1200);
            await client.DisconnectAsync();
            Save();
        }
        catch { }
    }

    private static byte[] EncryptWithKey(byte[] key, string topic, string json)
    {
        var nonce = RandomNumberGenerator.GetBytes(12);
        var pt = Encoding.UTF8.GetBytes(json);
        var ct = new byte[pt.Length];
        var tag = new byte[16];
        using var aes = new AesGcm(key, 16);
        aes.Encrypt(nonce, pt, ct, tag, Encoding.UTF8.GetBytes(topic));
        var res = new byte[12 + 16 + ct.Length];
        Buffer.BlockCopy(nonce, 0, res, 0, 12);
        Buffer.BlockCopy(tag, 0, res, 12, 16);
        Buffer.BlockCopy(ct, 0, res, 28, ct.Length);
        return res;
    }

    private static string? DecryptWithKey(byte[] key, string topic, byte[] data)
    {
        if (data.Length < 28) return null;
        var pt = new byte[data.Length - 28];
        using var aes = new AesGcm(key, 16);
        aes.Decrypt(data.AsSpan(0, 12), data.AsSpan(28), data.AsSpan(12, 16), pt, Encoding.UTF8.GetBytes(topic));
        return Encoding.UTF8.GetString(pt);
    }
}
