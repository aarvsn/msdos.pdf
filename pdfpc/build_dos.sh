#!/usr/bin/env bash
# build_dos.sh - assemble and link the MS-DOS 2.00 PDF-PC system files,
# then build the A: (system + utilities) and B: (source) disk images.
#
# This is part of the msdospdf "fork" of linuxpdf.
set -e

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(dirname "$HERE")"
MS="/home/z/my-project/msdos-src/v2.0"
JWASM="/home/z/my-project/tools/jwasm-src/build/GccUnixR/jwasm"
OMFLINK="/home/z/my-project/scripts/omflink.py"
MKDOS="/home/z/my-project/scripts/mkdos.py"
BUILD="$HERE/../build"

mkdir -p "$BUILD"

echo "==> Assembling BIOS.ASM (IO.SYS BIOS module - the PDF-PC port)"
cd "$HERE"
"$JWASM" -nologo -Zm -Fl="$BUILD/BIOS.LST" BIOS.ASM
mv -f BIOS.o "$BUILD/BIOS.OBJ" 2>/dev/null || mv -f BIOS.OBJ "$BUILD/BIOS.OBJ"

echo "==> Assembling BOOT.ASM (bootstrap sector)"
"$JWASM" -nologo -Zm -bin BOOT.ASM
mv -f BOOT.BIN "$BUILD/BOOT.BIN" 2>/dev/null || true

echo "==> Linking IO.SYS = BIOS + SYSINIT + SYSIMES"
python3 "$OMFLINK" -o "$BUILD/IO.SYS" -b 70 "$BUILD/BIOS.OBJ" \
        "$HERE/../ms-src/SYSINIT.OBJ" "$HERE/../ms-src/SYSIMES.OBJ"

echo "==> Building disk images"
python3 "$MKDOS" "$BUILD/diskA.img" "$BUILD/BOOT.BIN" \
    "IO.SYS=$BUILD/IO.SYS" \
    "MSDOS.SYS=$MS/bin/MSDOS.SYS" \
    "COMMAND.COM=$MS/bin/COMMAND.COM" \
    "CONFIG.SYS=$HERE/CONFIG.SYS" \
    "AUTOEXEC.BAT=$HERE/AUTOEXEC.BAT" \
    "EDLIN.COM=$MS/bin/EDLIN.COM" \
    "DEBUG.COM=$MS/bin/DEBUG.COM" \
    "MORE.COM=$MS/bin/MORE.COM" \
    "SORT.EXE=$MS/bin/SORT.EXE" \
    "FIND.EXE=$MS/bin/FIND.EXE" \
    "CHKDSK.COM=$MS/bin/CHKDSK.COM" \
    "DISKCOPY.COM=$MS/bin/DISKCOPY.COM" \
    "RECOVER.COM=$MS/bin/RECOVER.COM" \
    "PRINT.COM=$MS/bin/PRINT.COM" \
    "FC.EXE=$MS/bin/FC.EXE" \
    "EXE2BIN.EXE=$MS/bin/EXE2BIN.EXE" \
    "SYS.COM=$MS/bin/SYS.COM"

echo "==> done"
