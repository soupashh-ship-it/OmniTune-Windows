using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;
using OmniTune.Core.Models;

namespace OmniTune.Services.Lyrics;

public static class LyricsLocalReader
{
    public static LyricsData? ReadLocalForAudio(string audioPath)
    {
        if (string.IsNullOrEmpty(audioPath) || !File.Exists(audioPath)) return null;

        // 1. Sidecar <stem>.lrc
        var sidecar = Path.ChangeExtension(audioPath, ".lrc");
        if (File.Exists(sidecar) && new FileInfo(sidecar).Length <= (2 << 20))
        {
            var parsed = ReadLyricsFile(sidecar);
            if (parsed != null)
            {
                parsed.Source = LyricsWordSources.SourceFile;
                return parsed;
            }
        }

        // 2. Embedded tags: ID3v2 SYLT (ms) -> USLT -> TagLib Lyrics (FLAC/M4A/Ogg/Opus)
        try
        {
            var ext = Path.GetExtension(audioPath).ToLowerInvariant();
            using var fs = new FileStream(audioPath, FileMode.Open, FileAccess.Read, FileShare.ReadWrite);
            var head = new byte[10];
            if (fs.Read(head, 0, 10) == 10 && head[0] == (byte)'I' && head[1] == (byte)'D' && head[2] == (byte)'3')
            {
                int tagSize = Synchsafe(head, 6);
                int readLen = Math.Min(64 << 20, tagSize + 10);
                fs.Position = 0;
                var buf = new byte[readLen];
                int got = fs.Read(buf, 0, readLen);
                if (got > 10)
                {
                    var id3 = ReadId3Lyrics(buf.AsSpan(0, got));
                    if (id3 != null) return id3;
                }
                if (ext == ".mp3") return null;
            }
        }
        catch { }

        try
        {
            using var tf = TagLib.File.Create(audioPath);
            if (!string.IsNullOrWhiteSpace(tf.Tag.Lyrics))
            {
                var l = LyricsService.ParseLrc(tf.Tag.Lyrics, LyricsWordSources.SourceTag);
                if (l.Lines.Count > 0) return l;
            }
        }
        catch { }

        return null;
    }

    public static LyricsData? ReadLyricsFile(string path)
    {
        try
        {
            if (string.IsNullOrEmpty(path) || !File.Exists(path)) return null;
            var fi = new FileInfo(path);
            if (fi.Length == 0 || fi.Length > (1 << 20)) return null;
            var text = LyricsStore.DecodeTextBytes(File.ReadAllBytes(path));
            var l = LyricsService.ParseLrc(text, LyricsWordSources.SourceUserFile);
            return LyricsWordSources.IsPlausible(l) ? l : null;
        }
        catch { return null; }
    }

    public static LyricsData? ReadId3Lyrics(ReadOnlySpan<byte> tag)
    {
        if (tag.Length < 10 || tag[0] != (byte)'I' || tag[1] != (byte)'D' || tag[2] != (byte)'3') return null;
        int ver = tag[3];
        if (ver is < 3 or > 4) return null;
        byte flags = tag[5];
        int totalSize = Math.Min(tag.Length - 10, Synchsafe(tag, 6));
        int pos = 10;
        var body = tag.Slice(10, totalSize);
        if (ver == 3 && (flags & 0x80) != 0)
            body = Deunsync(body);

        // Skip extended header
        int offset = 0;
        if ((flags & 0x40) != 0 && body.Length >= 4)
        {
            int extSize = ver == 4 ? Synchsafe(body, 0) : Be32(body, 0) + 4;
            offset += Math.Min(extSize, body.Length);
        }

        LyricsData? usltFallback = null;
        pos = offset;
        while (pos + 10 <= body.Length)
        {
            if (body[pos] == 0) break; // padding
            var fid = Encoding.ASCII.GetString(body.Slice(pos, 4));
            int fSize = ver == 4 ? Synchsafe(body, pos + 4) : Be32(body, pos + 4);
            byte fFlags1 = body[pos + 9];
            pos += 10;
            if (fSize <= 0 || pos + fSize > body.Length) break;
            var fData = body.Slice(pos, fSize);
            pos += fSize;

            if (fid is not ("SYLT" or "USLT")) continue;
            if (ver == 4 && (fFlags1 & 0x02) != 0) fData = Deunsync(fData);
            if (fid == "SYLT")
            {
                var sylt = ParseSylt(fData);
                if (sylt != null) return sylt;
            }
            else if (usltFallback == null)
            {
                usltFallback = ParseUslt(fData);
            }
        }
        return usltFallback;
    }

    private static LyricsData? ParseUslt(ReadOnlySpan<byte> d)
    {
        if (d.Length < 5 || d[0] > 3) return null;
        byte enc = d[0];
        int p = 4;
        _ = ReadEncodedString(d, ref p, enc); // content descriptor
        var txt = ReadEncodedString(d, ref p, enc);
        if (string.IsNullOrWhiteSpace(txt)) return null;
        var l = LyricsService.ParseLrc(txt, LyricsWordSources.SourceTag);
        return l.Lines.Count > 0 ? l : null;
    }

    private static LyricsData? ParseSylt(ReadOnlySpan<byte> d)
    {
        if (d.Length < 7 || d[0] > 3 || d[4] != 2) return null; // stampFormat 2 = milliseconds
        byte enc = d[0];
        int p = 6;
        _ = ReadEncodedString(d, ref p, enc); // descriptor
        var entries = new List<(long Ms, string Text)>();
        while (p < d.Length)
        {
            var t = ReadEncodedString(d, ref p, enc);
            if (p + 4 > d.Length) break;
            long ms = (uint)Be32(d, p);
            p += 4;
            entries.Add((ms, t));
        }
        if (entries.Count == 0) return null;

        bool syllables = entries.Skip(1).Any(e => e.Text.StartsWith('\n') || e.Text.StartsWith('\r'));
        var data = new LyricsData { Synced = true, Source = LyricsWordSources.SourceTag };
        foreach (var (ms, raw) in entries)
        {
            bool newLine = raw.StartsWith('\n') || raw.StartsWith('\r');
            var clean = raw.TrimStart('\r', '\n');
            if (!syllables || newLine || data.Lines.Count == 0)
            {
                data.Lines.Add(new LyricLine { TimeMs = ms });
                if (!syllables)
                {
                    data.Lines[^1].Text = clean.Trim();
                    continue;
                }
            }
            data.Lines[^1].Words.Add(new LyricWord { StartMs = ms, Text = clean });
        }

        if (syllables)
        {
            foreach (var line in data.Lines)
            {
                line.Text = string.Concat(line.Words.Select(w => w.Text)).Trim();
                if (line.Words.Count < 2) line.Words.Clear();
                else
                {
                    line.Words[0].Text = line.Words[0].Text.TrimStart();
                    line.Words[^1].Text = line.Words[^1].Text.TrimEnd();
                    line.Words.RemoveAll(w => w.Text.Length == 0);
                }
            }
            data.WordSynced = data.HasWordTiming;
        }
        data.Lines = data.Lines.Where(l => !string.IsNullOrWhiteSpace(l.Text)).OrderBy(l => l.TimeMs).ToList();
        if (data.Lines.Count == 0) return null;
        data.PlainText = string.Join(Environment.NewLine, data.Lines.Select(l => l.Text));
        return data;
    }

    private static string ReadEncodedString(ReadOnlySpan<byte> d, ref int pos, byte enc)
    {
        bool wide = enc is 1 or 2;
        int end = pos;
        if (wide)
        {
            while (end + 1 < d.Length && !(d[end] == 0 && d[end + 1] == 0)) end += 2;
        }
        else
        {
            while (end < d.Length && d[end] != 0) end++;
        }
        var slice = d.Slice(pos, Math.Min(end, d.Length) - pos);
        string outStr = enc switch
        {
            0 => Encoding.Latin1.GetString(slice),
            3 => Encoding.UTF8.GetString(slice),
            1 when slice.Length >= 2 && slice[0] == 0xFE && slice[1] == 0xFF => Encoding.BigEndianUnicode.GetString(slice[2..]),
            1 when slice.Length >= 2 && slice[0] == 0xFF && slice[1] == 0xFE => Encoding.Unicode.GetString(slice[2..]),
            1 => Encoding.Unicode.GetString(slice),
            2 => Encoding.BigEndianUnicode.GetString(slice),
            _ => Encoding.UTF8.GetString(slice)
        };
        pos = Math.Min(d.Length, end + (wide ? 2 : 1));
        return outStr;
    }

    private static byte[] Deunsync(ReadOnlySpan<byte> s)
    {
        var outList = new List<byte>(s.Length);
        for (int i = 0; i < s.Length; i++)
        {
            outList.Add(s[i]);
            if (s[i] == 0xFF && i + 1 < s.Length && s[i + 1] == 0) i++;
        }
        return [.. outList];
    }

    private static int Synchsafe(ReadOnlySpan<byte> p, int i) =>
        ((p[i] & 0x7F) << 21) | ((p[i + 1] & 0x7F) << 14) | ((p[i + 2] & 0x7F) << 7) | (p[i + 3] & 0x7F);

    private static int Be32(ReadOnlySpan<byte> p, int i) =>
        (p[i] << 24) | (p[i + 1] << 16) | (p[i + 2] << 8) | p[i + 3];
}
