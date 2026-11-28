#!/usr/bin/env bash
# build_pdf.sh - build msdos.pdf: MS-DOS 2.00 running inside a PDF file.
# Fork of linuxpdf's build.sh, adapted for the msdospdf project.
#
# Prerequisites (checked/fetched automatically):
#   - emsdk 1.39.20 (fastcomp) for the asm.js build
#   - jwasm (assembled from source in ../tools/jwasm-src)
#   - pako.min.js for inflating the embedded floppies
#   - python3 + pdfrw for the PDF writer
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(dirname "$HERE")"
PROJ="$(dirname "$ROOT")"
OUT="$ROOT/build/out"
mkdir -p "$OUT" "$ROOT/build/js" "$ROOT/build/files"

# --- 0. fetch prerequisites -------------------------------------------------
# MS-DOS v2.0 sources+binaries (microsoft/MS-DOS, MIT license)
if [ ! -d "$PROJ/msdos-src/v2.0" ]; then
    git clone --depth 1 --filter=blob:none --sparse \
        https://github.com/microsoft/MS-DOS.git "$PROJ/msdos-src"
    (cd "$PROJ/msdos-src" && git sparse-checkout set v2.0)
fi
# JWasm assembler (built from source)
if [ ! -x "$PROJ/tools/jwasm-src/build/GccUnixR/jwasm" ]; then
    git clone --depth 1 https://github.com/Baron-von-Riedesel/JWasm.git \
        "$PROJ/tools/jwasm-src"
    (cd "$PROJ/tools/jwasm-src" && make -j"$(nproc)" -f GccUnix.mak)
fi
# python deps for gen_pdf.py
python3 -c "import pdfrw" 2>/dev/null || pip install pdfrw

# --- 1. assemble + link the DOS system files -------------------------------
bash "$HERE/build_dos.sh"

# --- 2. build the A: (system) and B: (source) floppies ----------------------
python3 "$PROJ/scripts/mkdos.py" "$ROOT/build/diskA.img" "$ROOT/build/BOOT.BIN" \
    "IO.SYS=$ROOT/build/IO.SYS" \
    "MSDOS.SYS=$PROJ/msdos-src/v2.0/bin/MSDOS.SYS" \
    "COMMAND.COM=$PROJ/msdos-src/v2.0/bin/COMMAND.COM" \
    "CONFIG.SYS=$HERE/CONFIG.SYS" \
    "AUTOEXEC.BAT=$HERE/AUTOEXEC.BAT" \
    "EDLIN.COM=$PROJ/msdos-src/v2.0/bin/EDLIN.COM" \
    "DEBUG.COM=$PROJ/msdos-src/v2.0/bin/DEBUG.COM" \
    "MORE.COM=$PROJ/msdos-src/v2.0/bin/MORE.COM" \
    "SORT.EXE=$PROJ/msdos-src/v2.0/bin/SORT.EXE" \
    "FIND.EXE=$PROJ/msdos-src/v2.0/bin/FIND.EXE" \
    "CHKDSK.COM=$PROJ/msdos-src/v2.0/bin/CHKDSK.COM" \
    "DISKCOPY.COM=$PROJ/msdos-src/v2.0/bin/DISKCOPY.COM" \
    "RECOVER.COM=$PROJ/msdos-src/v2.0/bin/RECOVER.COM" \
    "PRINT.COM=$PROJ/msdos-src/v2.0/bin/PRINT.COM" \
    "FC.EXE=$PROJ/msdos-src/v2.0/bin/FC.EXE" \
    "EXE2BIN.EXE=$PROJ/msdos-src/v2.0/bin/EXE2BIN.EXE" \
    "SYS.COM=$PROJ/msdos-src/v2.0/bin/SYS.COM"
python3 "$PROJ/scripts/mkdos_b.py" "$ROOT/build/diskB.img" "$ROOT/build/BOOT.BIN" \
    "$ROOT/build/bsrc" >/dev/null

# --- 3. compile the emulator to asm.js with Emscripten ----------------------
if [ ! -d "$PROJ/emsdk" ]; then
    git clone --depth 1 --branch 1.39.20 https://github.com/emscripten-core/emsdk.git "$PROJ/emsdk"
    (cd "$PROJ/emsdk" && ./emsdk install 1.39.20-fastcomp && ./emsdk activate 1.39.20-fastcomp)
fi
source "$PROJ/emsdk/emsdk_env.sh" >/dev/null 2>&1

emcc -O3 -Wall -fno-strict-aliasing \
  --memory-init-file 0 --closure 0 -s NO_EXIT_RUNTIME=1 \
  -s EXPORTED_FUNCTIONS=['_vm_start','_vm_run','_display_key_event','_machine_reset','_pdf_get_screen_ptr','_pdf_get_cursor','_pdf_is_screen_dirty','_pdf_clear_dirty','_pdf_total_instrs','_pdf_get_disk_buffer'] \
  -s EXTRA_EXPORTED_RUNTIME_METHODS=['ccall','cwrap'] \
  -s WASM=0 -s SINGLE_FILE=1 -s ASSERTIONS=0 \
  -s TOTAL_MEMORY=16mb -s ENVIRONMENT=shell \
  --js-library "$HERE/pdfpc_lib.js" \
  -o "$ROOT/build/js/msdos8086.js" "$ROOT/i8086/i8086.c"

# --- 4. fetch pako (for inflating the embedded floppies) --------------------
if [ ! -f "$OUT/pako.min.js" ]; then
  wget -q "https://cdn.jsdelivr.net/npm/pako@2.1.0/dist/pako.min.js" -O "$OUT/pako.min.js"
fi

# --- 5. embed the floppies ----------------------------------------------------
cp "$ROOT/build/diskA.img" "$ROOT/build/diskB.img" "$ROOT/build/files/"
python3 "$PROJ/scripts/embed_files.py" "$HERE/file_template.js" "$ROOT/build/files/" "$OUT/files.js"

# --- 6. concatenate the runtime and generate the PDF -------------------------
cat "$OUT/pako.min.js" "$OUT/files.js" "$HERE/msdospdf.js" "$ROOT/build/js/msdos8086.js" > "$OUT/compiled.js"
python3 "$HERE/gen_pdf.py" "$OUT/compiled.js" "$OUT/msdos.pdf"

echo "==> $OUT/msdos.pdf is ready"
