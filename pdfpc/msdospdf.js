/*
 * msdospdf.js - PDF-side runtime for the MS-DOS 2.00 PDF-PC.
 * A fork of linuxpdf's pdflinux.js, adapted for an 80x25 text display
 * instead of a 320x200 ASCII-art framebuffer.
 *
 * Expects these globals to exist (concatenation order):
 *   pako            - from pako.min.js
 *   embedded_files  - from files.js (diskA.img, diskB.img)
 *   Module          - filled in below before msdos8086.js runs
 * After the emulator script has run, the C exports are available as
 *   _vm_start, _vm_run, _display_key_event, _machine_reset,
 *   _pdf_get_screen_ptr, _pdf_get_cursor, _pdf_is_screen_dirty,
 *   _pdf_clear_dirty, _pdf_total_instrs
 */

var Module = {};
var Browser = {};
var lines = [];
var timeout_callbacks = {};
var interval_callbacks = {};

/* ---------------------------------------------------------------
 * PDF JS has no window.setTimeout - bridge to app.setTimeOut etc.
 * --------------------------------------------------------------- */
function set_timeout_callback(id) {
  timeout_callbacks[id]();
  delete timeout_callbacks[id];
}
function set_interval_callback(id) {
  interval_callbacks[id]();
}
function safe_script(js) {
  return "try {" + js + "} catch (e) {app.alert(e.stack || e)}";
}
function set_timeout(callback, timeout) {
  var id = Math.random() + "";
  timeout_callbacks[id] = callback;
  app.setTimeOut(safe_script("set_timeout_callback(" + id + ")"), timeout);
}
function set_interval(callback, interval) {
  var id = Math.random() + "";
  interval_callbacks[id] = callback;
  app.setInterval(safe_script("set_interval_callback(" + id + ")"), interval);
}

/* ---------------------------------------------------------------
 * Console output
 * --------------------------------------------------------------- */
var CONSOLE_LINES = 18;
function print_msg(msg) {
  lines.push("" + msg);
  if (lines.length > CONSOLE_LINES)
    lines.shift();
  for (var i = 0; i < lines.length; i++)
    globalThis.getField("console_" + (CONSOLE_LINES - i - 1)).value = lines[i];
}
Module.print = function (msg) { print_msg(msg); };
Module.printErr = function (msg) { print_msg(msg); };

/* ---------------------------------------------------------------
 * Screen renderer: 80x25 CGA text buffer -> 25 text fields
 * --------------------------------------------------------------- */
var SCREEN_W = 80, SCREEN_H = 25;
var cp437_map = {
  0xB0: "#", 0xB1: "#", 0xB2: "#", 0xDB: "#", 0xDF: "=",
  0xBA: "|", 0xB3: "|", 0xC4: "-", 0xC3: "+", 0xB4: "+",
  0xC1: "+", 0xC2: "+", 0xC5: "+", 0xDA: "/", 0xBF: "\\",
  0xC0: "\\", 0xD9: "/", 0xCD: "=", 0xBA: "|",
  0xF9: "|", 0xFA: ".", 0xFE: "#", 0xF8: "'", 0xFB: "+",
  0xE9: "@", 0x9C: "(c)", 0xE4: "$"
};
var prev_rows = new Array(SCREEN_H);
var screen_ptr = 0, have_screen = false;

function render_screen() {
  if (!have_screen) {
    screen_ptr = _pdf_get_screen_ptr();
    if (!screen_ptr) return;
    have_screen = true;
  }
  var cursor = _pdf_get_cursor();
  var cur_row = cursor >> 8, cur_col = cursor & 0xFF;
  for (var y = 0; y < SCREEN_H; y++) {
    var row = "";
    var base = screen_ptr + (y * SCREEN_W * 2);
    for (var x = 0; x < SCREEN_W; x++) {
      var c = HEAPU8[base + x * 2];
      var ch;
      if (c >= 32 && c < 127) ch = String.fromCharCode(c);
      else if (c == 0) ch = " ";
      else ch = cp437_map[c] || "?";
      if (y == cur_row && x == cur_col) ch = "_";   /* text-mode cursor */
      row += ch;
    }
    /* only update fields whose content changed */
    if (prev_rows[y] !== row) {
      globalThis.getField("field_" + y).value = row;
      prev_rows[y] = row;
    }
  }
}

/* ---------------------------------------------------------------
 * Machine driving
 * --------------------------------------------------------------- */
var total_instrs = 0;
var last_updated = null;
var machine_running = false;

function machine_tick() {
  if (!machine_running) return;
  var start = Date.now();
  var n = 0;
  do {
    n += _vm_run(200000);
  } while (Date.now() - start < 40 && n < 4000000);
  total_instrs += n;
  render_screen();
  var now = Date.now();
  if (last_updated !== null && now - last_updated > 1000) {
    var k_ips = Math.round(total_instrs / ((now - last_updated) / 1000) / 1000);
    globalThis.getField("speed_indicator").value =
      "Speed: " + k_ips + " kIPS  (" + Math.round(total_instrs / 1000000) + "M instrs)";
    total_instrs = 0;
    last_updated = now;
  } else if (last_updated === null) {
    last_updated = now;
  }
}

function start() {
  print_msg("msdospdf: starting MS-DOS 2.00 (real 8086 + OEM BIOS +");
  print_msg("MSDOS.SYS kernel + COMMAND.COM, from microsoft/MS-DOS)");
  print_msg("loading floppies A: and B: ...");
  _vm_start();
  print_msg("booting - please wait a few seconds...");
  machine_running = true;
  last_updated = null;
  set_interval(machine_tick, 1);
  render_screen();
}

function machine_reset_js() {
  machine_running = false;
  print_msg("reset: rebooting MS-DOS ...");
  prev_rows = new Array(SCREEN_H);
  _machine_reset();
  machine_running = true;
  last_updated = null;
  total_instrs = 0;
  render_screen();
}

/* ---------------------------------------------------------------
 * Keyboard: scancode translation (same tables as linuxpdf)
 * --------------------------------------------------------------- */
var key_to_input_map = {
  "Esc": 0x01, "1": 0x02, "2": 0x03, "3": 0x04, "4": 0x05, "5": 0x06, "6": 0x07,
  "7": 0x08, "8": 0x09, "9": 0x0a, "0": 0x0b, "-": 0x0c, "=": 0x0d, "Backspace": 0x0e,
  "Tab": 0x0f, "q": 0x10, "w": 0x11, "e": 0x12, "r": 0x13, "t": 0x14, "y": 0x15,
  "u": 0x16, "i": 0x17, "o": 0x18, "p": 0x19, "[": 0x1a, "]": 0x1b, "Enter": 0x1c,
  "Ctrl": 0x1d, "a": 0x1e, "s": 0x1f, "d": 0x20, "f": 0x21, "g": 0x22, "h": 0x23,
  "j": 0x24, "k": 0x25, "l": 0x26, ";": 0x27, "'": 0x28, "`": 0x29, "Shift": 0x2a,
  "\\": 0x2b, "z": 0x2c, "x": 0x2d, "c": 0x2e, "v": 0x2f, "b": 0x30, "n": 0x31,
  "m": 0x32, ",": 0x33, ".": 0x34, "/": 0x35, "RShift": 0x36, "Alt": 0x38, "Space": 0x39,
  "CapsLock": 0x3a, "F1": 0x3b, "F2": 0x3c, "F3": 0x3d, "F4": 0x3e, "F5": 0x3f,
  "F6": 0x40, "F7": 0x41, "F8": 0x42, "F9": 0x43, "F10": 0x44, "F11": 0x57, "F12": 0x58,
  "RCtrl": 97, "RAlt": 100, "Home": 102, "ArrowUp": 103, "PgUp": 104, "ArrowLeft": 105,
  "ArrowRight": 106, "End": 107, "ArrowDown": 108, "PgDn": 109, "Insert": 110,
  "Delete": 111, "ContextMenu": 127
};

var keys_shifted_map = {
  "~": "`", "!": "1", "@": "2", "#": "3", "$": "4", "%": "5", "^": "6",
  "&": "7", "*": "8", "(": "9", ")": "0", "_": "-", "+": "=", 
  "{": "[", "}": "]", "|": "\\", ":": ";", "\"": "'", "<": ",",
  ">": ".", "?": "/"
};

var key_status_map = {};
function setup_keys() {
  for (var key_code of Object.values(key_to_input_map))
    key_status_map[key_code] = false;
}

function key_down(key_code) {
  if (key_status_map[key_code]) return;
  key_status_map[key_code] = true;
  _display_key_event(true, key_code);
}
function key_up(key_code) {
  if (!key_status_map[key_code]) return;
  key_status_map[key_code] = false;
  _display_key_event(false, key_code);
}
function press_input(key_code) {
  key_down(key_code);
  key_up(key_code);
}
function button_down(key_str) {
  if (typeof key_to_input_map[key_str] === "undefined") {
    app.alert("bad key: " + key_str);
    return;
  }
  print_msg("down: " + key_str);
  key_down(key_to_input_map[key_str]);
}
function button_up(key_str) {
  print_msg("up: " + key_str);
  key_up(key_to_input_map[key_str]);
}

var pressed_list = [];
function button_toggle(key_str) {
  if (typeof key_to_input_map[key_str] === "undefined") {
    app.alert("bad key: " + key_str);
    return;
  }
  if (key_status_map[key_to_input_map[key_str]]) {
    pressed_list.splice(pressed_list.indexOf(key_str), 1);
    button_up(key_str);
  } else {
    pressed_list.push(key_str);
    button_down(key_str);
  }
  globalThis.getField("key_status").value = "Held: " + pressed_list.join(", ");
}

function key_pressed(key_str) {
  var key_lower = key_str.toLowerCase();
  var shift_pressed = false;
  if (key_str === " ") {
    key_str = "Space";
  } else if (keys_shifted_map[key_str] || (key_lower != key_str && key_to_input_map[key_lower])) {
    key_str = keys_shifted_map[key_str] || key_lower;
    shift_pressed = true;
  }
  if (typeof key_to_input_map[key_str] === "undefined") {
    print_msg("unmapped key: " + key_str);
    return;
  }
  if (shift_pressed) key_down(key_to_input_map["Shift"]);
  print_msg("pressed: " + key_str);
  press_input(key_to_input_map[key_str]);
  if (shift_pressed) key_up(key_to_input_map["Shift"]);
}

/* keep the hint text in the key input field */
set_interval(function () {
  globalThis.getField("key_input").value = "Type here for keyboard input.";
}, 1000);

/* boot the machine shortly after the PDF opens */
set_timeout(start, 100);
