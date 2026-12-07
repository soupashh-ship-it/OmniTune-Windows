using System;
using System.Buffers.Binary;
using System.Collections.Generic;

namespace OmniTune.Services.Recognition;

public readonly record struct SignaturePeak(uint Pass, ushort Magnitude, ushort Bin)
{
    public double Hz => Bin * (ShazamSignature.DefaultSampleRate / 2.0 / 1024.0 / 64.0);
    public double Seconds => Pass * (double)ShazamSignature.Hop / ShazamSignature.DefaultSampleRate;
}

public sealed class ShazamSignature
{
    public const uint DefaultSampleRate = 16000;
    public const int Hop = 128;
    public const int BandCount = 4;
    private const int HeaderSize = 48;
    private const uint Magic1 = 0xcafe2580;
    private const uint Magic2 = 0x94119c00;
    private const uint FixedVal = (15u << 19) + 0x40000;
    private const uint ContentsTag = 0x40000000;
    private const uint BandTag = 0x60030040;

    public uint SampleRate { get; set; } = DefaultSampleRate;
    public uint Samples { get; set; }
    public List<SignaturePeak>[] Bands { get; } =
    [
        new List<SignaturePeak>(),
        new List<SignaturePeak>(),
        new List<SignaturePeak>(),
        new List<SignaturePeak>()
    ];

    public double Seconds => SampleRate > 0 ? (double)Samples / SampleRate : 0.0;

    public int PeakCount
    {
        get
        {
            int n = 0;
            for (int i = 0; i < BandCount; i++) n += Bands[i].Count;
            return n;
        }
    }

    public static int BandOf(double hz)
    {
        if (hz >= 250 && hz < 520) return 0;
        if (hz >= 520 && hz < 1450) return 1;
        if (hz >= 1450 && hz < 3500) return 2;
        if (hz >= 3500 && hz <= 5500) return 3;
        return -1;
    }

    private static uint SampleRateId(uint rate) => rate switch
    {
        8000 => 1,
        11025 => 2,
        16000 => 3,
        32000 => 4,
        44100 => 5,
        48000 => 6,
        _ => 3
    };

    private static uint RateOfId(uint id) => id switch
    {
        1 => 8000,
        2 => 11025,
        3 => 16000,
        4 => 32000,
        5 => 44100,
        6 => 48000,
        _ => 0
    };

    private static void Put32(List<byte> outBuf, uint v)
    {
        outBuf.Add((byte)v);
        outBuf.Add((byte)(v >> 8));
        outBuf.Add((byte)(v >> 16));
        outBuf.Add((byte)(v >> 24));
    }

    private static void Put16(List<byte> outBuf, ushort v)
    {
        outBuf.Add((byte)v);
        outBuf.Add((byte)(v >> 8));
    }

    private static void Set32(List<byte> outBuf, int at, uint v)
    {
        outBuf[at] = (byte)v;
        outBuf[at + 1] = (byte)(v >> 8);
        outBuf[at + 2] = (byte)(v >> 16);
        outBuf[at + 3] = (byte)(v >> 24);
    }

    private static readonly uint[] CrcTable = BuildCrcTable();

    private static uint[] BuildCrcTable()
    {
        var t = new uint[256];
        for (uint i = 0; i < 256; i++)
        {
            uint c = i;
            for (int k = 0; k < 8; k++) c = (c & 1) != 0 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }

    public static uint ComputeCrc32(ReadOnlySpan<byte> bytes)
    {
        uint c = 0xFFFFFFFFu;
        for (int i = 0; i < bytes.Length; i++)
            c = CrcTable[(c ^ bytes[i]) & 0xFF] ^ (c >> 8);
        return c ^ 0xFFFFFFFFu;
    }

    public byte[] Encode()
    {
        var outBuf = new List<byte>(HeaderSize + 512);
        for (int i = 0; i < HeaderSize; i++) outBuf.Add(0);
        Put32(outBuf, ContentsTag);
        Put32(outBuf, 0);

        for (int band = 0; band < BandCount; band++)
        {
            var peaks = Bands[band];
            if (peaks.Count == 0) continue;
            var buf = new List<byte>(peaks.Count * 5);
            uint offset = 0;
            foreach (var p in peaks)
            {
                uint pass = Math.Max(p.Pass, offset);
                if (pass - offset >= 255)
                {
                    buf.Add(0xff);
                    Put32(buf, pass);
                    offset = pass;
                }
                buf.Add((byte)(pass - offset));
                Put16(buf, p.Magnitude);
                Put16(buf, p.Bin);
                offset = pass;
            }
            Put32(outBuf, BandTag + (uint)band);
            Put32(outBuf, (uint)buf.Count);
            outBuf.AddRange(buf);
            int pad = (4 - buf.Count % 4) % 4;
            for (int i = 0; i < pad; i++) outBuf.Add(0);
        }

        uint size = (uint)(outBuf.Count - HeaderSize);
        Set32(outBuf, HeaderSize + 4, size);
        Set32(outBuf, 0, Magic1);
        Set32(outBuf, 8, size);
        Set32(outBuf, 12, Magic2);
        Set32(outBuf, 28, SampleRateId(SampleRate) << 27);
        Set32(outBuf, 40, Samples + (uint)(SampleRate * 0.24));
        Set32(outBuf, 44, FixedVal);

        var arr = outBuf.ToArray();
        uint crc = ComputeCrc32(arr.AsSpan(8));
        BinaryPrimitives.WriteUInt32LittleEndian(arr.AsSpan(4, 4), crc);
        return arr;
    }

    public string ToDataUri() => "data:audio/vnd.shazam.sig;base64," + Convert.ToBase64String(Encode());

    public static ShazamSignature? Decode(ReadOnlySpan<byte> b)
    {
        if (b.Length < HeaderSize + 8) return null;
        if (BinaryPrimitives.ReadUInt32LittleEndian(b[..4]) != Magic1 ||
            BinaryPrimitives.ReadUInt32LittleEndian(b.Slice(12, 4)) != Magic2)
            return null;
        if (BinaryPrimitives.ReadUInt32LittleEndian(b.Slice(4, 4)) != ComputeCrc32(b[8..]))
            return null;

        uint size = BinaryPrimitives.ReadUInt32LittleEndian(b.Slice(8, 4));
        if (size != b.Length - HeaderSize ||
            BinaryPrimitives.ReadUInt32LittleEndian(b.Slice(HeaderSize, 4)) != ContentsTag ||
            BinaryPrimitives.ReadUInt32LittleEndian(b.Slice(HeaderSize + 4, 4)) != size)
            return null;

        var s = new ShazamSignature
        {
            SampleRate = RateOfId(BinaryPrimitives.ReadUInt32LittleEndian(b.Slice(28, 4)) >> 27)
        };
        if (s.SampleRate == 0) return null;

        uint withLead = BinaryPrimitives.ReadUInt32LittleEndian(b.Slice(40, 4));
        uint lead = (uint)(s.SampleRate * 0.24);
        s.Samples = withLead >= lead ? withLead - lead : 0;

        int at = HeaderSize + 8;
        while (at + 8 <= b.Length)
        {
            uint tag = BinaryPrimitives.ReadUInt32LittleEndian(b.Slice(at, 4));
            uint len = BinaryPrimitives.ReadUInt32LittleEndian(b.Slice(at + 4, 4));
            at += 8;
            if (tag < BandTag || tag >= BandTag + BandCount || at + len > b.Length) return null;

            var peaks = s.Bands[tag - BandTag];
            int end = at + (int)len;
            uint offset = 0;
            while (at < end)
            {
                byte delta = b[at++];
                if (delta == 0xff)
                {
                    if (at + 5 > end) return null;
                    offset = BinaryPrimitives.ReadUInt32LittleEndian(b.Slice(at, 4));
                    at += 4;
                    delta = b[at++];
                }
                if (at + 4 > end) return null;
                uint pass = offset + delta;
                ushort mag = BinaryPrimitives.ReadUInt16LittleEndian(b.Slice(at, 2));
                ushort bin = BinaryPrimitives.ReadUInt16LittleEndian(b.Slice(at + 2, 2));
                at += 4;
                offset = pass;
                peaks.Add(new SignaturePeak(pass, mag, bin));
            }
            at = end + ((4 - (int)len % 4) % 4);
        }
        return s;
    }
}

public sealed class ShazamSignatureGenerator
{
    private const int FftSize = 2048;
    private const int Bins = FftSize / 2 + 1;
    private const int History = 256;
    private const float MinPower = 1f / 64f;
    private static readonly int[] OtherHops = [-53, -45, 165, 172, 179, 186, 193, 200, 214, 221, 228, 235, 242, 249];
    private static readonly int[] Neighbors = [-10, -7, -4, -3, 1, 2, 5, 8];

    private readonly float[] _ring = new float[FftSize];
    private readonly float[] _pending = new float[ShazamSignature.Hop];
    private int _pendingCount;
    private int _ringPos;
    private readonly float[][] _spectra = new float[History][];
    private readonly float[][] _spread = new float[History][];
    private readonly float[] _spreadScratch = new float[Bins];
    private int _written;
    private readonly float[] _window = new float[FftSize];
    private readonly float[] _re = new float[FftSize];
    private readonly float[] _im = new float[FftSize];
    private readonly float[] _cosT = new float[FftSize / 2];
    private readonly float[] _sinT = new float[FftSize / 2];
    private readonly ushort[] _bitrev = new ushort[FftSize];
    private readonly List<SignaturePeak>[] _peaks =
    [
        new List<SignaturePeak>(),
        new List<SignaturePeak>(),
        new List<SignaturePeak>(),
        new List<SignaturePeak>()
    ];
    private uint _fed;

    public uint SamplesFed => _fed;

    public ShazamSignatureGenerator()
    {
        for (int i = 0; i < History; i++)
        {
            _spectra[i] = new float[Bins];
            _spread[i] = new float[Bins];
        }
        for (int i = 0; i < FftSize; i++)
            _window[i] = (float)(0.5 - 0.5 * Math.Cos(2.0 * Math.PI * (i + 1) / (FftSize + 1)));
        for (int i = 0; i < FftSize / 2; i++)
        {
            _cosT[i] = (float)Math.Cos(2.0 * Math.PI * i / FftSize);
            _sinT[i] = (float)-Math.Sin(2.0 * Math.PI * i / FftSize);
        }
        for (int i = 0; i < FftSize; i++)
        {
            int r = 0;
            for (int b = 0, v = i; b < 11; b++, v >>= 1) r = (r << 1) | (v & 1);
            _bitrev[i] = (ushort)r;
        }
        Reset();
    }

    public void Reset()
    {
        Array.Clear(_ring);
        _ringPos = 0;
        _pendingCount = 0;
        for (int i = 0; i < History; i++)
        {
            Array.Clear(_spectra[i]);
            Array.Clear(_spread[i]);
        }
        _written = 0;
        for (int b = 0; b < ShazamSignature.BandCount; b++) _peaks[b].Clear();
        _fed = 0;
    }

    public void Feed(ReadOnlySpan<float> samples)
    {
        _fed += (uint)samples.Length;
        int i = 0;
        if (_pendingCount > 0)
        {
            int take = Math.Min(samples.Length, ShazamSignature.Hop - _pendingCount);
            samples[..take].CopyTo(_pending.AsSpan(_pendingCount));
            _pendingCount += take;
            i = take;
            if (_pendingCount < ShazamSignature.Hop) return;
            ProcessHop(_pending);
            _pendingCount = 0;
        }
        for (; i + ShazamSignature.Hop <= samples.Length; i += ShazamSignature.Hop)
            ProcessHop(samples.Slice(i, ShazamSignature.Hop));
        if (i < samples.Length)
        {
            int rem = samples.Length - i;
            samples[i..].CopyTo(_pending);
            _pendingCount = rem;
        }
    }

    private void ProcessHop(ReadOnlySpan<float> hop)
    {
        for (int i = 0; i < ShazamSignature.Hop; i++)
            _ring[_ringPos + i] = Math.Clamp(hop[i] * 32768f, -32768f, 32767f);
        _ringPos = (_ringPos + ShazamSignature.Hop) & (FftSize - 1);
        ComputeFft();
        SpreadSpectrum();
        _written++;
        if (_written >= 46) FindPeaks();
    }

    private void ComputeFft()
    {
        for (int i = 0; i < FftSize; i++)
        {
            int br = _bitrev[i];
            _re[br] = _ring[(i + _ringPos) & (FftSize - 1)] * _window[i];
            _im[br] = 0;
        }
        for (int len = 2; len <= FftSize; len <<= 1)
        {
            int half = len / 2;
            int step = FftSize / len;
            for (int start = 0; start < FftSize; start += len)
            {
                for (int k = 0; k < half; k++)
                {
                    float wr = _cosT[k * step], wi = _sinT[k * step];
                    int a = start + k, b = a + half;
                    float tr = _re[b] * wr - _im[b] * wi;
                    float ti = _re[b] * wi + _im[b] * wr;
                    _re[b] = _re[a] - tr;
                    _im[b] = _im[a] - ti;
                    _re[a] += tr;
                    _im[a] += ti;
                }
            }
        }
        var output = _spectra[_written & (History - 1)];
        const float norm = 1f / (1 << 17);
        for (int i = 0; i < Bins; i++)
            output[i] = Math.Max((_re[i] * _re[i] + _im[i] * _im[i]) * norm, 1e-10f);
    }

    private void SpreadSpectrum()
    {
        Array.Copy(_spectra[_written & (History - 1)], _spreadScratch, Bins);
        for (int i = 0; i < Bins - 2; i++)
            _spreadScratch[i] = Math.Max(_spreadScratch[i], Math.Max(_spreadScratch[i + 1], _spreadScratch[i + 2]));

        for (int i = 0; i < Bins; i++)
        {
            float v = _spreadScratch[i];
            foreach (int back in new[] { 1, 3, 6 })
            {
                var older = _spread[(_written - back) & (History - 1)];
                v = Math.Max(v, older[i]);
                older[i] = v;
            }
        }
        Array.Copy(_spreadScratch, _spread[_written & (History - 1)], Bins);
    }

    private void FindPeaks()
    {
        int next = _written;
        var cand = _spectra[(next - 46) & (History - 1)];
        var before = _spread[(next - 49) & (History - 1)];
        uint pass = (uint)(_written - 46);

        static float LogMag(float p) => MathF.Log(Math.Max(MinPower, p)) * 1477.3f + 6144f;

        for (int bin = 10; bin <= 1014; bin++)
        {
            float v = cand[bin];
            if (v < MinPower || v < before[bin - 1]) continue;

            float around = 0;
            foreach (int off in Neighbors)
                around = Math.Max(around, before[bin + off]);
            if (v <= around) continue;

            float others = around;
            foreach (int off in OtherHops)
                others = Math.Max(others, _spread[(next + off) & (History - 1)][bin - 1]);
            if (v <= others) continue;

            float m = LogMag(v), lo = LogMag(cand[bin - 1]), hi = LogMag(cand[bin + 1]);
            float curve = m * 2f - lo - hi;
            float shift = curve > 0f ? (hi - lo) * 32f / curve : 0f;
            float bin64 = bin * 64f + shift;
            if (bin64 <= 0f || bin64 >= 65535f) continue;

            var peak = new SignaturePeak(
                pass,
                (ushort)Math.Clamp(m, 0f, 65535f),
                (ushort)bin64);
            int band = ShazamSignature.BandOf(peak.Hz);
            if (band < 0) continue;
            _peaks[band].Add(peak);
        }
    }

    public ShazamSignature BuildSignature()
    {
        var s = new ShazamSignature { Samples = _fed };
        for (int b = 0; b < ShazamSignature.BandCount; b++)
            s.Bands[b].AddRange(_peaks[b]);
        return s;
    }

    public static ShazamSignature MakeSignature(ReadOnlySpan<float> samples)
    {
        var g = new ShazamSignatureGenerator();
        g.Feed(samples);
        return g.BuildSignature();
    }
}
