/*
 * pdfpc_lib.js - Emscripten JS library for the MS-DOS PDF-PC.
 * Provides the host-side imports the emulator needs:
 *   pdf_load_file(name, dst, maxlen)  - load an embedded (pako-inflated) file
 *   pdf_time_days() / pdf_time_secs() - wall clock for the DOS clock driver
 *   pdf_console_log(msg, len)         - log to the on-page console fields
 *
 * Written without any Emscripten runtime helpers (no Pointer_stringify /
 * UTF8ToString) so it works across emcc versions.
 */

mergeInto(LibraryManager.library, {
  pdf_load_file: function(name_ptr, dst_ptr, maxlen) {
    var name = "";
    for (var i = 0; HEAPU8[name_ptr + i]; i++)
      name += String.fromCharCode(HEAPU8[name_ptr + i]);
    if (typeof embedded_files === "undefined" ||
        typeof embedded_files[name] === "undefined") {
      return -1;
    }
    var data = embedded_files[name];
    var n = data.length < maxlen ? data.length : maxlen;
    HEAPU8.set(data.subarray(0, n), dst_ptr);
    return n;
  },

  pdf_time_days: function() {
    /* days since 1980-01-01 in local time */
    var epoch = Date.UTC(1980, 0, 1);
    var now = new Date();
    var local = Date.UTC(now.getFullYear(), now.getMonth(), now.getDate());
    return Math.floor((local - epoch) / 86400000) & 0x7FFF;
  },

  pdf_time_secs: function() {
    var now = new Date();
    return now.getHours() * 3600 + now.getMinutes() * 60 + now.getSeconds();
  },

  pdf_console_log: function(msg_ptr, len) {
    if (typeof print_msg === "function") {
      var s = "";
      for (var i = 0; i < len; i++)
        s += String.fromCharCode(HEAPU8[msg_ptr + i]);
      print_msg(s);
    }
  },
});
