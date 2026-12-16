# Writes a single-file VPK v1 (pak01_dir.vpk, data embedded, archive 0x7fff).
# usage: make_vpk.py out.vpk ROOT  (packs every file under ROOT, paths lowercased)
import os, struct, sys, zlib
out, root = sys.argv[1], sys.argv[2]
files = {}
for dp, _, fn in os.walk(root):
    for f in fn:
        full = os.path.join(dp, f); rel = os.path.relpath(full, root).replace(os.sep, '/').lower()
        d, name = os.path.split(rel); base, ext = os.path.splitext(name)
        files.setdefault(ext[1:], {}).setdefault(d or ' ', []).append((base, full))
tree, data = bytearray(), bytearray()
for ext in sorted(files):
    tree += ext.encode() + b'\0'
    for d in sorted(files[ext]):
        tree += d.encode() + b'\0'
        for base, full in sorted(files[ext][d]):
            blob = open(full, 'rb').read()
            tree += base.encode() + b'\0'
            tree += struct.pack('<IHHIIH', zlib.crc32(blob) & 0xffffffff, 0, 0x7fff, len(data), len(blob), 0xffff)
            data += blob
        tree += b'\0'
    tree += b'\0'
tree += b'\0'
with open(out, 'wb') as o:
    o.write(struct.pack('<III', 0x55aa1234, 1, len(tree))); o.write(tree); o.write(data)
print(out, len(tree), len(data))
