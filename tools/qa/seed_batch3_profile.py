"""Create a disposable Batch 3 visual QA profile. Requires Pillow."""
import argparse
import math
import random
import tempfile
import wave
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

parser = argparse.ArgumentParser()
parser.add_argument("directory", type=Path)
args = parser.parse_args()
root = args.directory.resolve()
if not root.is_relative_to(Path(tempfile.gettempdir()).resolve()) or root.exists():
    raise SystemExit("Choose a new directory under the system temporary directory.")
root.mkdir(parents=True)
art = root / "qa-art"
art.mkdir()
rng = random.Random(334)
palettes = [
    ((13, 29, 48), (83, 130, 151), (228, 174, 105)),
    ((32, 19, 46), (136, 76, 110), (231, 158, 112)),
    ((16, 34, 35), (70, 125, 109), (204, 182, 119)),
    ((35, 26, 25), (150, 85, 59), (236, 187, 135)),
]
def landscape(w, h, palette, seed):
    rand = random.Random(seed)
    dark, mid, sun = palette
    im = Image.new("RGB", (w, h))
    px = im.load()
    for y in range(h):
        t = min(1, y / (h * .78))
        for x in range(w):
            glow = max(0, 1 - math.hypot((x-w*.67)/w*2.5, (y-h*.36)/h*1.8))
            n = rand.uniform(-3, 3)
            px[x,y] = tuple(max(0,min(255,int(dark[c]*(1-t)+mid[c]*t+glow*(sun[c]-mid[c])*.46+n))) for c in range(3))
    d = ImageDraw.Draw(im, "RGBA")
    r = h*.13
    d.ellipse((w*.67-r,h*.35-r,w*.67+r,h*.35+r),fill=(*sun,235))
    for layer in range(6):
        points = []
        for x in range(0,w+3,3):
            u=x/w
            y=h*(.51+layer*.067 + .07*math.sin(u*10+layer*1.8) + .024*math.sin(u*25+layer))
            points.append((x,int(y)))
        col = tuple(int(dark[c]*(.55+layer*.07)) for c in range(3))
        d.polygon(points+[(w,h),(0,h)], fill=(*col,255))
        d.line(points,fill=(*sun,80-layer*9),width=max(1,h//300))
    return im
landscape(1600,520,palettes[0],12).save(art/"banner.png")
for i in range(12):
    landscape(400,400,palettes[i%4],i+50).save(art/f"cover-{i}.png")
audio = root / "Audio"
audio.mkdir()
with wave.open(str(audio / "Northbound.wav"), "wb") as wav:
    wav.setnchannels(1)
    wav.setsampwidth(2)
    wav.setframerate(44100)
    for _ in range(247):
        wav.writeframesraw(bytes(88200))
(root/".batch3-qa").write_text("OmniTune isolated visual fixture v1", encoding="utf-8")
print(root)
