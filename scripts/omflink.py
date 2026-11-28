#!/usr/bin/env python3
"""omflink.py - a purpose-built OMF linker for the MS-DOS 2.0 PDF-PC port.

Links 16-bit OMF objects into a FLAT memory image loaded at a fixed
segment (like EXE2BIN does for the OEM kit's IO.SYS).

Supported:
  * PUBLIC segment combining (same name + class -> concatenated)
  * PUBDEF/EXTDEF symbol resolution across modules
  * FIXUPP fixups: LOBYTE, OFFSET(16), BASE, POINTER(32); target
    methods SEGDEF and EXTDEF; target displacements; additive (M=1)
  * LIDATA iterated data expansion

Usage: omflink.py -o OUTPUT.BIN -b 0070 OBJ1 OBJ2 OBJ3 [...]
"""
import sys, struct

def read_index(rec, p):
    b = rec[p]
    if b & 0x80:
        return ((b & 0x7F) << 8) | rec[p+1], p + 2
    return b, p + 1

ALIGNMENTS = {1: 1, 2: 2, 3: 16, 4: 256, 5: 4096}

class Module:
    def __init__(self, path):
        self.path = path
        self.names = ['']
        self.seg_map = {}     # local 1-based segdef index -> Segment
        self.extdefs = []     # external names (local index -> name, 1-based)
        self.publics = []     # (name, local seg index, offset)
        self.records = []     # (type, bytes)

class Segment:
    _next_id = 0
    def __init__(self, name, cls, align, combine):
        self.id = Segment._next_id; Segment._next_id += 1
        self.name = name
        self.cls = cls
        self.align = align
        self.combine = combine
        self.length = 0
        self.data = bytearray()
        self.frame_off = None
        self.para = None
        self.module_base = {}   # id(Module) -> base offset of its contribution

def parse_module(path):
    m = Module(path)
    data = open(path, 'rb').read()
    pos = 0
    while pos + 3 <= len(data):
        rt = data[pos]
        rl = struct.unpack_from('<H', data, pos+1)[0]
        if pos + 3 + rl > len(data):
            break
        rec = data[pos+3:pos+3+rl]
        if rt == 0x00:
            break  # zero padding after MODEND
        m.records.append((rt, rec))
        if rt == 0x96:  # LNAMES
            p = 0
            while p < len(rec):
                l = rec[p]; p += 1
                m.names.append(rec[p:p+l].decode('latin1')); p += l
        elif rt == 0x98:  # SEGDEF
            attr = rec[0]; p = 1
            if (attr >> 5) == 0:      # absolute alignment: frame+offset follow
                p += 3
            length = struct.unpack_from('<H', rec, p)[0]; p += 2
            if length == 0 and (attr & 0x02):
                length = 0x10000      # "big" segment
            sn, p = read_index(rec, p)
            cn, p = read_index(rec, p)
            name = m.names[sn] if sn < len(m.names) else '?'
            cls = m.names[cn] if cn < len(m.names) else '?'
            align = ALIGNMENTS.get(attr >> 5, 16)
            combine = (attr >> 2) & 7
            m.records_meta = getattr(m, 'records_meta', [])
            m.records_meta.append((name, cls, align, combine, length))
        elif rt == 0x8C:  # EXTDEF
            p = 0
            while p < len(rec):
                l = rec[p]; p += 1
                if l == 0:
                    break
                m.extdefs.append(rec[p:p+l].decode('latin1'))
                p += l
                p += 1  # type index
        elif rt == 0x90:  # PUBDEF
            p = 0
            grp, p = read_index(rec, p)
            seg, p = read_index(rec, p)
            if seg == 0:
                p += 2  # base frame
            while p < len(rec) - 1:
                l = rec[p]; p += 1
                pname = rec[p:p+l].decode('latin1'); p += l
                off = struct.unpack_from('<H', rec, p)[0]; p += 2
                p += 1  # type index
                if seg:
                    m.publics.append((pname, seg, off))
        pos += rl + 3
    return m

def expand_lidata(rec, p, end):
    """Expand an iterated data block; returns (bytes, next_pos)."""
    if p + 4 > end:
        return b'', end
    rep = struct.unpack_from('<H', rec, p)[0]; p += 2
    cnt = struct.unpack_from('<H', rec, p)[0]; p += 2
    if cnt == 0:
        return bytes(rec[p:end]) * rep, end
    out = bytearray()
    for _ in range(cnt):
        if p >= end:
            break
        block, p = expand_lidata(rec, p, end)
        out += block
    return bytes(out) * rep, p

def main():
    args = sys.argv[1:]
    out_path = None
    base_seg = 0x70
    objs = []
    i = 0
    while i < len(args):
        if args[i] == '-o':
            out_path = args[i+1]; i += 2
        elif args[i] == '-b':
            base_seg = int(args[i+1], 16); i += 2
        else:
            objs.append(args[i]); i += 1
    if not out_path or not objs:
        raise SystemExit(__doc__)

    modules = [parse_module(p) for p in objs]

    # ---- Pass 1: build combined segments (first appearance order) ----
    combined = []
    by_key = {}
    for m in modules:
        metas = getattr(m, 'records_meta', [])
        for idx, (name, cls, align, combine, length) in enumerate(metas, 1):
            if combine in (2, 4, 5, 6, 7):   # PUBLIC combine
                key = (name, cls)
                seg = by_key.get(key)
                if seg is None:
                    seg = Segment(name, cls, align, combine)
                    by_key[key] = seg
                    combined.append(seg)
                seg.length += length
            else:
                seg = Segment(name, cls, align, combine)
                seg.length = length
                combined.append(seg)
            m.seg_map[idx] = seg

    # Assign frames: paragraph align each segment within the flat image.
    off = 0
    for seg in combined:
        off += (-off) % 16
        seg.frame_off = off
        seg.para = (base_seg + (off >> 4)) & 0xFFFF
        seg.data = bytearray(seg.length)
        off += seg.length

    # Per-module contribution bases: PUBLIC-combined segments are
    # concatenated in the order the modules are given, each module's
    # contribution starting after the previous module's declared length.
    for m in modules:
        m.seg_local_len = {}
        for idx, (name, cls, align, combine, length) in enumerate(getattr(m, 'records_meta', []), 1):
            m.seg_local_len[m.seg_map[idx].id] = length
    for seg in combined:
        seg.next_off = 0
    for m in modules:
        for idx in sorted(m.seg_map):
            seg = m.seg_map[idx]
            if id(m) not in seg.module_base:
                seg.module_base[id(m)] = seg.next_off
                seg.next_off += m.seg_local_len.get(seg.id, 0)

    # ---- Pass 2: emit data ----
    for m in modules:
        for rt, rec in m.records:
            if rt == 0xA0:  # LEDATA
                p = 0
                seg_idx, p = read_index(rec, p)
                data_off = struct.unpack_from('<H', rec, p)[0]; p += 2
                seg = m.seg_map.get(seg_idx)
                if seg is None:
                    continue
                base = seg.module_base.get(id(m), 0)
                n = len(rec) - p - 1
                endoff = base + data_off + n
                if endoff > len(seg.data):
                    seg.data += bytearray(b'\x00' * (endoff - len(seg.data)))
                seg.data[base+data_off:base+data_off+n] = rec[p:p+n]
            elif rt == 0xA2:  # LIDATA
                p = 0
                seg_idx, p = read_index(rec, p)
                data_off = struct.unpack_from('<H', rec, p)[0]; p += 2
                seg = m.seg_map.get(seg_idx)
                if seg is None:
                    continue
                base = seg.module_base.get(id(m), 0)
                blob, _ = expand_lidata(rec, p, len(rec)-1)
                endoff = base + data_off + len(blob)
                if endoff > len(seg.data):
                    seg.data += bytearray(b'\x00' * (endoff - len(seg.data)))
                seg.data[base+data_off:base+data_off+len(blob)] = blob

    # ---- Pass 3: symbols ----
    symbols = {}
    for m in modules:
        for pname, seg_idx, off in m.publics:
            seg = m.seg_map[seg_idx]
            base = seg.module_base.get(id(m), 0)
            if pname in symbols:
                print(f"warning: duplicate public {pname!r}")
            symbols[pname] = (seg, base + off)

    def resolve_target(m, tmethod, tidx, disp):
        if tmethod in (0, 4):   # SEGDEF (with/without displacement)
            seg = m.seg_map.get(tidx)
            if seg is None:
                raise SystemExit(f"bad segdef index {tidx} in {m.path}")
            return seg, disp
        elif tmethod in (2, 6): # EXTDEF (with/without displacement)
            name = m.extdefs[tidx-1]
            if name not in symbols:
                raise SystemExit(f"unresolved external {name!r} in {m.path}")
            seg, off = symbols[name]
            return seg, off + disp
        elif tmethod in (3, 7): # absolute frame number
            return None, tidx * 16 + disp
        else:
            raise SystemExit(f"unsupported target method {tmethod}")

    # ---- Pass 4: apply fixups (FIXUPP patches the preceding data record) ----
    nfix = 0
    for m in modules:
        cur_seg = None
        cur_base = 0
        cur_off = 0
        for rt, rec in m.records:
            if rt in (0xA0, 0xA2):
                p = 0
                seg_idx, p = read_index(rec, p)
                cur_seg = m.seg_map.get(seg_idx)
                cur_base = cur_seg.module_base.get(id(m), 0) if cur_seg else 0
                cur_off = struct.unpack_from('<H', rec, p)[0]
            elif rt == 0x9C:
                p = 0
                end = len(rec) - 1  # exclude checksum
                while p < end:
                  try:
                    b0 = rec[p]
                    if not (b0 & 0x80):     # THREAD subrecord - skip
                        p += 1
                        _idx, p = read_index(rec, p)
                        continue
                    m_bit = (b0 & 0x40) != 0
                    location = (b0 >> 2) & 0x07
                    loff = ((b0 & 0x03) << 8) | rec[p+1]
                    p += 2
                    fixdat = rec[p]; p += 1
                    # Frame: bit7=thread, bits6-4 = method.
                    if fixdat & 0x80:
                        fmethod = 7; fidx = 0
                    else:
                        fmethod = (fixdat >> 4) & 0x07
                        if fmethod < 4:          # SEG/GRP/EXT/ABS read a datum
                            fidx, p = read_index(rec, p)
                        else:                    # LOC/TARG/NONE read nothing
                            fidx = 0
                    # Target: bit3=thread, bits2-0 = method.
                    if fixdat & 0x08:
                        raise SystemExit("target thread fixups unsupported")
                    tmethod = fixdat & 0x07
                    if tmethod in (3, 7):        # absolute frame number (word)
                        tidx = struct.unpack_from('<H', rec, p)[0]; p += 2
                    else:
                        tidx, p = read_index(rec, p)
                    # Displacement word present iff target method <= 3.
                    if tmethod <= 3:
                        disp = struct.unpack_from('<H', rec, p)[0]; p += 2
                    else:
                        disp = 0

                    tseg, toff = resolve_target(m, tmethod, tidx, disp)
                    tframe = tseg.para
                    # Fixup location offsets are relative to the enclosing
                    # LEDATA/LIDATA record's data offset (MASM 1.x style).
                    pos = cur_base + cur_off + loff
                    if location == 0:      # LOBYTE
                        old = cur_seg.data[pos] if m_bit else 0
                        cur_seg.data[pos] = (old + toff) & 0xFF
                    elif location == 1:    # OFFSET (16-bit)
                        old = struct.unpack_from('<H', cur_seg.data, pos)[0] if m_bit else 0
                        struct.pack_into('<H', cur_seg.data, pos, (old + toff) & 0xFFFF)
                    elif location == 2:    # BASE (segment)
                        old = struct.unpack_from('<H', cur_seg.data, pos)[0] if m_bit else 0
                        struct.pack_into('<H', cur_seg.data, pos, (old + tframe) & 0xFFFF)
                    elif location == 3:    # POINTER (offset + segment)
                        oldo = struct.unpack_from('<H', cur_seg.data, pos)[0] if m_bit else 0
                        struct.pack_into('<H', cur_seg.data, pos, (oldo + toff) & 0xFFFF)
                        olds = struct.unpack_from('<H', cur_seg.data, pos+2)[0] if m_bit else 0
                        struct.pack_into('<H', cur_seg.data, pos+2, (olds + tframe) & 0xFFFF)
                    else:
                        raise SystemExit(f"unsupported location type {location}")
                    nfix += 1
                  except IndexError:
                    raise SystemExit(f"FIXUPP parse overrun in {m.path}: "
                                     f"record {rec.hex()} at p={p} end={end}")

    # ---- Final image ----
    total = 0
    for seg in combined:
        total = max(total, seg.frame_off + len(seg.data))
    image = bytearray(b'\x00' * total)
    for seg in combined:
        image[seg.frame_off:seg.frame_off+len(seg.data)] = seg.data

    open(out_path, 'wb').write(bytes(image))
    print(f"linked {len(modules)} modules, {len(combined)} segments, "
          f"{nfix} fixups, {len(symbols)} symbols")
    print(f"wrote {out_path}: {len(image)} bytes ({len(image)/16:.2f} paragraphs) "
          f"at segment {base_seg:04X}")
    for seg in combined:
        print(f"  segment {seg.name!r} class={seg.cls!r}: para {seg.para:04X}, "
              f"{len(seg.data)} bytes")

if __name__ == '__main__':
    main()
