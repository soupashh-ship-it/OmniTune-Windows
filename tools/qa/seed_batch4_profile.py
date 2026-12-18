from pathlib import Path
import math
import random
import struct
import sys
import tempfile
import uuid
import zlib

root = Path(tempfile.gettempdir()) / ("omnitune-batch4-qa-" + uuid.uuid4().hex)
root.mkdir()
(root / ".batch3-qa").write_text("OmniTune isolated visual fixture v1", encoding="utf-8")
(root / ".batch4-sanitized-qa").write_text("Synthetic Batch 4 profile v1", encoding="utf-8")
art = root / "qa-art"
art.mkdir()

def png(path, w, h, seed):
    rng = random.Random(seed)
    palette = [(24, 40, 59), (46, 32, 57), (26, 49, 43), (57, 38, 29)][seed % 4]
    rows = bytearray()
    for y in range(h):
        rows.append(0)
        for x in range(w):
            u, v = x / w, y / h
            sun = max(0, 1 - math.hypot((u-.68)*2.8, (v-.32)*2.1))
            ridge = .57 + .06*math.sin(u*12+seed) + .025*math.sin(u*29)
            noise = rng.randrange(-2, 3)
            c = [int(palette[k]*(.55 if v > ridge else 1.2) + sun*(75, 82, 70)[k] + noise) for k in range(3)]
            rows.extend(max(0, min(255, a)) for a in c)
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind+data) & 0xffffffff)
    data = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w,h,8,2,0,0,0))
    path.write_bytes(data + chunk(b"IDAT", zlib.compress(bytes(rows), 6)) + chunk(b"IEND", b""))

png(art / "banner.png", 1200, 400, 0)
for i in range(12):
    png(art / f"cover-{i}.png", 240, 240, i)
print(root)
