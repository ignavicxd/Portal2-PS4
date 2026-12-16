# Builds buttons_32.vtf for the PS4 port: Portal 2's own PS3 glyph sheet
# (buttons_ps3_32.vtf, same .vbf layout as the Xbox sheet) with the PS3
# START/SELECT glyphs redrawn as DualShock 4 OPTIONS / touchpad.
import struct, sys
import numpy as np
from PIL import Image, ImageDraw

src, dst, preview = sys.argv[1], sys.argv[2], sys.argv[3]
d = bytearray(open(src, 'rb').read())
w, h = struct.unpack('<HH', d[16:20])
fmt = struct.unpack('<i', d[52:56])[0]; mips = d[56]
assert fmt == 12 and (w, h) == (256, 256), (fmt, w, h)   # BGRA8888
nres = struct.unpack('<I', d[68:72])[0]
off = next(struct.unpack('<I', d[84+i*8:88+i*8])[0] for i in range(nres) if d[80+i*8:83+i*8] == b'0\0\0')
levels = []                                   # (offset, size) largest first
pos = off
for m in range(mips-1, -1, -1):
    s = max(1, w >> m); levels.append((pos, s)); pos += s*s*4
levels.reverse()
assert pos == len(d), (pos, len(d))
o, s = levels[0]
top = np.frombuffer(bytes(d[o:o+s*s*4]), np.uint8).reshape(s, s, 4)[:, :, [2, 1, 0, 3]].copy()  # RGBA

S = 8  # supersampling
def cell(draw_fn):
    im = Image.new('RGBA', (32*S, 32*S), (0, 0, 0, 0))
    draw_fn(ImageDraw.Draw(im))
    return im
def options(dr):      # white rounded pill, black outline, three bars
    dr.rounded_rectangle((5*S, 7*S, 27*S, 25*S), radius=7*S, fill=(0, 0, 0, 255))
    dr.rounded_rectangle((6.5*S, 8.5*S, 25.5*S, 23.5*S), radius=6*S, fill=(255, 255, 255, 255))
    for y in (11.5, 15.0, 18.5):
        dr.rounded_rectangle((10*S, (y-1.0)*S, 22*S, (y+1.0)*S), radius=1*S, fill=(0, 0, 0, 255))
def touchpad(dr):     # DS4 touchpad: wide panel, slightly narrower at the bottom
    dr.polygon([(1*S, 7*S), (31*S, 7*S), (29*S, 25*S), (3*S, 25*S)], fill=(0, 0, 0, 255))
    dr.polygon([(2.8*S, 8.5*S), (29.2*S, 8.5*S), (27.6*S, 23.5*S), (4.4*S, 23.5*S)], fill=(255, 255, 255, 255))
    dr.line([(6*S, 12*S), (26*S, 12*S)], fill=(0, 0, 0, 255), width=int(1.2*S))

glyphs = {'4': ((224, 32), touchpad), '5': ((0, 64), options)}   # BACK, START (from buttons_32.vbf)
def down(im, size):   # premultiplied box downsample
    a = np.asarray(im, np.float32) / 255.0
    pm = a[:, :, :3] * a[:, :, 3:4]
    k = im.size[0] // size
    pm = pm.reshape(size, k, size, k, 3).mean((1, 3)); al = a[:, :, 3].reshape(size, k, size, k).mean((1, 3))
    rgb = np.where(al[..., None] > 0, pm / np.maximum(al[..., None], 1e-6), 0)
    return np.dstack([rgb, al]).clip(0, 1) * 255 + 0.5
for ch, ((x, y), fn) in glyphs.items():
    big = cell(fn)
    for m, (o, s) in enumerate(levels):
        cs = 32 >> m
        if cs < 1: break
        px = down(big, cs).astype(np.uint8)
        lvl = np.frombuffer(bytes(d[o:o+s*s*4]), np.uint8).reshape(s, s, 4).copy()
        lvl[y>>m:(y>>m)+cs, x>>m:(x>>m)+cs] = px[:, :, [2, 1, 0, 3]]   # back to BGRA
        d[o:o+s*s*4] = lvl.tobytes()
open(dst, 'wb').write(d)
o, s = levels[0]
img = Image.fromarray(np.frombuffer(bytes(d[o:o+s*s*4]), np.uint8).reshape(s, s, 4)[:, :, [2, 1, 0, 3]].copy(), 'RGBA')
bg = Image.new('RGBA', img.size, (90, 90, 90, 255)); bg.alpha_composite(img)
bg.resize((512, 512), Image.NEAREST).convert('RGB').save(preview)
print('ok', dst)
