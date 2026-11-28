#!/usr/bin/env node
/* headless_pdf.js - run the JS extracted from msdos.pdf in a mocked PDF
 * environment, drive the machine, and check the screen shows MS-DOS booted
 * to the A> prompt. Also types a few commands. */
const fs = require('fs');

const js = fs.readFileSync(process.argv[2] || '/tmp/extracted.js', 'latin1');

/* ---- mock the PDF JS API ---- */
const fields = {};
function getField(name) {
  if (!fields[name]) fields[name] = { name, value: "" };
  return fields[name];
}
const timeouts = [], intervals = [];
const vm = require('vm');
const app = {
  alert: (m) => console.log("[alert]", String(m).slice(0, 400)),
  setTimeOut: (cb, ms) => { timeouts.push({ cb, ms }); return timeouts.length; },
  setInterval: (cb, ms) => { intervals.push({ cb, ms }); return intervals.length; },
};
const fire = (entry) => {
  if (typeof entry.cb === 'function') entry.cb();
  else vm.runInNewContext(entry.cb, sandbox);   // PDF passes JS source strings
};
const globalThis2 = { getField };
Object.defineProperty(globalThis, 'globalThis2', { value: globalThis2 });

/* run the PDF's open-action JS inside a sandbox where:
 *   app, globalThis.getField, Date.now exist */
const sandbox = {
  app,
  getField,
  Date,
  Math,
  console: { log: () => {} },
  Uint8Array, ArrayBuffer, Int8Array, Uint16Array, Int16Array, Int32Array,
  Float32Array, Float64Array, String, Number, Boolean, Object, Array, JSON,
  Error, isNaN, parseInt, parseFloat, RegExp, TypeError, Symbol, Map, Set,
};
sandbox.globalThis = sandbox;

require('vm').runInNewContext(js, sandbox, { timeout: 120000 });

/* helpers */
const run = (ms) => {
  const t0 = Date.now();
  while (Date.now() - t0 < ms) {
    for (const it of intervals) fire(it);
  }
};
const screen = () => {
  const rows = [];
  for (let i = 0; i < 25; i++) rows.push((fields['field_' + i] || {}).value || '');
  return rows;
};
const type = (s) => {
  for (const ch of s) {
    let key = ch, shift = false;
    const shifted = { '~':'`','!':'1','@':'2','#':'3','$':'4','%':'5','^':'6','&':'7',
      '*':'8','(':'9',')':'0','_':'-','+':'=','{':'[','}':']','|':'\\',':':';','"':"'",
      '<':',','>':'.','?':'/' };
    if (ch === ' ') key = 'Space';
    else if (shifted[ch]) { key = shifted[ch]; shift = true; }
    else if (ch === '\n' || ch === '\r') key = 'Enter';
    else key = ch.toLowerCase();
    // find the scancode from the sandbox's map
    const map = sandbox.key_to_input_map;
    if (map[key] === undefined) { console.log('no scancode for', JSON.stringify(key)); continue; }
    const sc = map[key];
    if (shift) sandbox._display_key_event(true, map['Shift']);
    sandbox._display_key_event(true, sc);
    sandbox._display_key_event(false, sc);
    if (shift) sandbox._display_key_event(false, map['Shift']);
    run(60);
  }
};

/* let the scheduled start() fire */
for (const t of timeouts) fire(t);
run(15000); // boot for up to 15s of wall time

let scr = screen();
console.log('=== screen after boot ===');
for (let i = 6; i < 25; i++) console.log(scr[i]);
const booted = scr.some(r => r.includes('A>'));
console.log('BOOTED:', booted);
console.log('speed field:', fields['speed_indicator'].value);

if (booted) {
  type('dir\r');
  run(3000);
  scr = screen();
  console.log('=== screen after dir ===');
  for (const r of scr) if (r.trim()) console.log(r);
}

const ok = booted && screen().some(r => r.toUpperCase().includes('COMMAND') && r.includes('COM'));
console.log(ok ? 'PDF-TEST-PASS' : 'PDF-TEST-FAIL');
process.exit(ok ? 0 : 1);
