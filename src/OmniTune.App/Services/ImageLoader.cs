using System;
using System.Collections.Generic;
using System.IO;
using System.Net.Http;
using System.Runtime.CompilerServices;
using System.Security.Cryptography;
using System.Text;
using System.Threading;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using OmniTune.App.Theme;
using OmniTune.Core;
using OmniTune.Core.Models;
using OmniTune.Core.Storage;

namespace OmniTune.App.Services;

/// <summary>
/// High-throughput, non-blocking LRU artwork loader matching ShadeTube's bucketed decode strategy:
/// - Instant 0 ms UI apply on memory hits
/// - Disk cache + deduplicated async download + background WIC decode + Freeze()
/// - Soft-capped 96 MB decoded bitmap cache + Fant GPU downscaling + smooth 140 ms reveal
/// </summary>
public static class ImageLoader
{
    private static readonly int[] Buckets = [64, 160, 320, 640, 1280];
    private const long MaxMemoryBytes = 96L * 1024 * 1024;
    private const int MaxDownloadBytes = 16 * 1024 * 1024;

    private static readonly SemaphoreSlim DownloadGate = new(8, 8);
    private static readonly SemaphoreSlim DecodeGate = new(4, 4);

    private sealed class CacheEntry(string key, BitmapSource bmp, long byteSize)
    {
        public readonly string Key = key;
        public readonly BitmapSource Bitmap = bmp;
        public readonly long ByteSize = byteSize;
        public LinkedListNode<CacheEntry>? Node;
    }

    private sealed class BindState
    {
        public int Gen;
        public string? LastUrl;
    }

    private static readonly object CacheLock = new();
    private static readonly Dictionary<string, CacheEntry> MemCache = new(StringComparer.Ordinal);
    private static readonly LinkedList<CacheEntry> LruOrder = new();
    private static long _totalBytes;

    private static readonly Dictionary<string, Task<BitmapSource?>> Inflight = new(StringComparer.Ordinal);
    private static readonly ConditionalWeakTable<Image, BindState> BindStates = new();

    public static int BucketFor(int px)
    {
        foreach (int b in Buckets)
            if (px <= b) return b;
        return 1280;
    }

    public static BitmapSource? TryGetCached(string? url, int targetWidth = 300)
    {
        if (string.IsNullOrWhiteSpace(url)) return null;
        string key = CacheKey(url, BucketFor(targetWidth));
        lock (CacheLock)
        {
            if (MemCache.TryGetValue(key, out var entry))
            {
                if (entry.Node != null)
                {
                    LruOrder.Remove(entry.Node);
                    LruOrder.AddFirst(entry.Node);
                }
                return entry.Bitmap;
            }
        }
        return null;
    }

    public static Image CreateImage(
        IReadOnlyList<MediaImage>? images,
        int targetWidth = 250,
        Stretch stretch = Stretch.UniformToFill)
    {
        var img = new Image { Stretch = stretch };
        RenderOptions.SetBitmapScalingMode(img, BitmapScalingMode.Fant);
        var picked = MediaImage.Pick(images, targetWidth);
        SetImage(img, picked?.Url, targetWidth);
        return img;
    }

    public static void SetImage(
        Image img,
        IReadOnlyList<MediaImage>? images,
        int targetWidth = 250,
        bool keepPreviousWhileLoading = false)
    {
        var picked = MediaImage.Pick(images, targetWidth);
        SetImage(img, picked?.Url, targetWidth, keepPreviousWhileLoading);
    }

    public static void SetImage(
        Image img,
        string? url,
        int targetWidth = 250,
        bool keepPreviousWhileLoading = false)
    {
        RenderOptions.SetBitmapScalingMode(img, BitmapScalingMode.Fant);
        var state = BindStates.GetOrCreateValue(img);
        if (string.Equals(state.LastUrl, url, StringComparison.Ordinal) && img.Source != null)
            return;

        state.LastUrl = url;
        int gen = ++state.Gen;

        if (string.IsNullOrWhiteSpace(url))
        {
            img.BeginAnimation(UIElement.OpacityProperty, null);
            img.Source = null;
            img.Opacity = 1.0;
            return;
        }

        int bucket = BucketFor(targetWidth);
        var cached = TryGetCached(url, bucket);
        if (cached != null)
        {
            img.BeginAnimation(UIElement.OpacityProperty, null);
            img.Source = cached;
            img.Opacity = 1.0;
            return;
        }

        if (!keepPreviousWhileLoading)
        {
            img.Source = null;
            img.Opacity = Motion.IsReduced ? 1.0 : 0.0;
        }

        _ = LoadAndBindAsync(img, url, bucket, gen, keepPreviousWhileLoading);
    }

    private static async Task LoadAndBindAsync(Image img, string url, int bucket, int gen, bool hadPrevious)
    {
        var bmp = await LoadBitmapAsync(url, bucket).ConfigureAwait(false);
        if (bmp == null) return;

        var disp = img.Dispatcher;
        if (disp == null || disp.HasShutdownStarted) return;

        _ = disp.InvokeAsync(() =>
        {
            if (!BindStates.TryGetValue(img, out var st) || st.Gen != gen)
                return;

            img.Source = bmp;
            if (Motion.IsReduced)
            {
                img.BeginAnimation(UIElement.OpacityProperty, null);
                img.Opacity = 1.0;
                return;
            }

            if (hadPrevious)
            {
                img.Opacity = 0.65;
                Motion.AnimateOpacity(img, 1.0, Motion.FastMs, MotionEase.Decelerate);
            }
            else
            {
                Motion.AnimateProperty(img, UIElement.OpacityProperty, 0.0, 1.0, 150.0, MotionEase.Decelerate);
            }
        });
    }

    public static Task<BitmapSource?> LoadBitmapAsync(string url, int targetWidth = 300)
    {
        if (string.IsNullOrWhiteSpace(url)) return Task.FromResult<BitmapSource?>(null);
        int bucket = BucketFor(targetWidth);
        var cached = TryGetCached(url, bucket);
        if (cached != null) return Task.FromResult<BitmapSource?>(cached);

        string key = CacheKey(url, bucket);
        lock (CacheLock)
        {
            if (Inflight.TryGetValue(key, out var existing))
                return existing;

            var task = FetchAndDecodeCoreAsync(url, bucket, key);
            Inflight[key] = task;
            return task;
        }
    }

    private static async Task<BitmapSource?> FetchAndDecodeCoreAsync(string url, int bucket, string key)
    {
        try
        {
            byte[]? bytes = await LoadRawBytesAsync(url).ConfigureAwait(false);
            if (bytes == null || bytes.Length == 0) return null;

            await DecodeGate.WaitAsync().ConfigureAwait(false);
            BitmapSource? decoded;
            try
            {
                decoded = DecodeFrozenBitmap(bytes, bucket);
            }
            finally
            {
                DecodeGate.Release();
            }

            if (decoded == null) return null;
            long estBytes = Math.Max(4096L, (long)decoded.PixelWidth * decoded.PixelHeight * 4L);
            StoreInMemCache(key, decoded, estBytes);
            return decoded;
        }
        catch
        {
            return null;
        }
        finally
        {
            lock (CacheLock)
                Inflight.Remove(key);
        }
    }

    private static async Task<byte[]?> LoadRawBytesAsync(string url)
    {
        if (TryResolveLocalPath(url, out string localPath))
        {
            try
            {
                if (File.Exists(localPath))
                    return await File.ReadAllBytesAsync(localPath).ConfigureAwait(false);
            }
            catch { }
            return null;
        }

        string diskPath = Path.Combine(AppPaths.ImageCacheDir, HashHex(url) + ".img");
        try
        {
            if (File.Exists(diskPath))
            {
                var info = new FileInfo(diskPath);
                if (info.Length > 0 && info.Length <= MaxDownloadBytes)
                    return await File.ReadAllBytesAsync(diskPath).ConfigureAwait(false);
            }
        }
        catch { }

        if (!Uri.TryCreate(url, UriKind.Absolute, out var uri) ||
            (uri.Scheme != Uri.UriSchemeHttp && uri.Scheme != Uri.UriSchemeHttps))
            return null;

        await DownloadGate.WaitAsync().ConfigureAwait(false);
        try
        {
            using var cts = new CancellationTokenSource(TimeSpan.FromSeconds(25));
            using var resp = await HttpHelper.NeutralClient.GetAsync(uri, HttpCompletionOption.ResponseHeadersRead, cts.Token).ConfigureAwait(false);
            if (!resp.IsSuccessStatusCode) return null;
            var ct = resp.Content.Headers.ContentType?.MediaType ?? "";
            if (ct.StartsWith("text/", StringComparison.OrdinalIgnoreCase) && !ct.Contains("xml", StringComparison.OrdinalIgnoreCase))
                return null;
            if (resp.Content.Headers.ContentLength is > MaxDownloadBytes)
                return null;

            byte[] data = await resp.Content.ReadAsByteArrayAsync(cts.Token).ConfigureAwait(false);
            if (data.Length == 0 || data.Length > MaxDownloadBytes) return null;

            try
            {
                Directory.CreateDirectory(AppPaths.ImageCacheDir);
                string tmp = diskPath + ".tmp";
                await File.WriteAllBytesAsync(tmp, data).ConfigureAwait(false);
                File.Move(tmp, diskPath, overwrite: true);
            }
            catch { }

            return data;
        }
        catch
        {
            return null;
        }
        finally
        {
            DownloadGate.Release();
        }
    }

    private static BitmapSource? DecodeFrozenBitmap(byte[] bytes, int maxWidth)
    {
        try
        {
            using var ms = new MemoryStream(bytes, writable: false);
            var bi = new BitmapImage();
            bi.BeginInit();
            bi.CacheOption = BitmapCacheOption.OnLoad;
            bi.CreateOptions = BitmapCreateOptions.IgnoreColorProfile;
            bi.DecodePixelWidth = Math.Clamp(maxWidth, 32, 1280);
            bi.StreamSource = ms;
            bi.EndInit();
            bi.Freeze();
            return bi;
        }
        catch
        {
            return null;
        }
    }

    private static void StoreInMemCache(string key, BitmapSource bmp, long byteSize)
    {
        lock (CacheLock)
        {
            if (MemCache.ContainsKey(key)) return;
            var entry = new CacheEntry(key, bmp, byteSize);
            entry.Node = LruOrder.AddFirst(entry);
            MemCache[key] = entry;
            _totalBytes += byteSize;

            while (_totalBytes > MaxMemoryBytes && LruOrder.Last != null)
            {
                var tail = LruOrder.Last.Value;
                LruOrder.RemoveLast();
                MemCache.Remove(tail.Key);
                _totalBytes -= tail.ByteSize;
            }
        }
    }

    private static bool TryResolveLocalPath(string url, out string localPath)
    {
        if (url.StartsWith("file:///", StringComparison.OrdinalIgnoreCase) && Uri.TryCreate(url, UriKind.Absolute, out var u))
        {
            localPath = u.LocalPath;
            return true;
        }
        if (Path.IsPathRooted(url) && !url.Contains("://", StringComparison.Ordinal))
        {
            localPath = url;
            return true;
        }
        localPath = "";
        return false;
    }

    private static string CacheKey(string url, int bucket) => $"{bucket}:{url}";

    private static string HashHex(string input)
    {
        byte[] hash = SHA256.HashData(Encoding.UTF8.GetBytes(input));
        return Convert.ToHexStringLower(hash)[..24];
    }
}
