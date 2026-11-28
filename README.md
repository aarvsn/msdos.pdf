# msdospdf — MS-DOS 2.00 running inside a PDF file

This is **MS-DOS 2.00 booted and running inside a PDF file**, in the
spirit of (and forked from) [linuxpdf](https://github.com/ading2210/linuxpdf)
by @ading2210, which ran Linux inside a PDF the same way.

Instead of a RISC-V machine with TinyEMU, this project builds a small
IBM-PC-compatible virtual machine around a hand-written 8086
interpreter, and boots the *real, unmodified* MS-DOS 2.00 system
files taken from the [microsoft/MS-DOS](https://github.com/microsoft/MS-DOS)
repository (v2.0 release, MIT license):

| File | Role |
| --- | --- |
| `MSDOS.SYS` | the real MS-DOS 2.00 kernel binary (16,690 bytes) |
| `COMMAND.COM` | the real command shell binary (15,480 bytes) |
| `SYSINIT.ASM` / `SYSIMES.ASM` | real v2.0 system-init sources, assembled with JWasm |
| `SKELIO.ASM` | Microsoft's skeletal OEM BIOS — the porting base |
| `EDLIN.COM`, `DEBUG.COM`, `CHKDSK.COM`, … | the real v2.0 utilities |

The only newly written system code is `pdfpc/BIOS.ASM`, an IO.SYS BIOS
module ported from `SKELIO.ASM` to the "PDF-PC" hardware (CGA text
screen, 360K floppies, timer, keyboard), and `pdfpc/BOOT.ASM`, the
FAT12 bootstrap sector.

## Try it

Open `msdos.pdf` in a **Chromium-based browser** (Chrome, Edge, …).
A few seconds after the page opens, MS-DOS boots:

```
MS-DOS version 2.00
Copyright 1981,82,83 Microsoft Corp.

Command v. 2.02

A>ECHO OFF
MS-DOS Version  2.00
MS-DOS 2.00 running inside a PDF file
Type DIR to list drive A:, or DIR B: for the source
code of the system you are running.

A>_
```

- Type in the **"Type here for keyboard input"** box, or use the
  on-page keyboard buttons.
- Drive **A:** holds the system and utilities
  (DIR, CHKDSK, EDLIN, DEBUG, SORT, FIND, FC, DISKCOPY, …).
- Drive **B:** holds the MS-DOS 2.0 source code — try `DIR B:` and
  `TYPE B:SYSINIT.ASM`.
- The **Reset MS-DOS** button reboots the machine.
- The speed indicator shows the emulated CPU speed.

Verified working commands: `DIR`, `DIR B:`, `VER`, `CLS`, `DATE`,
`TIME`, `ECHO`, `TYPE`, `COPY`, `CHKDSK`, `EDLIN` (create/edit/save
files), `MORE`, plus running the external utilities.

## How it works

Same architecture as linuxpdf:

1. `i8086/i8086.c` — a complete 8086 real-mode interpreter plus a
   ROM-BIOS subset (INT 10h text video, INT 13h diskette, INT 16h
   keyboard with the BIOS data-area ring buffer, INT 08h/09h timer and
   keyboard IRQs, INT 1Ah clock). It compiles natively (for testing)
   and with Emscripten 1.39.20 to **asm.js**.
2. `pdfpc/BIOS.ASM` + `BOOT.ASM` (+ the real `SYSINIT`) are linked
   into `IO.SYS` with JWasm and `scripts/omflink.py`.
3. `scripts/mkdos.py` / `scripts/mkdos_b.py` build the two 360K FAT12
   floppies: `diskA.img` (system + utilities) and `diskB.img`
   (source code).
4. The floppies are deflated and base64-embedded into the PDF's
   page-open JavaScript together with pako (inflate), the PDF-side
   runtime (`pdfpc/msdospdf.js`) and the asm.js emulator.
5. `pdfpc/gen_pdf.py` (pdfrw) emits the one-page PDF: 25 text fields
   form the 80x25 screen, buttons form a keyboard, plus console log,
   speed indicator and reset button. MS-DOS's own text output is
   rendered straight into the fields; the cursor is drawn as `_`.

Performance: the PDF JS engine has its JIT disabled, but the 8086
interpreter is small enough to boot MS-DOS 2.00 in about a second and
run at hundreds of kIPS on a normal laptop.

## Repository layout

```
msdospdf/
├── i8086/
│   ├── i8086.c          8086 CPU + ROM BIOS for the PDF-PC
│   └── i8086_test.c     native headless test driver (boot + scripts)
├── pdfpc/
│   ├── BIOS.ASM         IO.SYS BIOS module (SKELIO.ASM port)
│   ├── BOOT.ASM         FAT12 bootstrap sector
│   ├── SYSIMES.ASM, CONFIG.SYS, AUTOEXEC.BAT
│   ├── build_dos.sh     assemble + link IO.SYS, build the floppies
│   ├── build_pdf.sh     full pipeline: DOS files → asm.js → PDF
│   ├── pdfpc_lib.js     Emscripten JS library (host imports)
│   ├── msdospdf.js      PDF-side runtime (screen, keys, timer)
│   ├── file_template.js embedded-files loader
│   └── gen_pdf.py       PDF writer (fork of linuxpdf's gen_pdf.py)
├── ms-src/              SYSINIT.ASM/SYSIMES.ASM (v2.0) + built OBJs
├── build/               IO.SYS, floppies, asm.js, final msdos.pdf
└── tests/               headless test records (see below)
```

The upstream sources are fetched from microsoft/MS-DOS by
`build_pdf.sh` (sparse checkout of `v2.0/`), and JWasm is built from
source at https://github.com/Baron-von-Riedesel/JWasm.

## Testing

Three levels of headless tests, records in `tests/`:

1. `tests/native_test.txt` — the native C emulator boots the real
   disks and runs a scripted session (DIR, VER, CLS, DIR B:, CHKDSK,
   EDLIN create/edit/save, TYPE, COPY A:→B:).
2. `tests/node_pdf_test.txt` — the JavaScript extracted back out of
   the finished PDF is executed in Node with a mocked PDF API; it must
   boot to the `A>` prompt and run DIR.
3. `tests/browser_*.png` — the PDF is opened in headless Chromium;
   screenshots verify the boot screen and that clicking the on-page
   keyboard (D, I, R, Enter) executes DIR in the real viewer.

## Credits & licenses

- PDF embedding architecture, gen_pdf.py and the runtime approach:
  **linuxpdf** by @ading2210 (GPL v3).
- MS-DOS 2.00 binaries and sources: Copyright (c) Microsoft Corp.,
  from github.com/microsoft/MS-DOS, **MIT license**.
- JWasm assembler: Copyright (c) 1992-2002 Sybase, Inc. (Watcom
  Public License), by Andreas "Japheth" Grech.
- The 8086 interpreter, BIOS port, disk builders and PDF runtime in
  this repository were written for this project.

MS-DOS is a trademark of its respective owner; this is a hobby
retro-computing demonstration, not a Microsoft product.
