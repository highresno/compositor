#!/usr/bin/env python3
"""Builds the app icon for Windows and Linux from the original Mac app's artwork (MIT, robbietilton/Compositor).

    python3 packaging/icons/make_icons.py

The Mac icon (original-mac-1024.png) sits in macOS's squircle with a wide transparent margin and a drop shadow, which
looks small and blurry beside other Windows icons. This keeps the artwork (the gradient page peeling back onto the
transparency checkerboard) and reframes it: the margin and shadow go, the tile fills almost the whole canvas with
gently rounded corners, and the smallest sizes (24 px and under) zoom in on the peel so it still reads at 16 px.

Writes packaging/windows/app.ico (16-256 px) and resources/brand/app-icon-{32,64,128,256,512}.png. Needs Pillow.
"""
import os
from PIL import Image, ImageDraw, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
SOURCE = os.path.join(HERE, 'original-mac-1024.png')

# The opaque tile in the 1024 px original (its alpha above 200), inset a little so no shadow-tinted edge is kept.
TILE = (100, 100, 924, 924)
INSET = 6
# Tile size within the canvas and corner radius, as fractions of the canvas: Windows 11 app icons nearly fill their
# square and round their corners less than macOS does.
FILL = 0.94
RADIUS = 0.19
# At and below this size the whole tile turns to mush, so the crop moves in towards the peel (bottom right).
SMALL = 24
SMALL_ZOOM = 0.78


def artwork():
    image = Image.open(SOURCE).convert('RGBA')
    left, top, right, bottom = TILE
    return image.crop((left + INSET, top + INSET, right - INSET, bottom - INSET)).convert('RGB')


def tile(art, size):
    if size <= SMALL:
        # Keep the bottom-right peel and the gradient above it; drop the top-left corner, which is plain dark blue.
        w, h = art.size
        side = int(w * SMALL_ZOOM)
        art = art.crop((w - side, h - side, w, h))
    inner = max(1, round(size * FILL)) if size > 24 else size
    scale = 4
    big = art.resize((inner * scale, inner * scale), Image.LANCZOS)
    mask = Image.new('L', big.size, 0)
    ImageDraw.Draw(mask).rounded_rectangle((0, 0, big.size[0] - 1, big.size[1] - 1),
                                           radius=round(big.size[0] * RADIUS), fill=255)
    big = big.convert('RGBA')
    big.putalpha(mask)
    small = big.resize((inner, inner), Image.LANCZOS)
    if size <= 48:
        small = small.filter(ImageFilter.UnsharpMask(radius=0.6, percent=60, threshold=1))
    canvas = Image.new('RGBA', (size, size), (0, 0, 0, 0))
    offset = (size - inner) // 2
    canvas.alpha_composite(small, (offset, offset))
    return canvas


def main():
    art = artwork()
    ico_sizes = [16, 20, 24, 32, 40, 48, 64, 96, 128, 256]
    frames = [tile(art, s) for s in ico_sizes]
    ico = os.path.join(ROOT, 'packaging', 'windows', 'app.ico')
    frames[-1].save(ico, format='ICO', sizes=[(s, s) for s in ico_sizes], append_images=frames[:-1])
    for s in (32, 64, 128, 256, 512):
        tile(art, s).save(os.path.join(ROOT, 'resources', 'brand', 'app-icon-%d.png' % s), optimize=True)
    print('wrote', ico)


if __name__ == '__main__':
    main()
