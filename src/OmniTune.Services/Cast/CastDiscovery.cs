using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Linq;
using System.Net;
using System.Net.NetworkInformation;
using System.Net.Sockets;
using System.Threading;
using System.Threading.Tasks;
using OmniTune.Core;

namespace OmniTune.Services.Cast;

public sealed class CastDiscoveryService
{
    public async Task<List<CastDevice>> DiscoverAsync(CancellationToken ct = default)
    {
        var byId = new ConcurrentDictionary<string, CastDevice>(StringComparer.OrdinalIgnoreCase);
        using var timeoutCts = CancellationTokenSource.CreateLinkedTokenSource(ct);
        timeoutCts.CancelAfter(2600);

        var localIps = GetActiveIPv4Addresses();
        if (localIps.Count == 0) localIps.Add(IPAddress.Any);

        var tasks = new List<Task>();
        foreach (var ip in localIps)
        {
            tasks.Add(ScanSsdpAsync(ip, CastProtocol.MediaRendererTarget, byId, timeoutCts.Token));
            tasks.Add(ScanSsdpAsync(ip, CastProtocol.ZonePlayerTarget, byId, timeoutCts.Token));
            tasks.Add(ScanMdnsCastAsync(ip, byId, timeoutCts.Token));
        }

        try { await Task.WhenAll(tasks); } catch { }
        return byId.Values
            .OrderBy(d => d.Kind == "cast" ? 0 : d.Kind == "sonos" ? 1 : 2)
            .ThenBy(d => d.Name, StringComparer.OrdinalIgnoreCase)
            .ToList();
    }

    private static List<IPAddress> GetActiveIPv4Addresses()
    {
        var list = new List<IPAddress>();
        try
        {
            foreach (var ni in NetworkInterface.GetAllNetworkInterfaces())
            {
                if (ni.OperationalStatus != OperationalStatus.Up) continue;
                if (ni.NetworkInterfaceType is NetworkInterfaceType.Loopback or NetworkInterfaceType.Tunnel) continue;
                foreach (var ua in ni.GetIPProperties().UnicastAddresses)
                {
                    if (ua.Address.AddressFamily == AddressFamily.InterNetwork && !IPAddress.IsLoopback(ua.Address))
                        list.Add(ua.Address);
                }
            }
        }
        catch { }
        return list;
    }

    private static async Task ScanSsdpAsync(IPAddress localIp, string searchTarget, ConcurrentDictionary<string, CastDevice> byId, CancellationToken ct)
    {
        var locations = new ConcurrentDictionary<string, byte>(StringComparer.OrdinalIgnoreCase);
        try
        {
            using var udp = new UdpClient(new IPEndPoint(localIp, 0));
            udp.EnableBroadcast = true;
            var msg = CastProtocol.BuildSsdpSearch(searchTarget, 2);
            var targetEp = new IPEndPoint(IPAddress.Parse(CastProtocol.SsdpAddress), CastProtocol.SsdpPort);
            await udp.SendAsync(msg, msg.Length, targetEp);

            while (!ct.IsCancellationRequested)
            {
                var res = await udp.ReceiveAsync(ct);
                var text = System.Text.Encoding.UTF8.GetString(res.Buffer);
                var parsed = CastProtocol.ParseSsdpReply(text);
                if (parsed != null && locations.TryAdd(parsed.Value.Location, 0))
                {
                    _ = Task.Run(async () =>
                    {
                        try
                        {
                            var xml = await HttpHelper.Client.GetStringAsync(parsed.Value.Location, ct);
                            var dev = CastProtocol.ParseUpnpDescription(xml, parsed.Value.Location);
                            if (dev != null) byId.TryAdd(dev.Id, dev);
                        }
                        catch { }
                    }, ct);
                }
            }
        }
        catch { }
    }

    private static async Task ScanMdnsCastAsync(IPAddress localIp, ConcurrentDictionary<string, CastDevice> byId, CancellationToken ct)
    {
        try
        {
            using var udp = new UdpClient(new IPEndPoint(localIp, 0));
            var q = CastProtocol.BuildMdnsPtrQuery();
            var mdnsEp = new IPEndPoint(IPAddress.Parse(CastProtocol.MdnsAddress), CastProtocol.MdnsPort);
            await udp.SendAsync(q, q.Length, mdnsEp);

            while (!ct.IsCancellationRequested)
            {
                var res = await udp.ReceiveAsync(ct);
                var devs = CastProtocol.ParseMdnsCastDevices(res.Buffer, res.RemoteEndPoint.Address.ToString());
                foreach (var d in devs)
                    byId.TryAdd(d.Id, d);
            }
        }
        catch { }
    }
}
