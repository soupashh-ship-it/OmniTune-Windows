using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Security;
using System.Text;
using System.Xml.Linq;

namespace OmniTune.Services.Cast;

public enum CastKind { Cast, Dlna, Sonos }
public enum CastLook { Tv, Speaker, Group }

public sealed record CastDevice(
    string Id,
    string Name,
    string Address,
    string Kind)
{
    public CastLook Look { get; init; } = CastLook.Tv;
    public string Ip { get; init; } = "";
    public int Port { get; init; }
    public string Model { get; init; } = "";
    public string Manufacturer { get; init; } = "";
    public string Location { get; init; } = "";
    public string AvTransportUrl { get; init; } = "";
    public string RenderingControlUrl { get; init; } = "";
    public string ConnectionManagerUrl { get; init; } = "";

    public string KindDisplay => Kind switch
    {
        "cast" => "Chromecast",
        "sonos" => "Sonos",
        _ => "DLNA"
    };
}

public static class CastProtocol
{
    public const string SsdpAddress = "239.255.255.250";
    public const int SsdpPort = 1900;
    public const string MdnsAddress = "224.0.0.251";
    public const int MdnsPort = 5353;
    public const string CastServiceName = "_googlecast._tcp.local";
    public const string MediaRendererTarget = "urn:schemas-upnp-org:device:MediaRenderer:1";
    public const string ZonePlayerTarget = "urn:schemas-upnp-org:device:ZonePlayer:1";
    public const string AvTransportService = "urn:schemas-upnp-org:service:AVTransport:1";
    public const string RenderingControlService = "urn:schemas-upnp-org:service:RenderingControl:1";
    public const string ConnectionManagerService = "urn:schemas-upnp-org:service:ConnectionManager:1";

    public static byte[] BuildSsdpSearch(string searchTarget, int mxSeconds = 2) =>
        Encoding.ASCII.GetBytes(
            $"M-SEARCH * HTTP/1.1\r\nHOST: {SsdpAddress}:{SsdpPort}\r\nMAN: \"ssdp:discover\"\r\nMX: {mxSeconds}\r\nST: {searchTarget}\r\n\r\n");

    public static (string Location, string St, string Usn)? ParseSsdpReply(string datagram)
    {
        if (!datagram.StartsWith("HTTP/1.", StringComparison.OrdinalIgnoreCase)) return null;
        string location = "", st = "", usn = "";
        foreach (var raw in datagram.Split(["\r\n", "\n"], StringSplitOptions.RemoveEmptyEntries))
        {
            int c = raw.IndexOf(':');
            if (c <= 0) continue;
            var k = raw[..c].Trim();
            var v = raw[(c + 1)..].Trim();
            if (k.Equals("LOCATION", StringComparison.OrdinalIgnoreCase)) location = v;
            else if (k.Equals("ST", StringComparison.OrdinalIgnoreCase)) st = v;
            else if (k.Equals("USN", StringComparison.OrdinalIgnoreCase)) usn = v;
        }
        return string.IsNullOrEmpty(location) ? null : (location, st, usn);
    }

    public static CastDevice? ParseUpnpDescription(string xmlText, string location)
    {
        try
        {
            var doc = XDocument.Parse(xmlText);
            var devices = doc.Descendants().Where(e => e.Name.LocalName == "device");
            XElement? targetDev = null;
            string avUrl = "", rcUrl = "", cmUrl = "";
            var baseUrl = doc.Descendants().FirstOrDefault(e => e.Name.LocalName == "URLBase")?.Value.Trim();
            if (string.IsNullOrEmpty(baseUrl)) baseUrl = location;

            foreach (var dev in devices)
            {
                string foundAv = "", foundRc = "", foundCm = "";
                foreach (var svc in dev.Elements().Where(e => e.Name.LocalName == "serviceList").SelectMany(l => l.Elements().Where(e => e.Name.LocalName == "service")))
                {
                    var svcType = svc.Elements().FirstOrDefault(e => e.Name.LocalName == "serviceType")?.Value.Trim() ?? "";
                    var ctrlUrl = svc.Elements().FirstOrDefault(e => e.Name.LocalName == "controlURL")?.Value.Trim() ?? "";
                    if (string.IsNullOrEmpty(ctrlUrl)) continue;
                    var abs = ResolveUrl(baseUrl, ctrlUrl);
                    if (svcType.Contains("AVTransport", StringComparison.OrdinalIgnoreCase)) foundAv = abs;
                    else if (svcType.Contains("RenderingControl", StringComparison.OrdinalIgnoreCase)) foundRc = abs;
                    else if (svcType.Contains("ConnectionManager", StringComparison.OrdinalIgnoreCase)) foundCm = abs;
                }
                if (!string.IsNullOrEmpty(foundAv))
                {
                    targetDev = dev;
                    avUrl = foundAv;
                    rcUrl = foundRc;
                    cmUrl = foundCm;
                    break;
                }
            }
            if (targetDev == null) return null;

            string GetChild(string local) => targetDev.Elements().FirstOrDefault(e => e.Name.LocalName == local)?.Value.Trim() ?? "";
            var name = GetChild("friendlyName");
            var model = GetChild("modelName");
            var mfg = GetChild("manufacturer");
            var udn = GetChild("UDN").ToLowerInvariant();
            bool isSonos = mfg.Contains("Sonos", StringComparison.OrdinalIgnoreCase) || model.Contains("Sonos", StringComparison.OrdinalIgnoreCase);
            var uri = new Uri(location);
            return new CastDevice(
                Id: string.IsNullOrEmpty(udn) ? $"upnp:{location}" : $"upnp:{udn}",
                Name: string.IsNullOrEmpty(name) ? $"Renderer ({uri.Host})" : name,
                Address: location,
                Kind: isSonos ? "sonos" : "dlna")
            {
                Look = isSonos ? CastLook.Speaker : CastLook.Tv,
                Ip = uri.Host,
                Port = uri.Port > 0 ? uri.Port : 80,
                Model = model,
                Manufacturer = mfg,
                Location = location,
                AvTransportUrl = avUrl,
                RenderingControlUrl = rcUrl,
                ConnectionManagerUrl = cmUrl
            };
        }
        catch { return null; }
    }

    public static string ResolveUrl(string baseUrl, string reference)
    {
        if (Uri.TryCreate(reference, UriKind.Absolute, out var abs)) return abs.ToString();
        if (Uri.TryCreate(baseUrl, UriKind.Absolute, out var b) && Uri.TryCreate(b, reference, out var resolved))
            return resolved.ToString();
        return reference;
    }

    public static string BuildSoapEnvelope(string serviceType, string action, IEnumerable<(string Name, string Value)> args)
    {
        var sb = new StringBuilder();
        sb.Append("<?xml version=\"1.0\" encoding=\"utf-8\"?>");
        sb.Append("<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\">");
        sb.Append("<s:Body>");
        sb.Append($"<u:{action} xmlns:u=\"{SecurityElement.Escape(serviceType)}\">");
        foreach (var (k, v) in args)
            sb.Append($"<{k}>{SecurityElement.Escape(v)}</{k}>");
        sb.Append($"</u:{action}>");
        sb.Append("</s:Body></s:Envelope>");
        return sb.ToString();
    }

    public static (bool Ok, Dictionary<string, string> Values, string Error) ParseSoapAnswer(string xml)
    {
        try
        {
            var doc = XDocument.Parse(xml);
            var fault = doc.Descendants().FirstOrDefault(e => e.Name.LocalName == "Fault");
            if (fault != null)
            {
                var desc = fault.Descendants().FirstOrDefault(e => e.Name.LocalName == "errorDescription")?.Value
                        ?? fault.Descendants().FirstOrDefault(e => e.Name.LocalName == "faultstring")?.Value
                        ?? "UPnP Fault";
                return (false, [], desc);
            }
            var resp = doc.Descendants().FirstOrDefault(e => e.Name.LocalName.EndsWith("Response", StringComparison.Ordinal));
            var vals = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
            if (resp != null)
            {
                foreach (var el in resp.Elements())
                    vals[el.Name.LocalName] = el.Value;
            }
            return (true, vals, "");
        }
        catch (Exception ex) { return (false, [], ex.Message); }
    }

    public static string BuildDidlLite(string title, string artist, string album, string coverUrl, string mediaUrl, string mime, long durationMs, bool live = false)
    {
        var cls = live ? "object.item.audioItem.audioBroadcast" : "object.item.audioItem.musicTrack";
        var pInfo = $"http-get:*:{mime}:DLNA.ORG_OP={(live ? "00" : "01")};DLNA.ORG_CI=0;DLNA.ORG_FLAGS=01700000000000000000000000000000";
        var durAttr = !live && durationMs > 0 ? $" duration=\"{FormatHms(durationMs)}\"" : "";
        var sb = new StringBuilder();
        sb.Append("<DIDL-Lite xmlns=\"urn:schemas-upnp-org:metadata-1-0/DIDL-Lite/\" xmlns:dc=\"http://purl.org/dc/elements/1.1/\" xmlns:upnp=\"urn:schemas-upnp-org:metadata-1-0/upnp/\">");
        sb.Append("<item id=\"0\" parentID=\"-1\" restricted=\"1\">");
        sb.Append($"<dc:title>{SecurityElement.Escape(title)}</dc:title>");
        if (!string.IsNullOrEmpty(artist)) sb.Append($"<upnp:artist>{SecurityElement.Escape(artist)}</upnp:artist>");
        if (!string.IsNullOrEmpty(album)) sb.Append($"<upnp:album>{SecurityElement.Escape(album)}</upnp:album>");
        if (!string.IsNullOrEmpty(coverUrl)) sb.Append($"<upnp:albumArtURI>{SecurityElement.Escape(coverUrl)}</upnp:albumArtURI>");
        sb.Append($"<upnp:class>{cls}</upnp:class>");
        sb.Append($"<res protocolInfo=\"{SecurityElement.Escape(pInfo)}\"{durAttr}>{SecurityElement.Escape(mediaUrl)}</res>");
        sb.Append("</item></DIDL-Lite>");
        return sb.ToString();
    }

    public static string FormatHms(long ms)
    {
        if (ms < 0) ms = 0;
        var ts = TimeSpan.FromMilliseconds(ms);
        return $"{(int)ts.TotalHours}:{ts.Minutes:D2}:{ts.Seconds:D2}";
    }

    public static long ParseHms(string text)
    {
        if (string.IsNullOrWhiteSpace(text) || text.Equals("NOT_IMPLEMENTED", StringComparison.OrdinalIgnoreCase)) return -1;
        var parts = text.Trim().Split(':');
        if (parts.Length != 3) return -1;
        if (!int.TryParse(parts[0], out int h) || !int.TryParse(parts[1], out int m) || !double.TryParse(parts[2], System.Globalization.CultureInfo.InvariantCulture, out double s))
            return -1;
        return (long)((h * 3600.0 + m * 60.0 + s) * 1000.0);
    }

    // ---- mDNS query & parser (_googlecast._tcp.local) ----
    public static byte[] BuildMdnsPtrQuery(string serviceName = CastServiceName)
    {
        using var ms = new MemoryStream();
        ms.Write([0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0]); // Id=0, Flags=0, QdCount=1
        foreach (var lbl in serviceName.Split('.', StringSplitOptions.RemoveEmptyEntries))
        {
            var b = Encoding.UTF8.GetBytes(lbl);
            ms.WriteByte((byte)b.Length);
            ms.Write(b);
        }
        ms.WriteByte(0);
        ms.Write([0, 12]); // Type PTR (12)
        ms.Write([0x80, 1]); // Class IN with QU (unicast-response) bit set
        return ms.ToArray();
    }

    public static List<CastDevice> ParseMdnsCastDevices(byte[] packet, string sourceIp)
    {
        var result = new List<CastDevice>();
        if (packet.Length < 12) return result;
        int flags = (packet[2] << 8) | packet[3];
        if ((flags & 0x8000) == 0) return result; // not a response

        int qd = (packet[4] << 8) | packet[5];
        int an = (packet[6] << 8) | packet[7];
        int ns = (packet[8] << 8) | packet[9];
        int ar = (packet[10] << 8) | packet[11];
        int pos = 12;

        static string ReadName(byte[] buf, ref int p)
        {
            var parts = new List<string>();
            int jumps = 0;
            int saveEnd = -1;
            int cur = p;
            while (cur < buf.Length)
            {
                byte len = buf[cur];
                if (len == 0) { cur++; break; }
                if ((len & 0xC0) == 0xC0)
                {
                    if (cur + 1 >= buf.Length) return "";
                    if (saveEnd < 0) saveEnd = cur + 2;
                    cur = ((len & 0x3F) << 8) | buf[cur + 1];
                    if (++jumps > 16) return "";
                    continue;
                }
                cur++;
                if (cur + len > buf.Length) return "";
                parts.Add(Encoding.UTF8.GetString(buf, cur, len));
                cur += len;
            }
            p = saveEnd >= 0 ? saveEnd : cur;
            return string.Join(".", parts).ToLowerInvariant();
        }

        for (int i = 0; i < qd; i++)
        {
            ReadName(packet, ref pos);
            pos += 4;
            if (pos > packet.Length) return result;
        }

        var ptrInstances = new List<string>();
        var srvMap = new Dictionary<string, (string Host, int Port)>(StringComparer.OrdinalIgnoreCase);
        var txtMap = new Dictionary<string, Dictionary<string, string>>(StringComparer.OrdinalIgnoreCase);
        var aMap = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);

        int total = an + ns + ar;
        for (int i = 0; i < total; i++)
        {
            if (pos >= packet.Length) break;
            var owner = ReadName(packet, ref pos);
            if (pos + 10 > packet.Length) break;
            int type = (packet[pos] << 8) | packet[pos + 1];
            pos += 8; // skip type(2), class(2), ttl(4)
            int rdLen = (packet[pos] << 8) | packet[pos + 1];
            pos += 2;
            int rdEnd = pos + rdLen;
            if (rdEnd > packet.Length) break;

            if (type == 12 && owner.Contains("_googlecast._tcp", StringComparison.OrdinalIgnoreCase))
            {
                int p2 = pos;
                var inst = ReadName(packet, ref p2);
                if (!string.IsNullOrEmpty(inst)) ptrInstances.Add(inst);
            }
            else if (type == 33 && rdLen >= 6) // SRV
            {
                int port = (packet[pos + 4] << 8) | packet[pos + 5];
                int p2 = pos + 6;
                var host = ReadName(packet, ref p2);
                srvMap[owner] = (host, port);
            }
            else if (type == 16) // TXT
            {
                var kv = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
                int p2 = pos;
                while (p2 < rdEnd)
                {
                    int slen = packet[p2++];
                    if (slen <= 0 || p2 + slen > rdEnd) break;
                    var s = Encoding.UTF8.GetString(packet, p2, slen);
                    p2 += slen;
                    int eq = s.IndexOf('=');
                    if (eq > 0) kv[s[..eq]] = s[(eq + 1)..];
                }
                txtMap[owner] = kv;
            }
            else if (type == 1 && rdLen == 4) // A
            {
                aMap[owner] = $"{packet[pos]}.{packet[pos + 1]}.{packet[pos + 2]}.{packet[pos + 3]}";
            }
            pos = rdEnd;
        }

        foreach (var inst in ptrInstances.Distinct(StringComparer.OrdinalIgnoreCase))
        {
            if (!srvMap.TryGetValue(inst, out var srv)) continue;
            txtMap.TryGetValue(inst, out var txt);
            var id = txt != null && txt.TryGetValue("id", out var tid) ? tid : inst;
            var fn = txt != null && txt.TryGetValue("fn", out var tfn) ? tfn : inst.Split('.')[0];
            var md = txt != null && txt.TryGetValue("md", out var tmd) ? tmd : "Chromecast";
            int ca = txt != null && txt.TryGetValue("ca", out var tca) && int.TryParse(tca, out var cv) ? cv : 0;
            var ip = aMap.GetValueOrDefault(srv.Host, sourceIp);
            var look = srv.Port != 8009 && md.Contains("Group", StringComparison.OrdinalIgnoreCase) ? CastLook.Group
                : (ca & 1) == 0 ? CastLook.Speaker : CastLook.Tv;

            result.Add(new CastDevice(
                Id: $"cast:{id}",
                Name: fn,
                Address: $"{ip}:{srv.Port}",
                Kind: "cast")
            {
                Look = look,
                Ip = ip,
                Port = srv.Port > 0 ? srv.Port : 8009,
                Model = md,
                Manufacturer = "Google"
            });
        }
        return result;
    }

    // ---- CASTV2 CastMessage protobuf wire codec (no external protobuf package needed) ----
    public static byte[] EncodeCastMessage(string sourceId, string destinationId, string ns, string payloadUtf8)
    {
        using var ms = new MemoryStream();
        static void WriteVarint(Stream s, ulong v)
        {
            while (v >= 0x80) { s.WriteByte((byte)((v & 0x7F) | 0x80)); v >>= 7; }
            s.WriteByte((byte)v);
        }
        static void WriteFieldStr(Stream s, int field, string val)
        {
            var bytes = Encoding.UTF8.GetBytes(val);
            WriteVarint(s, (ulong)((field << 3) | 2));
            WriteVarint(s, (ulong)bytes.Length);
            s.Write(bytes);
        }
        // protocol_version = 0 (field 1, varint)
        WriteVarint(ms, (1 << 3) | 0);
        WriteVarint(ms, 0);
        WriteFieldStr(ms, 2, sourceId);
        WriteFieldStr(ms, 3, destinationId);
        WriteFieldStr(ms, 4, ns);
        // payload_type = 0 STRING (field 5, varint)
        WriteVarint(ms, (5 << 3) | 0);
        WriteVarint(ms, 0);
        WriteFieldStr(ms, 6, payloadUtf8);

        var body = ms.ToArray();
        var framed = new byte[4 + body.Length];
        framed[0] = (byte)(body.Length >> 24);
        framed[1] = (byte)(body.Length >> 16);
        framed[2] = (byte)(body.Length >> 8);
        framed[3] = (byte)body.Length;
        Buffer.BlockCopy(body, 0, framed, 4, body.Length);
        return framed;
    }

    public static (string Namespace, string Payload)? DecodeCastMessage(byte[] body)
    {
        int p = 0;
        string ns = "", payload = "";
        static ulong ReadVarint(byte[] b, ref int idx)
        {
            ulong r = 0; int shift = 0;
            while (idx < b.Length)
            {
                byte cur = b[idx++];
                r |= (ulong)(cur & 0x7F) << shift;
                if ((cur & 0x80) == 0) break;
                shift += 7;
            }
            return r;
        }
        while (p < body.Length)
        {
            ulong tag = ReadVarint(body, ref p);
            int field = (int)(tag >> 3);
            int wire = (int)(tag & 7);
            if (wire == 0) { ReadVarint(body, ref p); }
            else if (wire == 2)
            {
                int len = (int)ReadVarint(body, ref p);
                if (len < 0 || p + len > body.Length) break;
                if (field == 4) ns = Encoding.UTF8.GetString(body, p, len);
                else if (field == 6) payload = Encoding.UTF8.GetString(body, p, len);
                p += len;
            }
            else break;
        }
        return string.IsNullOrEmpty(ns) ? null : (ns, payload);
    }
}
