        TITLE   BOOT - Bootstrap loader for the PDF-PC (MS-DOS 2.00)

; ===========================================================================
; Boot sector for the PDF-PC: loads IO.SYS at 0070:0000 and MSDOS.SYS at
; the next paragraph, stores that segment at 0000:7DFB (inside the still
; resident boot sector), then jumps to IO.SYS.
;
; The MS-DOS 2.0 OEM kit leaves the bootstrap strategy to the machine
; vendor ("You may decide to have your bootstrap load BIOS and let the
; BIOS load MSDOS or it may load both").  This loader loads both; the
; disk image builder guarantees that IO.SYS and MSDOS.SYS occupy
; contiguous clusters, so no FAT traversal is needed.
;
; Disk geometry: 360K 5.25" - 40 cylinders, 2 heads, 9 sectors/track,
; 512 bytes/sector.  BPB: 1 reserved sector, 2 FATs x 2 sectors,
; 112 root entries (7 sectors), 2 sectors/cluster.
;   LBA 0        : boot sector
;   LBA 1..4     : FAT 1 and FAT 2
;   LBA 5..11    : root directory
;   LBA 12..     : data (cluster 2 = LBA 12)
; ===========================================================================

DATASEC EQU     12              ;first data sector (LBA)
SECPCL  EQU     2               ;sectors per cluster
SECNUM  EQU     512             ;bytes per sector

BOOTSEG EQU     07C0H           ;this sector's segment
DIRBUF  EQU     00200H          ;root dir buffer offset (0x7C0:0x200)

IOSEG   EQU     0070H           ;IO.SYS load segment
DOSPTR  EQU     07DFBH          ;word where the MSDOS.SYS segment is stored

CODE    SEGMENT
ASSUME  CS:CODE,DS:CODE,ES:CODE,SS:CODE
        ORG     0

;------- Sector header -------------------------------------------------
        JMP     SHORT BOOTCODE
        NOP
        DB      "MSDOS2.0"              ;OEM name (8)

;------- BPB (13 bytes, MS-DOS 2.0 layout) -----------------------------
        DW      512                     ;bytes per sector
        DB      2                       ;sectors per cluster
        DW      1                       ;reserved sectors
        DB      2                       ;number of FATs
        DW      112                     ;root directory entries
        DW      720                     ;total sectors on disk
        DB      0FDH                    ;media descriptor (360K DS)
        DW      2                       ;sectors per FAT

;------- Extended BPB area ----------------------------------------------
        DW      9                       ;sectors per track
        DW      2                       ;heads
        DW      0                       ;hidden sectors
        DB      0                       ;drive number (floppy A)
        DB      0                       ;reserved
        DB      29H                     ;extended boot signature
        DD      0                       ;volume serial number
        DB      "MSDOSPDF   "           ;volume label (11)
        DB      "FAT12   "              ;file system type (8)

;------- Bootstrap code ---------------------------------------------------

BOOTCODE:
        CLI
        XOR     AX,AX
        MOV     SS,AX
        MOV     SP,7C00H                ;stack below the boot sector
        MOV     AX,BOOTSEG
        MOV     DS,AX                   ;DS = 0x7C0: data labels work
        XOR     AX,AX
        MOV     ES,AX                   ;ES = 0 for the directory buffer
        STI
        CLD

        MOV     [BOOTDRV],DL            ;remember the boot drive

;------- Read the first root directory sector (LBA 5) --------------------

        MOV     AX,0201H                ;read one sector
        MOV     BX,DIRBUF+7C00H         ;ES:BX = 0000:7E00
        MOV     CX,0006H                ;cyl 0, head 0, sector 6 (LBA 5)
        XOR     DX,DX
        INT     13H
        JC      BOOTFAIL

;------- Find IO.SYS in the directory ------------------------------------

        MOV     AX,BOOTSEG
        MOV     ES,AX                   ;ES:DI -> name strings in this sector
        MOV     SI,DIRBUF               ;DS:SI = first directory entry
        MOV     CX,16                   ;entries in one sector
FINDIO: CMP     BYTE PTR [SI],0
        JZ      BOOTFAIL
        PUSH    SI
        PUSH    CX
        MOV     DI,OFFSET IOname
        MOV     CX,11
        REPZ    CMPSB
        POP     CX
        POP     SI
        JZ      FOUNDIO
        ADD     SI,32
        LOOP    FINDIO
        JMP     BOOTFAIL

FOUNDIO:
        MOV     AX,[SI+1AH]             ;first cluster
        MOV     [IOCLUS],AX
        MOV     AX,[SI+1CH]             ;file size (low word)
        MOV     [FILSIZE],AX

        MOV     AX,[IOCLUS]
        SUB     AX,2
        MOV     CL,SECPCL
        MUL     CL
        ADD     AX,DATASEC
        MOV     [FILSEC],AX             ;starting LBA of IO.SYS
        MOV     WORD PTR [LOADSEG],IOSEG
        CALL    LOADFILE                ;IO.SYS -> 0070:0000

;------- Compute the MSDOS.SYS load segment -------------------------------

        MOV     AX,IOSEG
        MOV     BX,[FILSIZE]            ;IO.SYS size
        ADD     BX,15
        MOV     CL,4
        SHR     BX,CL
        ADD     AX,BX
        MOV     [DOSSEGV],AX
        MOV     WORD PTR [LOADSEG],AX

;------- Find MSDOS.SYS and load it ----------------------------------------

        MOV     AX,BOOTSEG
        MOV     ES,AX                   ;restore ES for the name compare
        MOV     SI,DIRBUF
        MOV     CX,16
FINDDOS: CMP     BYTE PTR [SI],0
        JZ      BOOTFAIL
        PUSH    SI
        PUSH    CX
        MOV     DI,OFFSET DOSname
        MOV     CX,11
        REPZ    CMPSB
        POP     CX
        POP     SI
        JZ      FOUNDDOS
        ADD     SI,32
        LOOP    FINDDOS
        JMP     BOOTFAIL

FOUNDDOS:
        MOV     AX,[SI+1AH]
        SUB     AX,2
        MOV     CL,SECPCL
        MUL     CL
        ADD     AX,DATASEC
        MOV     [FILSEC],AX
        MOV     AX,[SI+1CH]
        MOV     [FILSIZE],AX
        CALL    LOADFILE                ;MSDOS.SYS -> DOSSEG:0000

;------- Hand off to IO.SYS -------------------------------------------------

        XOR     AX,AX
        MOV     ES,AX
        MOV     AX,[DOSSEGV]
        MOV     ES:[DOSPTR],AX          ;tell IO.SYS where MSDOS.SYS is

        MOV     DL,[BOOTDRV]
        XOR     DH,DH
        DB      0EAH,00H,00H,70H,00H       ;JMP FAR 0070:0000 - enter IO.SYS

;--------------------------------------------------------------------------
; LOADFILE: read [FILSIZE] bytes starting at LBA [FILSEC] to [LOADSEG]:0000
; (multi-sector INT 13H reads split at head boundaries)
;--------------------------------------------------------------------------

LOADFILE:
        MOV     AX,[FILSIZE]
        ADD     AX,SECNUM-1
        MOV     CL,9
        SHR     AX,CL
        MOV     [FILCNT],AX             ;total sectors to read
        MOV     DI,[FILSEC]             ;DI = current LBA
        MOV     ES,[LOADSEG]
        XOR     BX,BX                   ;offset within segment
LF_LOOP: CMP     WORD PTR [FILCNT],0
        JZ      LF_DONE
        MOV     AX,DI                   ;LBA -> CHS
        XOR     DX,DX
        MOV     CX,18                   ;sectors per cylinder
        DIV     CX                      ;AX = cylinder, DX = remainder
        MOV     CH,AL                   ;CH = cylinder
        MOV     AX,DX
        MOV     CL,9
        DIV     CL                      ;AL = head, AH = sector-1
        MOV     DH,AL                   ;DH = head
        MOV     CL,AH
        INC     CL                      ;CL = sector 1..9
        MOV     AL,10
        SUB     AL,CL                   ;AL = sectors left on this head
        CBW
        CMP     AX,[FILCNT]
        JBE     LF_MIN
        MOV     AX,[FILCNT]             ;read the smaller amount
LF_MIN: MOV     SI,AX                   ;SI = sector count this read
        MOV     AH,02H                  ;INT 13H read
        MOV     DL,[BOOTDRV]
        INT     13H
        JC      BOOTFAIL
        MOV     AX,SI                   ;advance the buffer by n*512 bytes
        MOV     CL,9
        SHL     AX,CL
        ADD     BX,AX
        ADD     DI,SI                   ;advance the LBA
        SUB     [FILCNT],SI
        JMP     LF_LOOP
LF_DONE: RET

;------- Error halt ----------------------------------------------------------

BOOTFAIL:
        MOV     SI,OFFSET ERRMSG
PRN1:   LODSB
        OR      AL,AL
        JZ      PRN2
        MOV     AH,0EH
        MOV     BX,0007H
        INT     10H
        JMP     PRN1
PRN2:   HLT                             ;wait for a reset
        JMP     PRN2

;------- Data ----------------------------------------------------------------

IOname  DB      "IO      SYS"
DOSname DB      "MSDOS   SYS"

IOCLUS  DW      0
FILSIZE DW      0
FILSEC  DW      0
FILCNT  DW      0
DOSSEGV DW      0
LOADSEG DW      0
BOOTDRV DB      0

ERRMSG  DB      "Boot: MS-DOS system files not found",13,10,0

        ORG     510
        DW      0AA55H                  ;boot signature

CODE    ENDS
        END
