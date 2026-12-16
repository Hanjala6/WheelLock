"""Generate res/wheellock.ico (multi-size app icon). Run: python3 tools/make_icon.py"""
import os
from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "res", "wheellock.ico")


def draw(size: int) -> Image.Image:
    s = size * 4  # supersample then shrink for smooth edges
    im = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    d.ellipse((0, 0, s - 1, s - 1), fill=(21, 128, 61, 255))
    u = s / 16.0
    pts = [(6, 3), (10, 3), (10, 8), (13, 8), (8, 13), (3, 8), (6, 8)]
    d.polygon([(x * u, y * u) for x, y in pts], fill=(255, 255, 255, 255))
    return im.resize((size, size), Image.LANCZOS)


if __name__ == "__main__":
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    sizes = [16, 24, 32, 48, 64, 128, 256]
    big = draw(256)
    big.save(OUT, sizes=[(n, n) for n in sizes])
    print("wrote", os.path.normpath(OUT))
