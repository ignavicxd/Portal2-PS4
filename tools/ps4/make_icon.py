#!/usr/bin/env python3
"""PS4 fork: draws the package's icon (sce_sys/icon0.png, 512x512) with Pillow.

The artwork is the user's red ring (tools/ps4/icon/portal_ring.jpg, red on
white): its white background is keyed out and the ring is laid on a black
radial gradient with a soft red glow behind it. Without that file, the old
geometric "RECOMP" icon is drawn instead.

    python3 tools/ps4/make_icon.py OUT.png
"""
import os
import sys

from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont

SIZE = 512
RING = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'icon', 'portal_ring.jpg')


def font(size):
    for path in ('/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf',
                 '/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf'):
        try:
            return ImageFont.truetype(path, size)
        except OSError:
            continue
    return ImageFont.load_default()


def gradient_background():
    """Black radial gradient: charcoal in the middle, pure black in the corners."""
    small = 128   # drawn small, then scaled up (smooth, fast)
    image = Image.new('RGB', (small, small))
    pixels = image.load()
    centre = (small - 1) / 2
    for y in range(small):
        for x in range(small):
            d = (((x - centre) ** 2 + (y - centre * 0.92) ** 2) ** 0.5) / (centre * 1.42)
            t = max(0.0, 1.0 - d)
            t = t * t * (3 - 2 * t)   # smoothstep
            shade = int(4 + 46 * t)
            pixels[x, y] = (shade, shade, int(shade * 1.06))
    return image.resize((SIZE, SIZE), Image.BICUBIC)


def ring_layer():
    """The ring as an RGBA image: alpha from how far each pixel is from white."""
    source = Image.open(RING).convert('RGB')
    # Fit the ring inside the icon with a margin, keeping its proportions.
    side = int(SIZE * 0.80)
    source.thumbnail((side, side), Image.LANCZOS)
    green = source.split()[1]
    # Red ring ~(196, 28, 30) on white: green drops from 255 to ~30 inside the ring.
    alpha = green.point(lambda v: max(0, min(255, int((255 - v) * 255 / 225))))
    piece = Image.new('RGB', source.size, (206, 30, 34))
    piece.putalpha(alpha)
    layer = Image.new('RGBA', (SIZE, SIZE), (0, 0, 0, 0))
    layer.paste(piece, ((SIZE - source.width) // 2, (SIZE - source.height) // 2), piece)
    return layer


def ring_icon(out):
    image = gradient_background().convert('RGBA')
    ring = ring_layer()
    ring_alpha = ring.split()[3]
    # Glow: the ring's alpha blurred wide, tinted red, at low opacity.
    glow = Image.new('RGBA', (SIZE, SIZE), (220, 24, 30, 0))
    glow.putalpha(ring_alpha.filter(ImageFilter.GaussianBlur(28)).point(lambda v: int(v * 0.55)))
    image = Image.alpha_composite(image, glow)
    # A tighter, brighter halo hugging the ring.
    halo = Image.new('RGBA', (SIZE, SIZE), (255, 60, 60, 0))
    halo.putalpha(ring_alpha.filter(ImageFilter.GaussianBlur(7)).point(lambda v: int(v * 0.45)))
    image = Image.alpha_composite(image, halo)
    image = Image.alpha_composite(image, ring)
    # Light from above: the ring's upper part slightly lighter.
    shine = Image.new('RGBA', (SIZE, SIZE), (255, 120, 120, 0))
    mask = Image.linear_gradient('L').resize((SIZE, SIZE)).point(lambda v: int(max(0, 180 - v) * 0.35))
    shine.putalpha(ImageChops.multiply(mask, ring_alpha))
    image = Image.alpha_composite(image, shine)
    image.convert('RGB').save(out)


def geometric_icon(out):
    image = Image.new('RGB', (SIZE, SIZE))
    draw = ImageDraw.Draw(image)
    for y in range(SIZE):   # vertical slate gradient
        shade = int(28 + 26 * y / SIZE)
        draw.line([(0, y), (SIZE, y)], fill=(shade, shade + 6, shade + 14))
    # Stepped chevrons: a neutral "recompiled" motif.
    for i, colour in enumerate([(94, 210, 196), (236, 240, 245), (94, 210, 196)]):
        x = 120 + i * 70
        draw.line([(x, 150), (x + 70, 230), (x, 310)], fill=colour, width=22, joint='curve')
    draw.rounded_rectangle([24, 24, SIZE - 24, SIZE - 24], radius=48, outline=(236, 240, 245), width=6)
    label = font(54)
    text = 'RECOMP'
    width = draw.textlength(text, font=label)
    draw.text(((SIZE - width) / 2, 360), text, font=label, fill=(236, 240, 245))
    small = font(30)
    text = 'PS4 homebrew'
    width = draw.textlength(text, font=small)
    draw.text(((SIZE - width) / 2, 430), text, font=small, fill=(94, 210, 196))
    image.save(out)


def main(out):
    if os.path.exists(RING):
        ring_icon(out)
    else:
        geometric_icon(out)


if __name__ == '__main__':
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    main(sys.argv[1])
