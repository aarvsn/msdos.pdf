#!/usr/bin/env python3
"""Build the B: source-code disk for the MS-DOS 2.00 PDF-PC port.

Selects the core system sources (and the PDF-PC port files themselves),
converts line endings to CRLF, and packs as many as fit onto a 360K
FAT12 diskette.
"""
import os, sys, subprocess

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = "/home/z/my-project"
MS = os.path.join(ROOT, 'msdos-src', 'v2.0', 'source')
BUILD = os.path.join(ROOT, 'msdospdf', 'build')
MKDOS = os.path.join(ROOT, 'scripts', 'mkdos.py')

# Priority-ordered list: the port itself, then the system skeleton, the
# SYSINIT module, the kernel core and the command shell.
PRIORITY = [
    'README.TXT',
    'BIOS.ASM', 'BOOT.ASM',           # the PDF-PC port (ours)
    'SKELIO.ASM',                     # Microsoft's skeletal BIOS (port base)
    'SYSINIT.ASM', 'SYSIMES.ASM',     # system initialization
    'COMMAND.ASM', 'TDATA.ASM', 'COMEQU.ASM',
    'MSHEAD.ASM', 'MSINIT.ASM', 'MSDOS.ASM', 'MSDATA.ASM', 'MSCODE.ASM',
    'DOSSEG.ASM', 'DOSMAC.ASM', 'DOSSYM.ASM', 'DEVSYM.ASM',
    'DISK.ASM', 'FAT.ASM', 'BUF.ASM', 'ALLOC.ASM', 'DEV.ASM',
    'DIR.ASM', 'EXEC.ASM', 'FCB.ASM', 'SYSCALL.ASM', 'STDIO.ASM',
    'CTRLC.ASM', 'PROC.ASM', 'STRIN.ASM', 'MISC.ASM', 'GETSET.ASM',
    'TIME.ASM', 'ROM.ASM', 'XENIX.ASM', 'XENIX2.ASM', 'INIT.ASM', 'UINIT.ASM',
    'COMSEG.ASM', 'COMSW.ASM',
    'EDLIN.ASM', 'DEBUG.ASM',
]

def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(BUILD, 'diskB.img')
    boot = os.path.join(BUILD, 'BOOT.BIN')
    tmp = os.path.join(BUILD, 'bsrc')
    os.makedirs(tmp, exist_ok=True)

    readme = f"""MS-DOS 2.00 source code disk (drive B:)

This diskette carries the source code of the system that is
running right now, taken from the microsoft/MS-DOS repository
(v2.0 release, MIT license), plus the port files for the
PDF-PC virtual machine:

  BIOS.ASM   IO.SYS BIOS module ported from SKELIO.ASM
  BOOT.ASM   bootstrap sector (FAT12 loader)
  SKELIO.ASM Microsoft's skeletal BIOS for the Altos ACS-86C,
             the starting point for this port
  SYSINIT.ASM, SYSIMES.ASM  system initialization modules
  MS*.ASM, DOS*.ASM         the MSDOS.SYS kernel sources
  COMMAND.ASM, T*.ASM       the COMMAND.COM shell sources

Use TYPE <filename> to read a file, e.g:
  TYPE B:SKELIO.ASM
  TYPE B:BIOS.ASM

The port lives at github.com/.../msdospdf - see the README
in the distribution for details.
"""
    with open(os.path.join(tmp, 'README.TXT'), 'wb') as f:
        f.write(readme.replace('\n', '\r\n').encode('ascii'))

    import importlib.util
    spec = importlib.util.spec_from_file_location('mkdos', MKDOS)
    mkdos = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mkdos)

    disk = mkdos.Disk(boot)
    disk.add_file('IO.SYS', open(os.path.join(BUILD, 'IO.SYS'), 'rb').read(), attr=0x27)
    disk.add_file('MSDOS.SYS', open(os.path.join(ROOT, 'msdos-src/v2.0/bin/MSDOS.SYS'), 'rb').read(), attr=0x27)

    chosen = []
    for name in PRIORITY:
        if name == 'README.TXT':
            srcf = os.path.join(tmp, 'README.TXT')
        elif name in ('BIOS.ASM', 'BOOT.ASM'):
            srcf = os.path.join(ROOT, 'msdospdf', 'pdfpc', name)
        else:
            srcf = os.path.join(MS, name)
        if not os.path.exists(srcf):
            continue
        raw = open(srcf, 'rb').read()
        data = raw.replace(b'\r\n', b'\n').replace(b'\n', b'\r\n')
        try:
            disk.add_file(name, data)
        except SystemExit:
            print(f"disk full - stopping at {name}")
            break
        chosen.append(name)

    open(out, 'wb').write(disk.build())
    print(f"wrote {out}")
    print(f"{len(chosen)} source files on B:")

if __name__ == '__main__':
    main()
