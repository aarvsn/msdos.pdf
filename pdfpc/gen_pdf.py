#!/usr/bin/env python3
"""gen_pdf.py - build msdos.pdf: a PDF that boots MS-DOS 2.00.

Fork of linuxpdf's gen_pdf.py (ading2210), adapted for the msdospdf
project: an 80x25 text screen rendered into 25 text fields, an on-page
keyboard, a reset button, a speed indicator and a console log.

Usage: gen_pdf.py compiled.js output.pdf
"""
import sys

from pdfrw import PdfWriter
from pdfrw.objects.pdfname import PdfName
from pdfrw.objects.pdfstring import PdfString
from pdfrw.objects.pdfdict import PdfDict
from pdfrw.objects.pdfarray import PdfArray

def create_script(js):
    action = PdfDict()
    action.S = PdfName.JavaScript
    # pdfrw escapes the string when writing; assign the raw JS like linuxpdf
    action.JS = "try {" + js + "} catch (e) {app.alert(e.stack || e)}"
    return action

def create_page(width, height):
    page = PdfDict()
    page.Type = PdfName.Page
    page.MediaBox = PdfArray([0, 0, width, height])
    page.Resources = PdfDict()
    page.Resources.Font = PdfDict()
    page.Resources.Font.F1 = PdfDict()
    page.Resources.Font.F1.Type = PdfName.Font
    page.Resources.Font.F1.Subtype = PdfName.Type1
    page.Resources.Font.F1.BaseFont = PdfName.Courier
    return page

def create_field(name, x, y, width, height, value="", f_type=PdfName.Tx):
    annotation = PdfDict()
    annotation.Type = PdfName.Annot
    annotation.Subtype = PdfName.Widget
    annotation.FT = f_type
    annotation.Ff = 2                          # read-only
    annotation.Rect = PdfArray([x, y, x + width, y + height])
    annotation.T = PdfString.encode(name)
    annotation.V = PdfString.encode(value)
    annotation.BS = PdfDict()
    annotation.BS.W = 0                        # no border
    appearance = PdfDict()
    appearance.Type = PdfName.XObject
    appearance.SubType = PdfName.Form
    appearance.FormType = 1
    appearance.BBox = PdfArray([0, 0, width, height])
    appearance.Matrix = PdfArray([1.0, 0.0, 0.0, 1.0, 0.0, 0.0])
    annotation.AP = PdfDict()
    annotation.AP.N = appearance
    return annotation

def create_text(x, y, size, txt):
    return f"""
  BT
  /F1 {size} Tf
  {x} {y} Td ({txt}) Tj
  ET
  """

def create_button(name, x, y, width, height, value):
    button = create_field(name, x, y, width, height, f_type=PdfName.Btn)
    button.AA = PdfDict()
    button.Ff = 65536                          # pushbutton flag
    button.MK = PdfDict()
    button.MK.BG = PdfArray([0.90])
    button.MK.CA = PdfString.encode(value)
    return button

def create_keys_row(keys, x, y, width, height, gap):
    buttons = []
    for i, key in enumerate(keys):
        label = key.upper() if len(key) == 1 else key
        button = create_button("button_" + key, x + i * (width + gap),
                               y, width, height, label)
        button.AA.D = create_script(f"button_down('{key}')")
        button.AA.U = create_script(f"button_up('{key}')")
        buttons.append(button)
    return buttons

if __name__ == "__main__":
    with open(sys.argv[1]) as f:
        js = f.read()

    # page geometry: 80-column screen
    PAGE_W, PAGE_H = 712, 680
    SCREEN_ROWS = 25
    ROW_H = 15          # text field height per screen row
    SCREEN_X, SCREEN_W = 16, 680
    SCREEN_TOP = 660    # top of the screen area

    writer = PdfWriter()
    page = create_page(PAGE_W, PAGE_H)
    page.AA = PdfDict()
    page.AA.O = create_script(js)              # run everything on open

    fields = []
    # 25 screen rows; field_0 is the TOP row (higher y)
    for i in range(SCREEN_ROWS):
        y = SCREEN_TOP - (i + 1) * ROW_H
        fields.append(create_field(f"field_{i}", SCREEN_X, y, SCREEN_W, ROW_H, ""))

    # console log, bottom left
    for i in range(18):
        fields.append(create_field(f"console_{i}", 16, 210 + i * 9, 190, 9, ""))

    # status + controls
    fields.append(create_field("speed_indicator", 580, 620, 120, 12, "Loading..."))
    reset_btn = create_button("button_reset", 580, 600, 120, 16, "Reset MS-DOS")
    reset_btn.AA.D = create_script("machine_reset_js()")
    fields.append(reset_btn)
    fields.append(create_field("key_status", 220, 170, 260, 12, "Held:"))
    input_field = create_field("key_input", 500, 170, 196, 12,
                               "Type here for keyboard input.")
    input_field.AA = PdfDict()
    input_field.AA.K = create_script("key_pressed(event.change)")
    fields.append(input_field)

    # on-page keyboard (same layout philosophy as linuxpdf)
    fields.append(create_button("button_Esc2", 220, 148, 24, 16, "Esc"))
    fields[-1].AA.D = create_script("button_down('Esc')")
    fields[-1].AA.U = create_script("button_up('Esc')")
    fields.append(create_button("button_Back", 556, 148, 44, 16, "<---"))
    fields[-1].AA.D = create_script("button_down('Backspace')")
    fields[-1].AA.U = create_script("button_up('Backspace')")
    fields.append(create_button("button_Tab", 220, 128, 28, 16, "Tab"))
    fields[-1].AA.D = create_script("button_down('Tab')")
    fields[-1].AA.U = create_script("button_up('Tab')")
    fields.append(create_button("button_Bksl", 568, 128, 32, 16, "\\\\"))
    fields[-1].AA.D = create_script("button_down('\\\\')")
    fields[-1].AA.U = create_script("button_up('\\\\')")
    fields.append(create_button("button_Caps", 220, 108, 32, 16, "Caps"))
    fields[-1].AA.D = create_script("button_toggle('CapsLock')")
    fields.append(create_button("button_Enter", 548, 108, 52, 16, "Enter"))
    fields[-1].AA.D = create_script("button_down('Enter')")
    fields[-1].AA.U = create_script("button_up('Enter')")

    shift_btn = create_button("button_Shift", 220, 88, 44, 16, "Shift")
    shift_btn.AA.D = create_script("button_toggle('Shift')")
    fields.append(shift_btn)

    fields.append(create_button("button_Space", 300, 68, 174, 16, "Space"))
    fields[-1].AA.D = create_script("button_down('Space')")
    fields[-1].AA.U = create_script("button_up('Space')")

    ctrl_btn = create_button("button_Ctrl", 220, 68, 36, 16, "Ctrl")
    ctrl_btn.AA.D = create_script("button_toggle('Ctrl')")
    fields.append(ctrl_btn)
    alt_btn = create_button("button_Alt", 260, 68, 36, 16, "Alt")
    alt_btn.AA.D = create_script("button_toggle('Alt')")
    fields.append(alt_btn)

    fields += create_keys_row("1234567890-=", 250, 148, 22, 16, 5)
    fields += create_keys_row("qwertyuiop[]", 254, 128, 22, 16, 5)
    fields += create_keys_row("asdfghjkl;'", 258, 108, 22, 16, 5)
    fields += create_keys_row("zxcvbnm,./", 268, 88, 22, 16, 5)
    fields += create_keys_row(["F1", "F2", "F3", "F4", "F5", "F6",
                               "F7", "F8", "F9", "F10", "F11", "F12"],
                              250, 58, 26, 14, 4)
    # navigation cluster
    for key, label, x, y in [("ArrowUp", "^", 652, 88), ("ArrowLeft", "<", 627, 68),
                             ("ArrowDown", "v", 652, 68), ("ArrowRight", ">", 677, 68)]:
        b = create_button("button_" + key, x, y, 20, 16, label)
        b.AA.D = create_script(f"button_down('{key}')")
        b.AA.U = create_script(f"button_up('{key}')")
        fields.append(b)

    page.Contents = PdfDict()
    page.Contents.stream = "\n".join([
        create_text(220, 666, 22, "MS-DOS 2.00 in a PDF"),
        create_text(220, 38, 8, "msdospdf - a fork of linuxpdf. Real 8086 emulator + MS-DOS 2.00 from github.com/microsoft/MS-DOS"),
        create_text(220, 26, 8, "Drive A: system and utilities. Drive B: the MS-DOS 2.0 source code. Try: DIR B:"),
        create_text(220, 14, 8, "Note: JavaScript PDFs only work in Chromium-based browsers."),
        create_text(516, 40, 8, "console"),
    ])

    page.Annots = PdfArray(fields)
    writer.addpage(page)
    writer.write(sys.argv[2])
    print(f"wrote {sys.argv[2]} ({len(js)} bytes of JS embedded)")
