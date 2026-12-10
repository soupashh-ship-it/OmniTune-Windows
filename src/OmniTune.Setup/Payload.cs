using System;
using System.IO;
using System.IO.Compression;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace OmniTune.Setup;

public sealed record PayloadInfo(string Version, long UnpackedSize, byte[] ExpectedSha256, long PayloadOffset, long PayloadLength);

public static class PayloadReader
{
    private static readonly byte[] Magic = Encoding.ASCII.GetBytes("OTSETUP1");
    // Footer layout (64 bytes):
    // [0..7]   uint64 PayloadOffset
    // [8..15]  uint64 PayloadLength
    // [16..23] uint64 MetaLength
    // [24..55] byte[32] PayloadSha256
    // [56..63] byte[8] Magic "OTSETUP1"
    private const int FooterSize = 64;

    public static bool TryReadInfo(string? exePath, out PayloadInfo? info, out string error)
    {
        info = null;
        error = "";
        if (string.IsNullOrEmpty(exePath) || !File.Exists(exePath))
        {
            error = "Cannot locate setup executable.";
            return false;
        }

        try
        {
            using var fs = new FileStream(exePath, FileMode.Open, FileAccess.Read, FileShare.Read);
            if (fs.Length < FooterSize)
            {
                error = "Setup package is incomplete or missing embedded payload.";
                return false;
            }

            fs.Seek(-FooterSize, SeekOrigin.End);
            Span<byte> footer = stackalloc byte[FooterSize];
            fs.ReadExactly(footer);

            if (!footer[56..64].SequenceEqual(Magic))
            {
                error = "Setup package payload marker not found. Please re-download OmniTune Setup.";
                return false;
            }

            long payloadOffset = BitConverter.ToInt64(footer[0..8]);
            long payloadLen = BitConverter.ToInt64(footer[8..16]);
            long metaLen = BitConverter.ToInt64(footer[16..24]);
            byte[] sha = footer[24..56].ToArray();

            if (payloadOffset <= 0 || payloadLen <= 0 || metaLen <= 0 ||
                payloadOffset + payloadLen + metaLen + FooterSize != fs.Length)
            {
                error = "Setup package header is corrupted. Please re-download OmniTune Setup.";
                return false;
            }

            fs.Seek(payloadOffset + payloadLen, SeekOrigin.Begin);
            byte[] metaBytes = new byte[metaLen];
            fs.ReadExactly(metaBytes);

            using var doc = JsonDocument.Parse(metaBytes);
            var root = doc.RootElement;
            string version = root.TryGetProperty("version", out var vEl) ? (vEl.GetString() ?? "0.2.0") : "0.2.0";
            long unpacked = root.TryGetProperty("unpackedSize", out var uEl) ? uEl.GetInt64() : payloadLen * 2;

            info = new PayloadInfo(version, unpacked, sha, payloadOffset, payloadLen);
            return true;
        }
        catch (Exception ex)
        {
            error = $"Failed to inspect setup package: {ex.Message}";
            return false;
        }
    }

    public static void VerifyAndUnpack(
        string exePath,
        PayloadInfo info,
        string stagingDir,
        Action<double> onVerifyProgress,
        Action<double> onUnpackProgress)
    {
        Directory.CreateDirectory(stagingDir);
        string tempZip = Path.Combine(stagingDir, "payload.zip");

        using (var src = new FileStream(exePath, FileMode.Open, FileAccess.Read, FileShare.Read))
        {
            src.Seek(info.PayloadOffset, SeekOrigin.Begin);
            using var hasher = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
            using (var dst = new FileStream(tempZip, FileMode.Create, FileAccess.Write, FileShare.None, 131072))
            {
                byte[] buf = new byte[131072];
                long remaining = info.PayloadLength;
                long done = 0;
                while (remaining > 0)
                {
                    int toRead = (int)Math.Min(buf.Length, remaining);
                    int n = src.Read(buf, 0, toRead);
                    if (n <= 0) throw new EndOfStreamException("Unexpected end of setup package.");
                    hasher.AppendData(buf, 0, n);
                    dst.Write(buf, 0, n);
                    remaining -= n;
                    done += n;
                    onVerifyProgress((double)done / info.PayloadLength);
                }
            }

            byte[] actualSha = hasher.GetHashAndReset();
            if (!CryptographicOperations.FixedTimeEquals(actualSha, info.ExpectedSha256))
                throw new InvalidDataException("Package integrity check failed (SHA-256 mismatch). Please re-download OmniTune Setup.");
        }

        try
        {
            using var arc = ZipFile.OpenRead(tempZip);
            long totalBytes = 0;
            foreach (var entry in arc.Entries) totalBytes += Math.Max(0, entry.Length);
            long extracted = 0;
            string fullRootRaw = Path.GetFullPath(stagingDir).TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar);
            string fullRoot = fullRootRaw + Path.DirectorySeparatorChar;

            foreach (var entry in arc.Entries)
            {
                string destPath = Path.GetFullPath(Path.Combine(fullRootRaw, entry.FullName));
                bool isRootDir = string.Equals(destPath.TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar), fullRootRaw, StringComparison.OrdinalIgnoreCase);
                if (!isRootDir && !destPath.StartsWith(fullRoot, StringComparison.OrdinalIgnoreCase))
                    throw new InvalidDataException($"Unsafe zip entry path: {entry.FullName}");

                if (string.IsNullOrEmpty(entry.Name))
                {
                    Directory.CreateDirectory(destPath);
                    continue;
                }

                Directory.CreateDirectory(Path.GetDirectoryName(destPath)!);
                entry.ExtractToFile(destPath, overwrite: true);
                extracted += Math.Max(0, entry.Length);
                if (totalBytes > 0)
                    onUnpackProgress((double)extracted / totalBytes);
            }
        }
        finally
        {
            try { if (File.Exists(tempZip)) File.Delete(tempZip); } catch { }
        }
    }
}
