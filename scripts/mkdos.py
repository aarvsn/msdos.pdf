#!/usr/bin/env python3
"""mkdos.py - build FAT12 360K disk images for the MS-DOS 2.00 PDF-PC port.

Creates a 720-sector (360K) image with:
  - boot sector (with BPB)
  - 2 FATs x 2 sectors
  - 112-entry root directory
  - files, with the first two files (IO.SYS, MSDOS.SYS) guaranteed
    contiguous and in the first directory sector (the bootstrap relies
    on this).
"""
import sys, os, struct

SECSIZE = 512
SECPCL = 2
RESSEC = 1
FATN = 2
FATSZ = 2
ROOTENT = 112
TOTSEC = 720
MEDIA = 0xFD
ROOTSEC = (ROOTENT * 32 + SECSIZE - 1) // SECSIZE   # 7
DATASEC = RESSEC + FATN * FATSZ + ROOTSEC            # 12
CLUSTERS = (TOTSEC - DATASEC) // SECPCL              # 354

def fat12_entry(fat, n):
    """Read FAT12 entry n."""
    off = n + (n >> 1)
    v = fat[off] | (fat[off+1] << 8)
    return (v >> 4) if (n & 1) else (v & 0xFFF)

def fat12_set(fat, n, val):
    off = n + (n >> 1)
    if n & 1:
        # entry occupies the high nibble of byte[off] and all of byte[off+1]
        fat[off] = (fat[off] & 0x0F) | ((val & 0x0F) << 4)
        fat[off+1] = (val >> 4) & 0xFF
    else:
        # entry occupies byte[off] and the low nibble of byte[off+1]
        fat[off] = val & 0xFF
        fat[off+1] = (fat[off+1] & 0xF0) | ((val >> 8) & 0x0F)

def dosname(filename):
    """Convert a path name to an 11 byte DOS directory name."""
    base, _, ext = filename.upper().partition('.')
    name = (base[:8].ljust(8) + ext[:3].ljust(3)).encode('ascii')
    assert len(name) == 11
    return name

DATE = (1983 - 1980) << 9 | 8 << 5 | 1   # 1983-08-01 (MS-DOS 2.0 ship date)

class Disk:
    def __init__(self, bootsector_path):
        self.fat = bytearray(FATSZ * SECSIZE)
        self.fat[0] = MEDIA
        self.fat[1] = 0xFF
        self.fat[2] = 0xFF
        self.root = bytearray(ROOTSEC * SECSIZE)
        self.data = bytearray((TOTSEC - DATASEC) * SECSIZE)
        self.next_cluster = 2
        self.entries = 0
        boot = open(bootsector_path, 'rb').read()
        assert len(boot) == SECSIZE, "boot sector must be exactly 512 bytes"
        self.boot = boot
        self.placed = []

    def add_file(self, name, data, attr=0x20, force_contig=False, order=None):
        ncl = (len(data) + SECSIZE * SECPCL - 1) // (SECSIZE * SECPCL)
        ncl = max(ncl, 1)
        if self.next_cluster + ncl - 1 > CLUSTERS + 1:
            raise SystemExit(f"disk full adding {name}")
        first = self.next_cluster
        clusters = list(range(first, first + ncl)) if force_contig else \
                   list(range(first, first + ncl))
        # chain the FAT
        for i, c in enumerate(clusters):
            nxt = clusters[i+1] if i+1 < len(clusters) else 0xFFF
            fat12_set(self.fat, c, nxt)
        self.next_cluster += ncl
        # write the data (indexed relative to the data region)
        off = 0
        for c in clusters:
            dsec = (c - 2) * SECPCL
            chunk = data[off:off + SECSIZE * SECPCL]
            self.data[dsec*SECSIZE : dsec*SECSIZE + len(chunk)] = chunk
            off += SECSIZE * SECPCL
        # directory entry
        if self.entries >= ROOTENT:
            raise SystemExit("root directory full")
        e = self.entries * 32
        self.root[e:e+11] = dosname(name)
        self.root[e+11] = attr
        struct.pack_into('<H', self.root, e+22, DATE)      # date
        struct.pack_into('<H', self.root, e+24, DATE & 0x1F)  # time (00:00)
        struct.pack_into('<H', self.root, e+26, first)     # first cluster
        struct.pack_into('<I', self.root, e+28, len(data)) # size
        self.entries += 1
        self.placed.append((name, len(data), first, ncl))

    def build(self):
        img = bytearray(TOTSEC * SECSIZE)
        img[0:SECSIZE] = self.boot
        for i in range(FATN):
            off = (RESSEC + i * FATSZ) * SECSIZE
            img[off:off+len(self.fat)] = self.fat
        off = (RESSEC + FATN * FATSZ) * SECSIZE
        img[off:off+len(self.root)] = self.root
        off = DATASEC * SECSIZE
        img[off:off+len(self.data)] = self.data
        return bytes(img)

def main():
    if len(sys.argv) < 3:
        raise SystemExit("usage: mkdos.py OUTPUT.IMG BOOT.BIN [--contig-first] "
                         "NAME=PATH [NAME=PATH ...]")
    out, boot = sys.argv[1], sys.argv[2]
    files = []
    for a in sys.argv[3:]:
        name, _, path = a.partition('=')
        files.append((name, path))
    d = Disk(boot)
    for i, (name, path) in enumerate(files):
        data = open(path, 'rb').read()
        # first two files (IO.SYS, MSDOS.SYS) are the bootstrap files:
        # they must be contiguous and in the first directory sector.
        contig = i < 2
        attr = 0x27 if i < 2 else 0x20       # hidden+system+readonly for the boot files
        d.add_file(name, data, attr=attr, force_contig=contig)
    open(out, 'wb').write(d.build())
    print(f"{out}: {TOTSEC * SECSIZE} bytes, {d.entries} files")
    for name, size, first, ncl in d.placed:
        print(f"  {name:12s} {size:6d} bytes  cluster {first}..{first+ncl-1}")

if __name__ == '__main__':
    main()
