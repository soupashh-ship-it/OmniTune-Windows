using System;
using System.IO;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace OmniTune.Core.Storage;

public static class SafeStorage
{
    public static readonly JsonSerializerOptions JsonOpts = new()
    {
        WriteIndented = true,
        PropertyNamingPolicy = JsonNamingPolicy.CamelCase,
        PropertyNameCaseInsensitive = true
    };

    public static bool DamagedFileDetected { get; private set; }

    public static void WriteAtomic(string path, string content)
    {
        var dir = Path.GetDirectoryName(path);
        if (!string.IsNullOrEmpty(dir)) Directory.CreateDirectory(dir);
        var tmp = path + ".tmp." + Environment.ProcessId;
        File.WriteAllText(tmp, content, Encoding.UTF8);
        File.Move(tmp, path, overwrite: true);
    }

    public static void WriteJson<T>(string path, T value)
    {
        WriteAtomic(path, JsonSerializer.Serialize(value, JsonOpts));
    }

    public static T ReadJson<T>(string path) where T : new()
    {
        if (!File.Exists(path)) return new T();
        try
        {
            var json = File.ReadAllText(path, Encoding.UTF8);
            return JsonSerializer.Deserialize<T>(json, JsonOpts) ?? new T();
        }
        catch
        {
            DamagedFileDetected = true;
            try
            {
                var bak = path + ".corrupt." + DateTimeOffset.UtcNow.ToUnixTimeSeconds();
                File.Copy(path, bak, overwrite: true);
            }
            catch { }
            return new T();
        }
    }

    public static void WriteProtected(string path, string plainText)
    {
        var dir = Path.GetDirectoryName(path);
        if (!string.IsNullOrEmpty(dir)) Directory.CreateDirectory(dir);
        var bytes = Encoding.UTF8.GetBytes(plainText);
        var protectedBytes = ProtectedData.Protect(bytes, null, DataProtectionScope.CurrentUser);
        var tmp = path + ".tmp";
        File.WriteAllBytes(tmp, protectedBytes);
        File.Move(tmp, path, overwrite: true);
    }

    public static string? ReadProtected(string path)
    {
        if (!File.Exists(path)) return null;
        try
        {
            var protectedBytes = File.ReadAllBytes(path);
            var bytes = ProtectedData.Unprotect(protectedBytes, null, DataProtectionScope.CurrentUser);
            return Encoding.UTF8.GetString(bytes);
        }
        catch
        {
            return null;
        }
    }
}
