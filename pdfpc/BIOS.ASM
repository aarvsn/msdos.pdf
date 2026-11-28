OPTION NOSCOPED
       TITLE   IO.SYS for the PDF-PC (MS-DOS 2.00 ported to the linuxpdf machine)

; ===========================================================================
; I/O system for Version 2.00 of MSDOS - ported to the "PDF-PC".
;
; This is a port of the MS-DOS 2.0 OEM adaptation kit (SKELIO.ASM, written
; by Microsoft for the Altos ACS-86C) to the PDF-PC: a virtual 8086 machine
; with an IBM PC-compatible ROM BIOS implemented in C/asm.js (see i8086/).
; The ROM BIOS services used here are:
;       INT 10H - video (80x25 text)      INT 13H - diskette (360K, 2 drives)
;       INT 14H - serial (stub)           INT 16H - keyboard
;       INT 17H - printer (stub)          INT 1AH - time of day / RTC
;
; This BIOS module is linked behind SYSINIT.OBJ and SYSIMES.OBJ (the
; modules supplied by Microsoft in v2.0/bin) to form IO.SYS.
;
; The CON driver contains an ANSI escape-sequence interpreter (adapted from
; the skeletal BIOS sample driver) translated to INT 10H calls, exactly as
; the OEM kit recommends for machines with memory-mapped displays.
; ===========================================================================

ANSI    EQU     1               ;Ansi switch.

;Additional information for the PDF-PC machine.

BIOSSEG EQU     070H            ;I/O system segment (IO.SYS load address).
MAX_MEM EQU     0A000H          ;Memory size in paragraphs (640K).

;Boot-sector scratch: the bootstrap stores the segment where it loaded
;MSDOS.SYS into the word at 0000:7DFBH (inside the still-resident boot
;sector, below the 55AA signature at 7DFEH).

DOSSEGLOC EQU   07DFBH

CODE    SEGMENT
ASSUME  CS:CODE,DS:CODE,ES:CODE,SS:CODE

        ORG     0               ;Starts at an offset of zero.

INIT:   JMP     HWINIT

        PAGE

        SUBTTL  Device driver tables.

;-----------------------------------------------+
;     DWORD pointer to next device              | 1 word offset.
;         (-1,-1 if last device)                | 1 word segement.
;-----------------------------------------------+
;     Device attribute WORD                     | 1 word.
;-----------------------------------------------+
;     Device strategy pointer.                  | 1 word offset.
;-----------------------------------------------+
;     Device interrupt pointer.                 | 1 word offset.
;-----------------------------------------------+
;     Device name field.                        | 8 bytes.
;-----------------------------------------------+

DEVSTART LABEL WORD
CONDEV  LABEL WORD              ;Header for device CON
        DW      AUXDEV,BIOSSEG  ;Link to next device
        DW      08013H          ;Attributes - console input/output + SPECIAL (INT 29H)
        DW      STRATEGY        ;Srategy entry point
        DW      CON_INT         ;Interrupt entry point
        DB      "CON     "      ;Device name

AUXDEV  LABEL WORD              ;Header for device AUX
        DW      PRNDEV,BIOSSEG
        DW      8000H
        DW      STRATEGY
        DW      AUX_INT
        DB      "AUX     "

PRNDEV  LABEL WORD              ;Header for device PRN
        DW      TIMDEV,BIOSSEG
        DW      8000H
        DW      STRATEGY
        DW      PRN_INT
        DB      "PRN     "

TIMDEV  LABEL WORD              ;Header for device CLOCK
        DW      DSKDEV,BIOSSEG
        DW      8008H
        DW      STRATEGY
        DW      TIM_INT
        DB      "CLOCK   "

DSKDEV  LABEL WORD              ;Header for disk devices
        DW      -1,-1           ;Last device
        DW      2000H           ;Is a block device
        DW      STRATEGY
        DW      DSK_INT
DRVMAX  DB      2               ;Number of Units (A: and B:)
        DB      7 DUP (?)

        PAGE
        SUBTTL  Dispatch tables for each device.

DSKTBL  DW      DSK_INIT        ;0  - Initialize Driver.
        DW      MEDIAC          ;1  - Return current media code.
        DW      GET_BPB         ;2  - Get Bios Parameter Block.
        DW      CMDERR          ;3  - Reserved. (currently returns error)
        DW      DSK_RED         ;4  - Block read.
        DW      BUS_EXIT        ;5  - (Not used, return busy flag)
        DW      EXIT            ;6  - Return status. (Not used)
        DW      EXIT            ;7  - Flush input buffer. (Not used.)
        DW      DSK_WRT         ;8  - Block write.
        DW      DSK_WRV         ;9  - Block write with verify.
        DW      EXIT            ;10 - Return output status.
        DW      EXIT            ;11 - Flush output buffer. (Not used.)
        DW      EXIT            ;12 - IO Control.

CONTBL  DW      CON_INIT        ;0  - Init. (install INT 29H fast console)
        DW      EXIT            ;1  - Media check (Not used)
        DW      EXIT            ;2  - Get Bios Parameter Block (Not used)
        DW      CMDERR          ;3  - Reserved. (Currently returns error)
        DW      CON_READ        ;4  - Character read. (Destructive)
        DW      CON_RDND        ;5  - Character read. (Non-destructive)
        DW      EXIT            ;6  - Return status. (Not used)
        DW      CON_FLSH        ;7  - Flush Input buffer.
        DW      CON_WRIT        ;8  - Character write.
        DW      CON_WRIT        ;9  - Character write with Verify.
        DW      CON_WRST        ;10 - Character write status.
        DW      EXIT            ;11 - Flush output buffer. (Not used)
        DW      EXIT            ;12 - IO Control.

AUXTBL  DW      EXIT            ;0  - Init. (Not used)
        DW      EXIT            ;1  - Media check (Not used)
        DW      EXIT            ;2  - Get Bios Parameter Block (Not used)
        DW      CMDERR          ;3  - Reserved. (Returns an error)
        DW      AUX_READ        ;4  - Character read. (Destructive)
        DW      AUX_RDND        ;5  - Character read. (Non-destructive)
        DW      EXIT            ;6  - Return status. (Not used)
        DW      AUX_CLR         ;7  - Flush Input buffer.
        DW      AUX_WRIT        ;8  - Character write.
        DW      AUX_WRIT        ;9  - Character write with verify.
        DW      AUX_WRST        ;10 - Character write status.
        DW      EXIT            ;11 - Flush output buffer. (Not used)
        DW      EXIT            ;12 - IO Control.

TIMTBL  DW      EXIT            ;0  - Init. (Not used)
        DW      EXIT            ;1  - Media check (Not used)
        DW      EXIT            ;2  - Get Bios Parameter Block (Not used)
        DW      CMDERR          ;3  - Reserved. (Currently returns error)
        DW      TIM_RED         ;4  - Character read. (Destructive)
        DW      BUS_EXIT        ;5  - (Not used, returns busy flag.)
        DW      EXIT            ;6  - Return status. (Not used)
        DW      EXIT            ;7  - Flush input buffer. (Not used)
        DW      TIM_WRT         ;8  - Character write.
        DW      TIM_WRT         ;9  - Character write with verify.
        DW      EXIT            ;10 - Character write status. (Not used)
        DW      EXIT            ;11 - Flush output buffer. (Not used)
        DW      EXIT            ;12 - IO Control.

PRNTBL  DW      EXIT            ;0  - (Not used)
        DW      EXIT            ;1  - (Not used)
        DW      EXIT            ;2  - Block (Not used)
        DW      CMDERR          ;3  - Reserved. (currently returns error)
        DW      EXIT            ;4  - (Not used)
        DW      BUS_EXIT        ;5  - (Not used, returns busy flag.)
        DW      EXIT            ;6  - (Not used)
        DW      EXIT            ;7  - (Not used)
        DW      PRN_WRT         ;8  - Character write.
        DW      PRN_WRT         ;9  - Character write with verify.
        DW      PRN_STA         ;10 - Character write status.
        DW      EXIT            ;11 - (Not used)
        DW      EXIT            ;12 - IO Control.

        PAGE
        SUBTTL  Strategy and Software Interrupt routines.

;Offsets of fields in the I/O request packet (IODAT structure).

IO_CMDLEN EQU  0                ;LENGTH OF THIS COMMAND
IO_UNIT   EQU  1                ;SUB UNIT SPECIFIER
IO_CMD    EQU  2                ;COMMAND CODE
IO_STATUS EQU  3                ;STATUS
IO_MEDIA  EQU  13               ;MEDIA DESCRIPTOR (also: unit count for INIT)
IO_TRANS  EQU  14               ;DWORD TRANSFER ADDRESS (also: break addr INIT)
IO_COUNT  EQU  18               ;COUNT OF BLOCKS OR CHARACTERS (also: BPB ptr)
IO_START  EQU  20               ;FIRST BLOCK TO TRANSFER
IO_MDSTAT EQU  14               ;media status flag (media check result)

PTRSAV  DD      0               ;Strategy pointer save.

;
; Simplistic Strategy routine for non-multi-Tasking system.
;
;   Currently just saves I/O packet pointers in PTRSAV for
;   later processing by the individual interrupt routines.
;

STRATP  PROC    FAR

STRATEGY:
        MOV     WORD PTR CS:[PTRSAV],BX
        MOV     WORD PTR CS:[PTRSAV+2],ES
        RET

STRATP  ENDP

;
; Console interrupt routine for processing I/O packets.
;

CON_INT:
        PUSH    SI
        MOV     SI,OFFSET CONTBL
        JMP     SHORT ENTRY

;
; Auxilary interrupt routine for processing I/O packets.
;

AUX_INT:
        PUSH    SI
        MOV     SI,OFFSET AUXTBL
        JMP     SHORT ENTRY

;
; Printer interrupt routine for processing I/O packets.
;

PRN_INT:
        PUSH    SI
        MOV     SI,OFFSET PRNTBL
        JMP     SHORT ENTRY

;
; Clock interrupt routine for processing I/O packets.
;

TIM_INT:
        PUSH    SI
        MOV     SI,OFFSET TIMTBL
        JMP     SHORT ENTRY

;
; Disk interrupt routine for processing I/O packets.
;

DSK_INT:
        PUSH    SI
        MOV     SI,OFFSET DSKTBL

;
; Common program for handling the simplistic I/O packet
;   processing scheme in MSDOS 2.0
;

ENTRY:  PUSH    AX              ;Save all nessacary registers.
        PUSH    CX
        PUSH    DX
        PUSH    DI
        PUSH    BP
        PUSH    DS
        PUSH    ES
        PUSH    BX

        LDS     BX,CS:[PTRSAV]  ;Retrieve pointer to I/O Packet.

        MOV     AL,[BX+IO_UNIT] ;AL = Unit code.
        MOV     AH,[BX+IO_MEDIA] ;AH = Media descriptor.
        MOV     CX,[BX+IO_COUNT] ;CX = Contains byte/sector count.
        MOV     DX,[BX+IO_START] ;DX = Starting Logical sector.

        XCHG    DI,AX           ;Move Unit & Media into DI temporarily.
        MOV     AL,[BX+IO_CMD]  ;Retrieve Command type. (1 => 11)
        XOR     AH,AH           ;Clear upper half of AX for calculation.
        ADD     SI,AX           ;Compute entry pointer in dispatch table.
        ADD     SI,AX
        CMP     AL,11           ;Verify that not more than 11 commands.
        JA      CMDERR          ;Ah, well, error out.
        XCHG    AX,DI           ;Move Unit & Media back where they belong.
        LES     DI,[BX+IO_TRANS] ;DI = transfer offset, ES = segment.
        PUSH    CS
        POP     DS              ;Data segment same as Code segment.
        JMP     WORD PTR [SI]   ;Perform I/O packet command.

        PAGE
        SUBTTL  Common error and exit points.

BUS_EXIT:                       ;Device busy exit.
        MOV     AH,00000011B    ;Set busy and done bits.
        JMP     SHORT EXIT1

CMDERR: MOV     AL,3            ;Set unknown command error #.

ERR_EXIT:
        MOV     AH,10000001B    ;Set error and done bits.
        STC                     ;Set carry bit also.
        JMP     SHORT EXIT1     ;Quick way out.

EXITP   PROC    FAR             ;Normal exit for device drivers.

EXIT:   MOV     AH,00000001B    ;Set done bit for MSDOS.
EXIT1:  LDS     BX,CS:[PTRSAV]
        MOV     [BX+IO_STATUS],AX ;Save operation compete and status.

        POP     BX              ;Restore registers.
        POP     ES
        POP     DS
        POP     BP
        POP     DI
        POP     DX
        POP     CX
        POP     AX
        POP     SI
        RET                             ;RESTORE REGS AND RETURN
EXITP   ENDP

        PAGE
        SUBTTL  Main console I/O section.

;Two byte type-ahead: when an extended key (AL=0, AH=scan code) is read
;from the keyboard, it is delivered to MSDOS as two consecutive bytes:
;a zero byte followed by the scan code.  CHARN tells how many bytes are
;still pending in CHARBUF.

CHARBUF DB      0,0             ;Pending character byte(s).
CHARN   DW      0               ;0, 1 or 2 pending bytes.

;
; Console keyboard status.  Returns with ZF set if no character is
; available, otherwise AL contains the next available character.
;

CISTAT: PUSH    CX
        PUSH    BX
        CMP     WORD PTR [CHARN],0
        JNE     CISTA8          ;Character still in buffer.
        MOV     AH,1            ;Ask ROM BIOS if a key is waiting.
        INT     16H
        JZ      CISTA9          ;No key available.
        MOV     AH,0            ;Get the key (AX = scan code : ascii).
        INT     16H
        OR      AL,AL           ;Extended key?
        JNZ     CISTA7          ;No - one byte pending.
        MOV     BYTE PTR [CHARBUF],0    ;Yes - queue zero + scan code.
        MOV     BYTE PTR [CHARBUF+1],AH
        MOV     WORD PTR [CHARN],2
        JMP     SHORT CISTA8
CISTA7: MOV     BYTE PTR [CHARBUF],AL
        MOV     WORD PTR [CHARN],1
CISTA8: CMP     WORD PTR [CHARN],0 ;Signal state through ZF.
CISTA9: POP     BX
        POP     CX
        RET

;
; Get a character from the buffer queue.  CISTAT must be called first
; (it is, below); the byte is returned in AL.
;

CINP:   CALL    CISTAT          ;Wait for character ready.
        JZ      CINP
        MOV     AL,[CHARBUF]    ;Return oldest byte.
        MOV     AH,[CHARBUF+1]
        MOV     [CHARBUF+1],AL  ;Shift the queue down.
        DEC     WORD PTR [CHARN]
        RET

;
; Console read non-destructive.
;

CON_RDND:
        CALL    CISTAT          ;See if character ready.
        JZ      CON_RDN2        ;No, return busy signal.
CON_RDN1:
        LDS     BX,CS:[PTRSAV]
        MOV     [BX+IO_MEDIA],AL
        JMP     EXIT
CON_RDN2:
        JMP     BUS_EXIT

;
; Console destructive read.
;

CON_READ:
        CALL    CINP            ;Get character.
        STOSB                   ;Save it in users buffer.
        LOOP    CON_READ        ;Loop until CX is exhausted.
        JMP     EXIT

;
; Console flush routine. (ctrl-c, ctrl-f, or ctrl-s inspired)
;

CON_FLSH:
        MOV     WORD PTR [CHARN],0 ;Clear type ahead buffer.
        PUSH    DS
        PUSH    AX
        MOV     AX,40H
        MOV     DS,AX
        MOV     WORD PTR DS:[01AH],01EH ;Reset BIOS buffer pointers.
        MOV     WORD PTR DS:[01CH],01EH
        POP     AX
        POP     DS
        JMP     EXIT

;
; Console output status routine.
;

CON_WRST:
        JMP     EXIT            ;Yes, normal exit.

;
; Console output routine.
;

CON_WRIT:
        MOV     SI,DI           ;Get destination to source.
CON_WRI1:
        LODS    BYTE PTR ES:[SI]
        PUSH    CX
        CALL    CONOUT          ;Call ansi driver.
        POP     CX
        LOOP    CON_WRI1        ;Keep going until user buffer through.
        JMP     EXIT

        PAGE

        SUBTTL  ANSI interface section.

;
;ANSI Info and routines. ANSI driver implemented as a finite state automata
;This driver translates the ANSI standard escape sequences into INT 10H
;ROM BIOS video calls on the PDF-PC. This is a minimal implementation
;of ANSI which implements all of the necessary ANSI functions (adapted
;from the skeletal BIOS sample, which translated to Zenith Z-19 escapes).
;

ESC     EQU     1BH             ;Escape character used in this implementation.
STATE   DW      ST1             ;Current ANSI character state.
PRMPNT  DW      PARMS           ;Current parameter pointer.
PARMS   DB      0,0,0,0,0,0,0   ;Allow for up to eight parameters.
LASTPRM DB      0               ;With this being the eight one.
SAVCUR  DW      0               ;Saved cursor position (ANSI "s").
ERASECUR DW     0               ;Scratch cursor position for ED/EL.

CMDTABL DB      'A'             ;Cursor up.  "esc","[",#,"A"
        DW      CUU
        DB      'B'             ;Cursor down. "esc","[",#,"B"
        DW      CUD
        DB      'C'             ;Cursor forward. "esc","[",#,"C"
        DW      CUF
        DB      'D'             ;Cursor back. "esc","[",#,"D"
        DW      CUB
        DB      'H'             ;Direct cursor posit. "esc","[",x,y,"H"
        DW      CUP
        DB      'J'             ;Erase. "esc","[",code,"J"
        DW      ED
        DB      'K'             ;Erase in line. "esc","[",code,"K"
        DW      EL
        DB      'f'             ;Direct cursor posit. "esc","[",x,y,"f"
        DW      CUP
        DB      'm'             ;Special video mode. "esc","[",code,"m"
        DW      SGR
        DB      's'             ;Save cursor posit. "esc","[","s"
        DW      PSCP
        DB      'u'             ;Move cursor to saved. "esc","[","u"
        DW      PRCP
        DB      00              ;End of table.

;
; ANSI console output driver.
;

CONOUT: MOV     DI,OFFSET STATE ;Retrieve current ansi state.
        JMP     WORD PTR [DI]   ;Jump to it.

;
; State one (1).
;   Looks for an Escape character.
;

ST1:    CMP     AL,ESC          ;See if this the first character is ESC.
        JNZ     OUTCHR          ;No, treat as regular character output.
        MOV     WORD PTR [STATE],OFFSET ST2 ;Yes, setup state two.
        RET

;
; State two (2).
;   Looks for the "[" character.
;

ST2:    CMP     AL,'['          ;See if a valide state two.
        JNZ     OUTCHR          ;No, treat as regular charcter
        MOV     BX,OFFSET PARMS ;Yes, get parameter pointer.
        MOV     WORD PTR [PRMPNT],BX    ;Setup in pointer index.
        MOV     BYTE PTR [BX],0 ;Clear first entry.
        MOV     WORD PTR [STATE],OFFSET ST3 ;Setup for state three.
        RET

;
; State three (3).
;   Entered one or more times for parameter passing.
;

ST3:    CMP     AL,';'          ;Look for decimal # seperator.
        JNZ     ST3A            ;No check phase A.
        INC     WORD PTR [PRMPNT]       ;Yes, incr. pointer to next param.
        MOV     AX,OFFSET LASTPRM       ;Check for outside parameter list.
        CMP     [PRMPNT],AX
        JBE     RETST3          ;Yes, proceed with next parameter.
        MOV     [PRMPNT],AX     ;No, treat as extentsion to old.
RETST3: MOV     DI,[PRMPNT]     ;Setup for next parameter.
        MOV     BYTE PTR [DI],0 ;Pre-Initialize it to zero.
        RET

;
; State three A (3A).
;   Check for a ascii digit.
;

ST3A:   CMP     AL,'0'          ;Check for ASCII digit.
        JB      ST3B            ;No, check for seconday command character.
        CMP     AL,'9'          ;Still checking for ASCII digit.
        JA      ST3B            ;No, it must be a secondary.
        SUB     AL,'0'          ;Convert to binary.
        MOV     DI,[PRMPNT]     ;Get the current parameter pointer.
        XCHG    [DI],AL         ;Get existing #.
        MOV     AH,10           ;Scale by 10.
        MUL     AH
        ADD     [DI],AL         ;Add to new digit.
        RET

;
; State three B (3B).
;   Wasn't a ascii digit, so check for secondary command.
;

ST3B:   MOV     WORD PTR [STATE],OFFSET ST1    ;Preset STATE to state 1.
        MOV     DI,OFFSET PARMS-1              ;Get pointer to start of parameters.
        MOV     [PRMPNT],DI                    ;Save it in Parameter pointer.
        MOV     DI,OFFSET CMDTABL-3            ;Get start of Secondary command table.

ST3B1:  ADD     DI,3            ;Update Command table pointer.
        CMP     BYTE PTR [DI],0 ;Check for end of table.
        JNZ     ST3B2           ;No, continue processing.
        JMP     OUTCHR          ;Yes, treat as regular character.
ST3B2:  CMP     AL,[DI]         ;Check for valid. command.
        JNZ     ST3B1           ;No, keep checking.
        JMP     WORD PTR [DI+1] ;Yes, transfer to that secondary command.

;
; Get binary parameter from storage and return a one if = 0
;

GETONE: CALL    GETPARM         ;Get parameter form list.
        OR      AL,AL           ;Verify for non-zero.
        JNZ     GETRET          ;Good, then return to caller.
        INC     AL              ;Bad, make it at least a one.
GETRET: CBW                     ;Sign extend AL.
        MOV     CX,AX           ;Copy of it to CX.
        RET

GETPARM:INC     WORD PTR [PRMPNT]       ;Increment parameter pointer.
GOTPARM:MOV     DI,[PRMPNT]     ;Get parameter pointer.
        MOV     AL,[DI]         ;Get parameter value.
        RET

;
; Read the current cursor position into DX (DH=row, DL=column).
; Corrupts AX, BX, CX.
;

GETCUR: MOV     AH,3
        XOR     BH,BH
        INT     10H
        RET

;
; Set the cursor position from DX (DH=row, DL=column).
; Corrupts AX, BX.
;

SETCUR: MOV     AH,2
        XOR     BH,BH
        INT     10H
        RET

;
; Fill CX characters of AL (with attribute BL) at the cursor.  The
; cursor is not moved.  Corrupts AX, BX.
;

FILLCHR:MOV     AH,9
        XOR     BH,BH
        INT     10H
        RET

;
; Cursor Positioning routines.
;

CUU:    CALL    GETONE          ;Get number of positions to move into CX.
        CALL    GETCUR
CUU1:   SUB     DH,1            ;Cursor up.
        LOOP    CUU1
        JMP     SHORT CURPOS
CUD:    CALL    GETONE          ;Get number of positions to move into CX.
        CALL    GETCUR
CUD1:   ADD     DH,1            ;Cursor down.
        LOOP    CUD1
        JMP     SHORT CURPOS
CUF:    CALL    GETONE          ;Get number of positions to move into CX.
        CALL    GETCUR
CUF1:   ADD     DL,1            ;Cursor forward.
        LOOP    CUF1
        JMP     SHORT CURPOS
CUB:    CALL    GETONE          ;Get number of positions to move into CX.
        CALL    GETCUR
CUB1:   SUB     DL,1            ;Cursor back.
        LOOP    CUB1
        JMP     SHORT CURPOS

CURPOS: CALL    SETCUR
        RET

;
; Direct cursor positioning routine.  Parameters are 1 based row;column.
;

CUP:    CALL    GETONE          ;Get row.
        MOV     DH,AL
        CALL    GETONE          ;Get column.
        MOV     DL,AL
        DEC     DH              ;Convert to zero based.
        DEC     DL
        CALL    SETCUR
        RET

;
; Erase all/part of screen.  ED parameter: 0 = cursor to end,
; 1 = start to cursor, 2 = all (and home).
;

ED:     CALL    GETPARM         ;Get trinary command type.
        OR      AL,AL
        JZ      ED0             ;Erase from cursor to end of screen.
        DEC     AL
        JZ      ED1             ;Erase from begining of screen.
                                ;Else erase whole screen and home.
        MOV     CX,0
        MOV     DX,184FH
        MOV     BH,7
        MOV     AX,0600H
        INT     10H
        XOR     DX,DX
        CALL    SETCUR
        RET

ED0:    CALL    GETCUR          ;Erase from cursor to end of screen.
        MOV     [ERASECUR],DX
        MOV     AL,' '
        MOV     BL,7
        MOV     CL,80
        SUB     CL,DL           ;Erase rest of this line.
        XOR     CH,CH
        CALL    FILLCHR
        MOV     DX,[ERASECUR]
        INC     DH              ;Erase rows below the cursor (if any).
        CMP     DH,24
        JAE     ED09
        MOV     CH,DH
        MOV     CL,0
        MOV     DH,24
        MOV     DL,79
        MOV     BH,7
        MOV     AX,0600H
        INT     10H
ED09:   MOV     DX,[ERASECUR]   ;Restore cursor.
        CALL    SETCUR
        RET

ED1:    CALL    GETCUR          ;Erase from begining of screen.
        MOV     [ERASECUR],DX
        CMP     DH,0
        JE      ED11            ;No rows above.
        DEC     DH              ;Clear rows 0 .. row-1.
        MOV     CH,0
        MOV     CL,0
        MOV     DL,79
        MOV     BH,7
        MOV     AX,0600H
        INT     10H
ED11:   MOV     DX,[ERASECUR]
        XOR     DL,DL           ;Erase start of line to cursor.
        CALL    SETCUR
        MOV     AL,' '
        MOV     BL,7
        MOV     CL,BYTE PTR [ERASECUR] ;CL = column of cursor.
        INC     CL
        XOR     CH,CH
        CALL    FILLCHR
        MOV     DX,[ERASECUR]   ;Restore cursor.
        CALL    SETCUR
        RET

;
; Erase all/part of a line.  EL parameter: 0 = cursor to eol,
; 1 = start of line to cursor, 2 = whole line.
;

EL:     CALL    GETPARM         ;Get trinary command type.
        OR      AL,AL
        JZ      EL0             ;Erase to end of line.
        DEC     AL
        JZ      EL1             ;Erase from begining of line.
                                ;Else erase whole line.
        MOV     AL,' '
        MOV     BL,7
        MOV     CX,80
        CALL    FILLCHR
        RET

EL0:    CALL    GETCUR
        MOV     AL,' '
        MOV     BL,7
        MOV     CL,80
        SUB     CL,DL
        XOR     CH,CH
        CALL    FILLCHR
        RET

EL1:    CALL    GETCUR
        MOV     [ERASECUR],DX
        XOR     DL,DL           ;Cursor to start of line.
        CALL    SETCUR
        MOV     AL,' '
        MOV     BL,7
        MOV     CL,BYTE PTR [ERASECUR]
        INC     CL
        XOR     CH,CH
        CALL    FILLCHR
        MOV     DX,[ERASECUR]   ;Restore cursor.
        CALL    SETCUR
        RET

;
; Special video modes.  (The PDF-PC console is monochrome; SGR is
; accepted and ignored.)
;

SGR:    RET

;
; Save / restore cursor position.
;

PSCP:   CALL    GETCUR
        MOV     [SAVCUR],DX
        RET

PRCP:   MOV     DX,[SAVCUR]
        CALL    SETCUR
        RET

        PAGE
        SUBTTL  Fast console output (INT 29H).

;
; INT 29H - fast console output entry.  The character is passed in AL.
; All registers (except BX) must be preserved.  We simply run the ANSI
; state machine on the character.
;

CON29:  PUSH    DS
        PUSH    ES
        PUSH    AX
        PUSH    CX
        PUSH    DX
        PUSH    DI
        PUSH    SI
        PUSH    BP
        PUSH    CS
        POP     DS
        CALL    CONOUT
        POP     BP
        POP     SI
        POP     DI
        POP     DX
        POP     CX
        POP     AX
        POP     ES
        POP     DS
        IRET

;
; Console INIT - install the INT 29H handler (as required by the SPECIAL
; bit in the CON device attributes).
;

CON_INIT:
        PUSH    DS
        PUSH    AX
        PUSH    DX
        XOR     AX,AX
        MOV     DS,AX
        MOV     WORD PTR DS:[029H*4],OFFSET CON29
        MOV     WORD PTR DS:[029H*4+2],CS
        POP     DX
        POP     AX
        POP     DS
        JMP     EXIT

        PAGE
        SUBTTL  Printer output routines.

;
; Printer status routine.
;

PRN_STA:
        JMP     EXIT

;
; Printer write routine.
;

PRN_WRT:MOV     SI,DI           ;Set source = destination index.

PRN_WR1:LODS    BYTE PTR ES:[SI] ;Get a data byte.
        PUSH    CX
        MOV     AH,0            ;Print the character via ROM BIOS.
        XOR     DX,DX
        INT     17H
        POP     CX
        LOOP    PRN_WR1
        JMP     EXIT

        PAGE
        SUBTTL  Auxilary I/O routines.

;
; The PDF-PC has no physical serial port; the ROM BIOS INT 14H stub
; always reports a character ready (0-1AH = CTRL-Z).  This prevents
; AUX reads from hanging the system.
;

AISTAT: MOV     AL,01AH         ;Always report a pending CTRL-Z.
        RET

;
; Auxilary port read.
;

AIN:    CALL    AISTAT          ;Get status and/or char.
        RET

;
; Write routine for Auxilary port.
;

AOUT:   MOV     AH,1
        XOR     DX,DX
        INT     14H
        RET

;
; Non-Destructive Auxilary read routine.
;

AUX_RDND:
        CALL    AISTAT          ;Get status and copy of char. waiting if any.
        JMP     CON_RDN1

;
; Destructive Auxilary read routine.
;

AUX_READ:
        CALL    AIN             ;Get data character.
        STOSB                   ;Save it through DI.
        LOOP    AUX_READ        ;Cycle until user buffer full.
        JMP     EXIT

;
; Auxilary clear type a head.
;

AUX_CLR:
        JMP     EXIT

;
; Auxilary write port status.
;

AUX_WRST:
        JMP     EXIT

;
; Auxilary write.
;

AUX_WRIT:
        MOV     SI,DI
AUX_WRI1:
        LODS    BYTE PTR ES:[SI]        ;Get char. from users buffer.
        CALL    AOUT            ;Send it to device.
        LOOP    AUX_WRI1        ;Cycle until all done.
        JMP     EXIT

        PAGE
        SUBTTL  Date/Time Routines.

TIM_DAYS  DB    2 DUP (?)       ;Number of days since 1-1-80.
TIM_MINS  DB    ?               ;Minutes.
TIM_HRS    DB    ?               ;Hours.
TIM_HSEC  DB    ?               ;Hundreths of a second.
TIM_SECS  DB    ?               ;Seconds.

;
; Time read routine:  build the 6 byte DOS date/time from the ROM BIOS
; tick count at 0040:006C plus the day count the ROM maintains at
; 0040:00A0.  On entry ES:DI points at the user transfer buffer.
;

TIM_RED:
        PUSH    DS
        PUSH    BX
        PUSH    CX
        PUSH    DX
        PUSH    SI
        PUSH    DI
        PUSH    ES
        MOV     AX,40H
        MOV     DS,AX
        MOV     AX,DS:[06CH]    ;DX:AX = tick count of day.
        MOV     DX,DS:[06EH]
        MOV     CX,DS:[0A0H]    ;CX = days since 1-1-80.
        MOV     BX,ES           ;BX = user transfer segment.
        MOV     SI,DI           ;SI = user transfer offset.
        PUSH    CS
        POP     DS
        MOV     WORD PTR [TIM_DAYS],CX
        MOV     CX,91
        DIV     CX              ;AX = ticks/91, DX = ticks mod 91 (<5s).
        XOR     DX,DX
        MOV     CX,720          ;3600/5
        DIV     CX              ;AX = hours (0..23), DX = (ticks/91) mod 720.
        MOV     [TIM_HRS],AL
        MOV     AX,DX
        MOV     CL,5
        MUL     CL              ;AX = seconds within the hour (0..3595).
        MOV     CL,60
        DIV     CL              ;AL = minutes, AH = seconds.
        MOV     [TIM_MINS],AL
        MOV     [TIM_SECS],AH
        MOV     BYTE PTR [TIM_HSEC],0
        MOV     ES,BX           ;ES:SI = user buffer, DS:DI = our record.
        MOV     DI,OFFSET TIM_DAYS
        MOV     CX,6
        CLD
TIM_RD1:MOV     AL,[DI]
        MOV     ES:[SI],AL
        INC     SI
        INC     DI
        LOOP    TIM_RD1
        POP     ES
        POP     DI
        POP     SI
        POP     DX
        POP     CX
        POP     BX
        POP     DS
        MOV     AL,0
        JMP     EXIT

;
; Time write routine:  convert the 6 byte DOS date/time into a tick
; count and store it into the ROM BIOS clock.  On entry ES:DI points
; at the user time record.
;

TIM_WRT:
        PUSH    DS
        PUSH    BX
        PUSH    CX
        PUSH    DX
        PUSH    SI
        PUSH    DI
        PUSH    ES
        MOV     SI,DI           ;DS:SI = user time record.
        MOV     AX,ES
        MOV     DS,AX
        PUSH    CS
        POP     ES
        MOV     DI,OFFSET TIM_DAYS ;ES:DI = our record.
        MOV     CX,6
        CLD
TIM_WR1:MOV     AL,[SI]
        MOV     ES:[DI],AL
        INC     SI
        INC     DI
        LOOP    TIM_WR1
        PUSH    CS
        POP     DS
        MOV     AL,[TIM_HRS]    ;total seconds = h*3600 + m*60 + s.
        MOV     AH,0
        MOV     CX,3600
        MUL     CX
        MOV     BX,AX           ;BX = hours in seconds.
        MOV     AL,[TIM_MINS]
        MOV     AH,0
        MOV     CX,60
        MUL     CX
        ADD     BX,AX           ;+ minutes in seconds.
        MOV     AL,[TIM_SECS]
        MOV     AH,0
        ADD     BX,AX           ;BX = total seconds.
        MOV     CX,WORD PTR [TIM_DAYS] ;CX = days.
        MOV     AX,BX
        MOV     DX,91           ;ticks = secs * 91 / 5.
        MUL     DX              ;DX:AX = secs * 91.
        MOV     CX,5
        DIV     CX              ;DX:AX = ticks.
        MOV     DI,40H
        MOV     DS,DI
        MOV     DS:[06CH],AX    ;Store tick count.
        MOV     DS:[06EH],DX
        MOV     DS:[0A0H],CX    ;Store day count.
        POP     ES
        POP     DI
        POP     SI
        POP     DX
        POP     CX
        POP     BX
        POP     DS
        MOV     AL,0
        JMP     EXIT

        PAGE
        SUBTTL  Drive Tables.

;BPB for the 360K 5.25" diskettes used by both drives:

SECSIZE DW      512             ;Bytes per sector.
ALLOC   DB      2               ;Sectors per allocation block.
RESSEC  DW      1               ;Reserved sectors.
FATS    DB      2               ;Number of FATs.
MAXDIR  DW      112             ;Number of root directory entries.
SECTORS DW      720             ;Total sectors on the diskette.
MEDIAID DB      0FDH            ;Media byte ID (360K double sided).
FATSEC  DW      2               ;Sectors per FAT.

SECTRK  DW      9               ;Sectors per track (informational).
NUMHEAD DW      2               ;Number of heads (informational).

;The array of far pointers to BPBs returned by the INIT call - one per unit.

INITTAB DW      SECSIZE
        DW      BIOSSEG
        DW      SECSIZE
        DW      BIOSSEG

;
; Block driver INIT:  report 2 units and the BPB array.
;

DSK_INIT:
        LDS     BX,CS:[PTRSAV]
        MOV     WORD PTR [BX+IO_TRANS],OFFSET RESIDENT_END ;break address.
        MOV     WORD PTR [BX+IO_TRANS+2],CS
        MOV     WORD PTR [BX+IO_COUNT],OFFSET INITTAB ;BPB pointer array.
        MOV     WORD PTR [BX+IO_COUNT+2],CS
        MOV     BYTE PTR [BX+IO_MEDIA],2              ;number of units
        MOV     AX,0
        JMP     EXIT1

;
; Media check routine.
;   Returns "not changed" - the virtual diskettes cannot be swapped.
;

MEDIAC: LDS     BX,CS:[PTRSAV]
        MOV     BYTE PTR [BX+IO_MDSTAT],1 ;Media status: 1 = not changed.
        MOV     AX,0
        JMP     EXIT1

;
; Build and return Bios Parameter Block.
;   The PDF-PC uses fixed 360K media; the same BPB is returned for
;   both units.
;

GET_BPB: LDS    BX,CS:[PTRSAV]
        MOV     BYTE PTR [BX+IO_MEDIA],0FDH ;Media byte.
        MOV     WORD PTR [BX+IO_COUNT],OFFSET SECSIZE
        MOV     WORD PTR [BX+IO_COUNT+2],CS
        MOV     AX,0
        JMP     EXIT1

        PAGE
        SUBTTL  MSDOS 2.x Disk I/O drivers.

;
; Disk READ/WRITE functions.
; On entry:
;       AL = Disk I/O driver number
;       AH = Media byte.
;       ES = Disk transfer segment.
;       DI = Disk transfer offset in ES.
;       CX = Number of sectors to transfer
;       DX = Logical starting sector.
;

DSKFNC  DB      0                       ;INT 13H function code.
DSKUNT  DB      0                       ;Unit number.
DSKSEC  DW      0                       ;Current logical sector.

DSK_RED:
        MOV     BL,2                    ;INT 13H function: read.
        JMP     SHORT DSK_COM
DSK_WRV:
DSK_WRT:MOV     BL,3                    ;INT 13H function: write.

;BL = INT 13H function code, AL = unit, CX = sector count, DX = start.
;The function code, unit and current logical sector are kept in memory
;(BX is needed for the INT 13H transfer address, and AX/DX are
;destroyed by the CHS translation and the status return).

DSK_COM:PUSH    BP
        MOV     BP,CX                   ;BP = number of sectors to go.
        MOV     [DSKFNC],BL
        MOV     [DSKUNT],AL
DSK_CO1:MOV     [DSKSEC],DX             ;Save the logical sector number.

        MOV     AX,DX                   ;Translate logical sector to CHS.
        XOR     DX,DX
        MOV     CX,18                   ;sectors per cylinder (2 heads * 9).
        DIV     CX                      ;AX = cylinder, DX = remainder 0..17.
        MOV     CH,AL                   ;CH = cylinder (0..39).
        MOV     AX,DX                   ;AX = remainder.
        MOV     CL,9
        DIV     CL                      ;AL = head, AH = sector-1.
        MOV     DH,AL                   ;DH = head.
        MOV     CL,AH
        INC     CL                      ;CL = sector 1..9.

        MOV     AH,[DSKFNC]             ;INT 13H read or write.
        MOV     AL,1                    ;One sector at a time.
        MOV     DL,[DSKUNT]             ;DL = unit number.
        MOV     BX,DI                   ;ES:BX = transfer address.
        INT     13H
        JC      DSK_ERR

        MOV     DX,[DSKSEC]             ;Next logical sector.
        INC     DX
        ADD     DI,512                  ;Advance transfer address.
        DEC     BP
        JNZ     DSK_CO1
        POP     BP
        MOV     AL,0
        JMP     EXIT                    ;All done.

;
; Disk error routine.  Map the ROM BIOS INT 13H error code in AH onto
; the MSDOS device driver error codes.
;

DSK_ERR:POP     BP
        LDS     BX,CS:[PTRSAV]
        MOV     WORD PTR [BX+IO_COUNT],0
        PUSH    CS
        POP     DS
        MOV     BL,-1
        MOV     BH,14                   ;Lenght of table.
        MOV     SI,OFFSET DERRTAB
DERROR2:INC     BL              ;Increment to next error code.
        LODS    BYTE PTR CS:[SI]
        CMP     AH,AL           ;AH = ROM BIOS error code.
        JZ      DERROR3         ;Got the right error, exit.
        DEC     BH
        JNZ     DERROR2         ;Keep checking table.
        MOV     BL,12           ;Set general type of error.
DERROR3:MOV     AL,BL           ;Now we've got the code.
        JMP     ERR_EXIT

DERRTAB DB      40H             ; 0. Write protect error
        DB      00H             ; 1. Unknown unit.
        DB      80H             ; 2. Not ready error.
        DB      0FFH            ; 3. Unknown command.
        DB      08H             ; 4. CRC error
        DB      00H             ; 5. Bad drive request.
        DB      02H             ; 6. Seek error
        DB      00H             ; 7. Unknown media.
        DB      10H             ; 8. Sector not found
        DB      00H             ; 9. (Not used.)
        DB      20H             ;10. Write fault.
        DB      04H             ;11. Read fault.
        DB      07H             ;12. General type of failure.
        DB      0BH             ;13. Bad ROM BIOS code (map: general).

        PAGE
        SUBTTL  Console character output via ROM BIOS.

;
;  Plain character output through the ROM BIOS teletype entry.
;

OUTCHR: PUSH    AX
        PUSH    BX
        PUSH    CX
        MOV     AH,0EH
        XOR     BH,BH
        MOV     BL,7
        INT     10H
        POP     CX
        POP     BX
        POP     AX
        RET

        PAGE
        SUBTTL  Initalization code and temporary work areas.

;
; RE_INIT:  called by SYSINIT after the DOS has been initialized.
; All registers must be preserved.  Nothing to do on the PDF-PC.
;

RE_INITP PROC FAR
                PUBLIC  RE_INIT
RE_INIT:        RET
RE_INITP ENDP

;
; End of the resident portion of the BIOS module.  Everything at or
; before RESIDENT_END must remain valid for the lifetime of the system.
; (Used as the INIT "break address".)
;

RESIDENT_END LABEL WORD

;
; Temporary work stack - overlayed by MSDOS after SYSINIT relocates.
;

WRKSTK  LABEL   WORD
        DB      100 DUP (?)


HWINIT: XOR     BP,BP
        MOV     SS,BP
        MOV     SP,07C00H       ;Stack below the (still resident) bootstrap.

        PUSH    CS
        POP     ES

        XOR     AX,AX           ;Fetch the segment where the bootstrap
        MOV     DS,AX           ;loaded MSDOS.SYS.
        MOV     AX,DS:[DOSSEGLOC]

        MOV     BX,SEG SYSINIT  ;DS = SYSINIT data segment.
        MOV     DS,BX

ASSUME  DS:SYSINITSEG

        MOV     DS:[CURRENT_DOS_LOCATION],AX
        MOV     AX,MAX_MEM
        MOV     DS:[MEMORY_SIZE],AX
        MOV     AX,CS
        MOV     WORD PTR DS:[DEVICE_LIST+2],AX
        MOV     WORD PTR DS:[DEVICE_LIST],OFFSET DEVSTART
        MOV     AX,CS
        ADD     AX,((OFFSET WRKSTK - OFFSET INIT)+50) /16
        MOV     DS:[FINAL_DOS_LOCATION],AX
        JMP     SYSINIT

DOSSPOT LABEL   WORD

CODE    ENDS

;The SYSINIT module is in its own segment (declared empty here so the
;linker merges it with the real one from SYSINIT.OBJ).  Declared last so
;that our CODE segment is placed first in the image.

SYSINITSEG      SEGMENT WORD PUBLIC 'SYSTEM_INIT'

        EXTRN   SYSINIT:FAR                   ;The entry point of SYSINIT
        EXTRN   CURRENT_DOS_LOCATION:WORD     ;Where the DOS is when SYSINIT called
        EXTRN   FINAL_DOS_LOCATION:WORD       ;Where I want SYSINIT to put the DOS
        EXTRN   DEVICE_LIST:DWORD             ;Pointer to the DEVICE list.
        EXTRN   MEMORY_SIZE:WORD              ;Size in paragraphs of Physical memory.
        EXTRN   DEFAULT_DRIVE:BYTE            ;Default Drive to use when system booted
        EXTRN   BUFFERS:BYTE                  ;Number of default buffers.

SYSINITSEG      ENDS

;A stack segment (unused at runtime - SYSINIT sets its own stack) to keep
;the linker happy.

STACK           SEGMENT PARA STACK 'STACK'
                DB      128 DUP (?)
STACK           ENDS

        END
