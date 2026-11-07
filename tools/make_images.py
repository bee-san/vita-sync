#!/usr/bin/env python3
"""Draws the LiveArea images (8-bit palette PNGs, as the Vita wants). Run from the project root."""
from PIL import Image, ImageDraw, ImageFont

BG = (20, 28, 44)
BUCKET = (226, 232, 240)
ACCENT = (232, 84, 84)
FG = (240, 240, 240)


def font(size):
    for name in ("DejaVuSans-Bold.ttf", "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf",
                 "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"):
        try:
            return ImageFont.truetype(name, size)
        except OSError:
            pass
    return ImageFont.load_default()


def save(img, path):
    img.convert("RGB").quantize(colors=128).save(path, optimize=True)


def bucket(d, cx, cy, s):
    """A storage bucket with an upload arrow, centred on (cx, cy), about 2s wide."""
    top, bottom = cy - 0.45 * s, cy + 0.75 * s
    d.polygon([(cx - 0.9 * s, top), (cx + 0.9 * s, top), (cx + 0.7 * s, bottom), (cx - 0.7 * s, bottom)], fill=BUCKET)
    d.ellipse([cx - 0.9 * s, top - 0.18 * s, cx + 0.9 * s, top + 0.18 * s], fill=(180, 190, 205))
    d.ellipse([cx - 0.7 * s, bottom - 0.14 * s, cx + 0.7 * s, bottom + 0.14 * s], fill=BUCKET)
    d.polygon([(cx, cy - 0.95 * s), (cx - 0.38 * s, cy - 0.35 * s), (cx + 0.38 * s, cy - 0.35 * s)], fill=ACCENT)
    d.rectangle([cx - 0.14 * s, cy - 0.4 * s, cx + 0.14 * s, cy + 0.45 * s], fill=ACCENT)


icon = Image.new("RGB", (128, 128), BG)
d = ImageDraw.Draw(icon)
bucket(d, 64, 56, 40)
d.text((64, 114), "Sync", font=font(18), fill=FG, anchor="mm")
save(icon, "sce_sys/icon0.png")

bg = Image.new("RGB", (840, 500), BG)
d = ImageDraw.Draw(bg)
bucket(d, 420, 190, 110)
d.text((420, 400), "Rubi history -> S3 / Backblaze B2", font=font(32), fill=FG, anchor="mm")
save(bg, "sce_sys/livearea/contents/bg.png")

st = Image.new("RGB", (280, 158), BG)
d = ImageDraw.Draw(st)
d.text((140, 79), "Sync", font=font(44), fill=FG, anchor="mm")
save(st, "sce_sys/livearea/contents/startup.png")
