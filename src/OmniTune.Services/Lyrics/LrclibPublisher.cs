using System;
using System.Net.Http;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Threading;
using System.Threading.Tasks;
using OmniTune.Core;
using OmniTune.Core.Models;

namespace OmniTune.Services.Lyrics;

public static class LrclibPublisher
{
    public sealed record PublishResult(bool Success, string Message);

    public static async Task<PublishResult> PublishAsync(Track track, LyricsData lyrics, CancellationToken ct = default)
    {
        try
        {
            if (string.IsNullOrWhiteSpace(track.Name) || lyrics.Lines.Count == 0)
                return new(false, "Track title or lyrics missing");

            // 1. Request challenge
            using var chalReq = new HttpRequestMessage(HttpMethod.Post, "https://lrclib.net/api/request-challenge");
            chalReq.Headers.TryAddWithoutValidation("User-Agent", LyricsWordSources.LrclibUserAgent);
            using var chalResp = await HttpHelper.Client.SendAsync(chalReq, ct);
            if (!chalResp.IsSuccessStatusCode)
                return new(false, $"Challenge HTTP {(int)chalResp.StatusCode}");

            using var chalDoc = JsonDocument.Parse(await chalResp.Content.ReadAsStringAsync(ct));
            var prefix = chalDoc.RootElement.TryGetProperty("prefix", out var pEl) ? pEl.GetString() : null;
            var target = chalDoc.RootElement.TryGetProperty("target", out var tEl) ? tEl.GetString() : null;
            if (string.IsNullOrEmpty(prefix) || string.IsNullOrEmpty(target))
                return new(false, "Malformed challenge response");

            // 2. Solve PoW on worker thread
            var nonce = await Task.Run(() => SolveProofOfWork(prefix, target, ct), ct);
            if (nonce < 0) return new(false, "Cancelled");

            // 3. Publish record
            var plain = string.Join('\n', lyrics.Lines.ConvertAll(l => l.Text));
            var synced = lyrics.Synced ? LyricsService.ExportToLrc(lyrics, track.Name, track.ArtistLine, track.Album.Name) : "";
            var bodyJson = JsonSerializer.Serialize(new
            {
                trackName = track.Name,
                artistName = track.ArtistLine,
                albumName = track.Album.Name,
                duration = Math.Max(1, track.DurationMs / 1000),
                plainLyrics = plain,
                syncedLyrics = synced
            });

            using var pubReq = new HttpRequestMessage(HttpMethod.Post, "https://lrclib.net/api/publish");
            pubReq.Headers.TryAddWithoutValidation("User-Agent", LyricsWordSources.LrclibUserAgent);
            pubReq.Headers.TryAddWithoutValidation("X-Publish-Token", $"{prefix}:{nonce}");
            pubReq.Content = new StringContent(bodyJson, Encoding.UTF8, "application/json");
            using var pubResp = await HttpHelper.Client.SendAsync(pubReq, ct);
            if (pubResp.IsSuccessStatusCode) return new(true, "Published to LRCLIB");
            return new(false, $"Publish HTTP {(int)pubResp.StatusCode}");
        }
        catch (OperationCanceledException) { return new(false, "Cancelled"); }
        catch (Exception ex) { return new(false, ex.Message); }
    }

    public static long SolveProofOfWork(string prefix, string targetHex, CancellationToken ct = default)
    {
        if (targetHex.Length != 64) return -1;
        var target = Convert.FromHexString(targetHex);
        var prefixBytes = Encoding.UTF8.GetBytes(prefix);
        Span<byte> input = stackalloc byte[prefixBytes.Length + 24];
        prefixBytes.CopyTo(input);
        Span<byte> hash = stackalloc byte[32];

        for (long nonce = 0; ; nonce++)
        {
            if ((nonce & 0xFFFF) == 0 && ct.IsCancellationRequested) return -1;
            if (!nonce.TryFormat(input[prefixBytes.Length..], out int written)) continue;
            SHA256.HashData(input[..(prefixBytes.Length + written)], hash);
            if (MeetsTarget(hash, target)) return nonce;
        }
    }

    private static bool MeetsTarget(ReadOnlySpan<byte> hash, ReadOnlySpan<byte> target)
    {
        for (int i = 0; i < 32; i++)
        {
            if (hash[i] > target[i]) return false;
            if (hash[i] < target[i]) return true;
        }
        return true;
    }
}
