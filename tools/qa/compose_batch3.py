"""Assemble native-size WGC panels with explicitly attributed ShadeTube references."""
import argparse
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont, ImageOps

p = argparse.ArgumentParser()
p.add_argument("root", type=Path)
p.add_argument("screenshots", type=Path)
a = p.parse_args()
refs = {
    "artist": "details/artist_populated_shadetube.png",
    "album": "details/artist_latest-release_card_hover_shadetube.png",
    "track-info": "micro-surfaces/track_context_menu_shadetube.png",
    "playlist": "details/liked_songs_playlist_shadetube.png",
    "external": "details/liked_songs_playlist_shadetube.png",
    "blend": "details/liked_songs_playlist_shadetube.png",
    "liked": "details/liked_songs_playlist_shadetube.png",
    "downloads": "categories/downloads_shadetube.png",
    "downloads-empty": "categories/downloads_shadetube.png",
    "local-files": "categories/local_files_shadetube.png",
    "local-files-empty": "categories/local_files_shadetube.png",
    "radio": "categories/radio_populated_shadetube.png",
    "radio-active": "categories/radio_populated_shadetube.png",
    "podcast-discover": "categories/podcasts_browse_shadetube.png",
    "podcast-subscriptions": "categories/podcasts_populated_shadetube.png",
    "podcast-show": "categories/podcasts_populated_shadetube.png",
    "stats-7d": "insights/stats_shadetube.png",
    "stats-30d": "insights/stats_shadetube.png",
    "stats-6m": "insights/stats_all_time_shadetube.png",
    "stats-all": "insights/stats_all_time_shadetube.png",
    "stats-empty": "insights/stats_shadetube.png",
}
font = ImageFont.truetype("segoeui.ttf", 19)
out = a.root / "triptychs"
out.mkdir(parents=True, exist_ok=True)
for before in sorted((a.root/"before").glob("*.png")):
    name, size = before.stem.rsplit("_", 1)
    after = a.root/"after"/before.name
    if not after.exists(): continue
    ref = a.screenshots / refs[name]
    with Image.open(before) as b, Image.open(ref) as r, Image.open(after) as n:
        b, n = b.convert("RGB"), n.convert("RGB")
        assert b.size == n.size
        w,h = b.size
        refim = ImageOps.contain(r.convert("RGB"), (w,h), Image.Resampling.LANCZOS)
        canvas = Image.new("RGB", (w*3,h+36), "#0b0c0e")
        draw = ImageDraw.Draw(canvas)
        related = name not in {"artist","liked","downloads","local-files","radio","podcast-discover","podcast-subscriptions","stats-all","stats-30d"}
        labels = ["Before OmniTune", "ShadeTube Reference" + (" · related view" if related else ""), "Batch 3 OmniTune"]
        for i,label in enumerate(labels):
            draw.text((i*w+12,6), label, font=font, fill="#d1ae70")
        canvas.paste(b,(0,36))
        canvas.paste(refim,(w+(w-refim.width)//2,36+(h-refim.height)//2))
        canvas.paste(n,(w*2,36))
        canvas.save(out/before.name, format="PNG", compress_level=4)
print("Composed", len(list(out.glob("*.png"))), "triptychs")
