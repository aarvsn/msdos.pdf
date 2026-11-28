#!/usr/bin/env python3
"""fatls.py - list/extract files from a FAT12 disk image (360K, DOS 2.x layout).

Usage:
  fatls.py IMAGE            - list root directory
  fatls.py IMAGE EXTRACT_DIR [NAME ...]   - extract all (or named) files
"""
import sys, os, struct

SECSIZE = 512

def read_img(path):
    return bytearray(open(path, 'rb').read())

def parse_bpb(img):
    # DOS 2.x BPB at offset 11 (BPB) if bytes/sector valid, else fixed 360K layout
    bps, = struct.unpack_from('<H', img, 11)
    if bps not in (512,):
        # no BPB - fixed 360K geometry
        return dict(secsz=512, secpcl=2, ressec=1, fatn=2, fatsz=2, rootent=112)
    secpcl = img[13]
    ressec, = struct.unpack_from('<H', img, 14)
    fatn = img[16]
    rootent, = struct.unpack_from('<H', img, 17)
    fatsz, = struct.unpack_from('<H', img, 22)
    return dict(secsz=bps, secpcl=secpcl, ressec=ressec, fatn=fatn,
                fatsz=fatsz, rootent=rootent)

def fat_entry(fat, n):
    off = n + (n >> 1)
    v = fat[off] | (fat[off+1] << 8)
    return (v >> 4) if (n & 1) else (v & 0xFFF)

def main():
    img = read_img(sys.argv[1])
    g = parse_bpb(img)
    fatoff = g['ressec'] * g['secsz']
    fat = img[fatoff:fatoff + g['fatsz'] * g['secsz']]
    roff = (g['ressec'] + g['fatn'] * g['fatsz']) * g['secsz']
    rsec = (g['rootent'] * 32 + g['secsz'] - 1) // g['secsz']
    doff = (g['ressec'] + g['fatn'] * g['fatsz'] + rsec) * g['secsz']
    secpcl = g['secpcl']

    names = sys.argv[3:]
    outdir = sys.argv[2] if len(sys.argv) > 2 else None
    entries = []
    for e in range(g['rootent']):
        b = img[roff + e*32: roff + e*32 + 32]
        if b[0] == 0:
            break
        if b[0] in (0xE5, 0x2E):
            continue
        name = b[0:8].decode('ascii', 'replace').rstrip()
        ext = b[8:11].decode('ascii', 'replace').rstrip()
        fn = (name + ('.' + ext if ext else '')).rstrip('.')
        attr = b[11]
        size, = struct.unpack_from('<I', b, 28)
        first, = struct.unpack_from('<H', b, 26)
        entries.append((fn, attr, size, first, b))

    if not outdir:
        print(f"{'name':14s} {'attr':>4s} {'size':>8s}  cluster")
        for fn, attr, size, first, b in entries:
            print(f"{fn:14s} 0x{attr:02X} {size:8d}  {first}")
        return

    os.makedirs(outdir, exist_ok=True)
    for fn, attr, size, first, b in entries:
        if names and fn.upper() not in [n.upper() for n in names]:
            continue
        data = bytearray()
        c = first
        seen = set()
        while 2 <= c < 0xFF0 and c not in seen:
            seen.add(c)
            dsec = (c - 2) * secpcl
            data += img[doff + dsec*g['secsz']: doff + (dsec+secpcl)*g['secsz']]
            c = fat_entry(fat, c)
        data = data[:size]
        out = os.path.join(outdir, fn)
        open(out, 'wb').write(data)
        print(f"extracted {fn}: {len(data)} bytes (root size {size})")

if __name__ == '__main__':
    main()
