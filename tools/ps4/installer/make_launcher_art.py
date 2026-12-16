#!/usr/bin/env python3
"""Draws the installer window's left panel (launcher_art.png) and icons (launcher_icon.png, launcher.ico: the
PS4 home-screen icon of tools/ps4/make_icon.py, smaller) from the package icon's red ring
(tools/ps4/icon/portal_ring.jpg): the ring with a red glow on black, fading into the window colour on the right,
the same look as the icon on the PS4 home screen (tools/ps4/make_icon.py). Needs Pillow.

    python3 make_launcher_art.py [OUT.png]
"""
import os
import subprocess
import sys
import tempfile

from PIL import Image, ImageChops, ImageDraw, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
RING = os.path.join(HERE, '..', 'icon', 'portal_ring.jpg')
WIDTH, HEIGHT = 400, 700
BACKGROUND = (14, 14, 15)     # launcher.py BG
RED = (227, 38, 47)


def ring_layer(height):
    """The ring alone: red, transparent elsewhere (its white background keyed out)."""
    source = Image.open(RING).convert('L')
    scale = height / source.height
    source = source.resize((round(source.width * scale), height), Image.LANCZOS)
    alpha = ImageChops.invert(source).point(lambda v: min(255, v * 2))
    layer = Image.new('RGBA', source.size, RED + (0,))
    layer.putalpha(alpha)
    return layer


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, 'launcher_art.png')
    art = Image.new('RGB', (WIDTH, HEIGHT), BACKGROUND)
    # Soft light behind the ring, darker towards the edges.
    light = Image.new('L', (WIDTH, HEIGHT), 0)
    ImageDraw.Draw(light).ellipse((-40, 90, WIDTH + 10, HEIGHT - 70), fill=255)
    light = light.filter(ImageFilter.GaussianBlur(90))
    art = Image.composite(Image.new('RGB', art.size, (40, 40, 44)), art, light)

    ring = ring_layer(370)
    x, y = 190 - ring.width // 2, (HEIGHT - ring.height) // 2 - 10
    for radius, strength in ((34, 0.9), (14, 0.8)):          # glow: wide, then tight
        glow = Image.new('RGBA', art.size, RED + (0,))
        glow.paste(ring, (x, y), ring)
        alpha = glow.getchannel('A').filter(ImageFilter.GaussianBlur(radius)).point(lambda v: int(v * strength))
        glow.putalpha(alpha)
        art.paste(glow, (0, 0), glow)
    art.paste(ring, (x, y), ring)

    # Fade into the flat window colour on the right, where the steps are.
    fade = Image.linear_gradient('L').rotate(-90).resize((120, HEIGHT))   # 255 left -> 0 right
    edge = art.crop((WIDTH - 120, 0, WIDTH, HEIGHT))
    art.paste(Image.composite(edge, Image.new('RGB', edge.size, BACKGROUND), fade), (WIDTH - 120, 0))
    art.save(out, optimize=True)
    print(out)

    with tempfile.TemporaryDirectory() as tmp:
        icon_path = os.path.join(tmp, 'icon0.png')
        subprocess.run([sys.executable, os.path.join(HERE, '..', 'make_icon.py'), icon_path], check=True)
        icon = Image.open(icon_path).convert('RGBA')
        icon.resize((128, 128), Image.LANCZOS).save(os.path.join(os.path.dirname(out), 'launcher_icon.png'))
        icon.save(os.path.join(os.path.dirname(out), 'launcher.ico'), sizes=[(16, 16), (32, 32), (48, 48), (256, 256)])


if __name__ == '__main__':
    main()
