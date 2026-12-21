"""Check WCAG contrast using the locked dark tokens and the banner scrim over white artwork."""
from pathlib import Path
import re
import sys

root = Path(__file__).resolve().parents[2]
header = (root / "native/src/ui/ArtistBannerScrim.h").read_text(encoding="utf-8")

def constant(name):
    match = re.search(r"\b" + name + r" = (0x[0-9A-Fa-f]+|[0-9.]+)f?;", header)
    if not match:
        raise ValueError("Missing token " + name)
    value = match.group(1)
    return int(value, 16) if value.startswith("0x") else float(value)

def rgb(value):
    return tuple(((value >> shift) & 255) / 255 for shift in (16, 8, 0))

def luminance(color):
    def linear(c):
        return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4
    return sum(w * linear(c) for w, c in zip((0.2126, 0.7152, 0.0722), color))

def contrast(a, b):
    lo, hi = sorted((luminance(a), luminance(b)))
    return (hi + 0.05) / (lo + 0.05)

def main():
    alpha = constant("textAlpha")
    base = rgb(constant("baseRgb"))
    # White is the brightest possible sRGB artwork. Text begins at the second stop.
    backdrop = tuple(alpha * c + (1 - alpha) for c in base)
    pairs = [
        ("Artist banner primary, white artwork", rgb(constant("textRgb")), backdrop, 7),
        ("Artist banner secondary, white artwork", rgb(constant("secondaryRgb")), backdrop, 4.5),
        ("Primary on base", rgb(0xF3EDE4), rgb(0x0F0D0B), 7),
        ("Secondary on base", rgb(0xA69E93), rgb(0x0F0D0B), 4.5),
        ("On accent", rgb(0x0F0D0B), rgb(0xDDFF47), 4.5),
        ("Overlay primary", rgb(0xF3EDE4), rgb(0x161311), 7),
        ("Overlay secondary", rgb(0xA69E93), rgb(0x161311), 4.5),
        ("Modal primary", rgb(0xF3EDE4), rgb(0x211D19), 7),
        ("Light primary on base", rgb(0x14110E), rgb(0xF4EFE6), 7),
        ("Light secondary on base", rgb(0x5E574F), rgb(0xF4EFE6), 4.5),
        ("Light on accent", rgb(0x0F0D0B), rgb(0xAED600), 4.5),
    ]
    ok = True
    for name, fg, bg, minimum in pairs:
        ratio = contrast(fg, bg)
        print(f"{name}: {ratio:.2f}:1 (minimum {minimum:g}:1)")
        ok &= ratio >= minimum
    return 0 if ok else 1

if __name__ == "__main__":
    sys.exit(main())
