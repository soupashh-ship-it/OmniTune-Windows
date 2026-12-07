using System;
using System.Collections.Generic;
using System.Linq;
using System.Net;
using System.Text.Json;
using OmniTune.Core.Models;

namespace OmniTune.Services.Spotify;

public sealed class SpotifyFolderNode
{
    public string Id { get; set; } = "";
    public string Name { get; set; } = "";
    public string ParentId { get; set; } = "";
    public int PlaylistCount { get; set; }
}

public sealed class SpotifyPlaylistTree
{
    public List<SpotifyFolderNode> Folders { get; } = [];
    public Dictionary<string, string> FolderOfPlaylist { get; } = new(StringComparer.Ordinal);
    public bool IsEmpty => Folders.Count == 0;

    public SpotifyFolderNode? FindFolder(string id) => Folders.FirstOrDefault(f => f.Id == id);
}

public readonly record struct SpotifyTreeRow(bool IsFolder, int Depth, int Index);

public static class SpotifyPlaylistTreeBuilder
{
    private const string StartGroup = "spotify:start-group:";
    private const string EndGroup = "spotify:end-group:";
    private const string PlaylistPrefix = "spotify:playlist:";

    public static string DecodeGroupName(string encoded) =>
        string.IsNullOrEmpty(encoded) ? "" : WebUtility.UrlDecode(encoded);

    public static SpotifyPlaylistTree ParseRootlist(JsonElement rootlist)
    {
        var tree = new SpotifyPlaylistTree();
        if (rootlist.ValueKind != JsonValueKind.Object ||
            !rootlist.TryGetProperty("contents", out var contents) ||
            !contents.TryGetProperty("items", out var items) ||
            items.ValueKind != JsonValueKind.Array)
            return tree;

        var stack = new List<int>(); // -1 = anonymous placeholder group
        string Innermost()
        {
            for (int i = stack.Count - 1; i >= 0; i--)
                if (stack[i] >= 0) return tree.Folders[stack[i]].Id;
            return "";
        }

        foreach (var it in items.EnumerateArray())
        {
            if (it.ValueKind != JsonValueKind.Object || !it.TryGetProperty("uri", out var u) || u.ValueKind != JsonValueKind.String)
                continue;
            var uri = u.GetString() ?? "";
            if (uri.StartsWith(StartGroup, StringComparison.Ordinal))
            {
                var rest = uri[StartGroup.Length..];
                int colon = rest.IndexOf(':');
                var id = colon >= 0 ? rest[..colon] : rest;
                if (string.IsNullOrEmpty(id) || tree.FindFolder(id) != null)
                {
                    stack.Add(-1);
                    continue;
                }
                var node = new SpotifyFolderNode
                {
                    Id = id,
                    Name = colon >= 0 ? DecodeGroupName(rest[(colon + 1)..]) : id,
                    ParentId = Innermost()
                };
                tree.Folders.Add(node);
                stack.Add(tree.Folders.Count - 1);
            }
            else if (uri.StartsWith(EndGroup, StringComparison.Ordinal))
            {
                if (stack.Count > 0 && stack[^1] < 0) { stack.RemoveAt(stack.Count - 1); continue; }
                var id = uri[EndGroup.Length..];
                for (int k = stack.Count - 1; k >= 0; k--)
                {
                    if (stack[k] >= 0 && tree.Folders[stack[k]].Id == id)
                    {
                        stack.RemoveRange(k, stack.Count - k);
                        break;
                    }
                }
            }
            else if (uri.StartsWith(PlaylistPrefix, StringComparison.Ordinal))
            {
                var folder = Innermost();
                if (!tree.FolderOfPlaylist.ContainsKey(uri))
                {
                    if (!string.IsNullOrEmpty(folder))
                        tree.FolderOfPlaylist[uri] = folder;
                    foreach (int fi in stack)
                        if (fi >= 0) tree.Folders[fi].PlaylistCount++;
                }
            }
        }
        return tree;
    }

    public static List<SpotifyTreeRow> BuildTreeRows(
        IReadOnlyList<Playlist> playlists,
        SpotifyPlaylistTree tree,
        Func<string, bool> isExpanded,
        string rootFolderId = "")
    {
        var folderIdx = new Dictionary<string, int>(StringComparer.Ordinal);
        for (int i = 0; i < tree.Folders.Count; i++) folderIdx[tree.Folders[i].Id] = i;

        string ParentKey(string fid) => folderIdx.ContainsKey(fid) ? fid : "";

        var children = new Dictionary<string, List<(bool IsFolder, int Index)>>(StringComparer.Ordinal);
        void AddChild(string parent, bool isFolder, int index)
        {
            if (!children.TryGetValue(parent, out var list)) children[parent] = list = [];
            list.Add((isFolder, index));
        }

        for (int i = 0; i < playlists.Count; i++)
        {
            var pKey = tree.FolderOfPlaylist.TryGetValue(playlists[i].Id, out var f) ? ParentKey(f) : "";
            AddChild(pKey, false, i);
        }
        for (int i = 0; i < tree.Folders.Count; i++)
        {
            var p = ParentKey(tree.Folders[i].ParentId);
            if (p == tree.Folders[i].Id) p = "";
            AddChild(p, true, i);
        }

        var keys = new long[tree.Folders.Count];
        Array.Fill(keys, -1L);
        var visiting = new bool[tree.Folders.Count];
        long KeyOf(int fi)
        {
            if (keys[fi] >= 0) return keys[fi];
            if (visiting[fi]) return long.MaxValue;
            visiting[fi] = true;
            long best = long.MaxValue;
            if (children.TryGetValue(tree.Folders[fi].Id, out var ch))
                foreach (var (isF, idx) in ch)
                    best = Math.Min(best, isF ? KeyOf(idx) : idx);
            visiting[fi] = false;
            keys[fi] = best < playlists.Count ? best : playlists.Count + fi;
            return keys[fi];
        }
        for (int fi = 0; fi < tree.Folders.Count; fi++) KeyOf(fi);

        foreach (var list in children.Values)
            list.Sort((a, b) => (a.IsFolder ? keys[a.Index] : a.Index).CompareTo(b.IsFolder ? keys[b.Index] : b.Index));

        var rows = new List<SpotifyTreeRow>();
        var emitted = new bool[tree.Folders.Count];
        void Emit(string id, int depth)
        {
            if (!children.TryGetValue(id, out var list)) return;
            foreach (var (isF, idx) in list)
            {
                if (!isF) { rows.Add(new SpotifyTreeRow(false, depth, idx)); continue; }
                if (emitted[idx]) continue;
                emitted[idx] = true;
                rows.Add(new SpotifyTreeRow(true, depth, idx));
                if (isExpanded(tree.Folders[idx].Id))
                    Emit(tree.Folders[idx].Id, depth + 1);
            }
        }
        if (string.IsNullOrEmpty(rootFolderId) || folderIdx.ContainsKey(rootFolderId))
            Emit(rootFolderId, 0);
        return rows;
    }
}
