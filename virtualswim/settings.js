// settings.js -- the wand-settings rules (the viewer's copy of spectral_config.h) and the
// settings panel's edit / send / confirm state, as pure code shared by index.html and the
// Node tests (test_viewer.js).
//
// Rules: any typed value; frequencies on a grid of 0.1 Hz and the ruler on 0.01 s (halves
// round up); the span stays and the centre moves to the nearest tenth that keeps the band
// inside 0..22.05 kHz; refuse only what cannot work or would flash more than 3 times a second.
// SWIM: mode s (spectrum) or w (traditional SWIM), a reference per mic on a 1 mHz grid
// (0 = off, below 22.05 kHz) and a full scale per mic on 0.1 dB (-120..0 dB re a full-scale sine).
(function (root) {
  'use strict';

  const MAX_HZ = 22050, MAX_TENTHS = 220500, MIN_RULER_S = 0.35, MAX_REF_MHZ = 22049999, MIN_SCALE_DB = -120;
  const DEFAULTS = {f0: 2000, span: 3000, n: 1024, bank: 1, hue: 'd', mark: 500, ruler: 1, major: 5,
                    mode: 's', refL: 2000, refR: 0, scaleL: -30, scaleR: -30};   // sconfig::kDefault
  // Round half up on the grid. toFixed(6) first, so a typed 2000.05 (20000.4999… in binary)
  // rounds to 2000.1 as it does on the wand.
  const steps = (v, perUnit) => Math.floor(Number((v * perUnit).toFixed(6)) + 0.5);

  // raw: field -> string or number (as typed). Returns {v, why, typedF0}: v = what the wand
  // would store, why = reasons it would refuse (empty when sendable).
  function canonical(raw) {
    const num = k => typeof raw[k] === 'number' ? raw[k] : String(raw[k] ?? '').trim() === '' ? NaN : Number(raw[k]);
    const f0 = num('f0'), span = num('span'), mark = num('mark'), ruler = num('ruler'), major = num('major');
    const refL = num('refL'), refR = num('refR'), scaleL = num('scaleL'), scaleR = num('scaleR');
    const why = [];
    if (![f0, span, mark, ruler, major, refL, refR, scaleL, scaleR].every(x => Math.abs(x) <= 1e6))
      why.push('fill in every field with a number');
    let c10 = steps(f0, 10);
    const s10 = steps(span, 10);
    if (!(s10 > 0 && s10 <= MAX_TENTHS)) why.push('the span must be above 0 Hz and at most 22.05 kHz');
    else { const lo = Math.floor((s10 + 1) / 2); c10 = Math.min(Math.max(c10, lo), MAX_TENTHS - lo); }
    const v = {f0: c10 / 10, span: s10 / 10, n: Number(raw.n), bank: Number(raw.bank), hue: String(raw.hue),
               mark: steps(mark, 10) / 10, ruler: steps(ruler, 100) / 100, major, mode: String(raw.mode),
               refL: steps(refL, 1000) / 1000, refR: steps(refR, 1000) / 1000,
               scaleL: steps(scaleL, 10) / 10, scaleR: steps(scaleR, 10) / 10};
    if (![256, 512, 1024, 2048].includes(v.n)) why.push('the window must be 256, 512, 1024 or 2048');
    if (!(v.mark >= 0 && v.mark <= MAX_HZ)) why.push('ticks must be 0 (off) to 22.05 kHz');
    if (!(v.ruler === 0 || (v.ruler >= MIN_RULER_S && v.ruler <= 3600)))
      why.push('the ruler must be 0 (off) or at least 0.35 s, so it never flashes more than 3 times a second');
    if (!(Number.isInteger(major) && major >= 0 && major <= 1000)) why.push('"major every" must be a whole number (0 = none)');
    if (!['s', 'w'].includes(v.mode)) why.push('the mode must be spectrum or SWIM');
    if (![v.refL, v.refR].every(f => f >= 0 && f * 1000 <= MAX_REF_MHZ + 1e-6)) why.push('SWIM references must be 0 (off) to 22049.999 Hz');
    if (![v.scaleL, v.scaleR].every(d => d >= MIN_SCALE_DB && d <= 0)) why.push('SWIM full scales must be -120 to 0 dB');
    return {v, why, typedF0: f0};
  }

  // swim: the wand takes the extended line (its cfg reports a mode); older firmware gets the
  // original eight fields, which mean the spectrum.
  const line = (v, swim = false) => `s${v.f0.toFixed(2)} ${v.span.toFixed(2)} ${v.n} ${v.bank} ${v.hue} ${v.mark.toFixed(1)} ` +
    `${v.ruler.toFixed(2)} ${v.major}` + (swim ? ` ${v.mode} ${v.refL.toFixed(3)} ${v.refR.toFixed(3)} ` +
    `${v.scaleL.toFixed(1)} ${v.scaleR.toFixed(1)}` : '') + '\n';
  // settable: the wand takes settings lines. Only firmware with the time ruler (a `flash` field
  // in cfg) does; the older preset firmware would read the digits of a line as column rates.
  // swim: this wand has SWIM mode (its cfg reports one). Without it the SWIM fields are the
  // defaults and are not compared.
  const fromCfg = c => {
    const swim = c.mode !== undefined && Array.isArray(c.ref) && Array.isArray(c.scaleDb);
    return {f0: c.f0, span: c.span, n: c.n, bank: c.bank, hue: c.hue === 'rate' ? 'r' : 'd',
            mark: c.markHz, ruler: c.flash ?? 0, major: c.flashMajor ?? 0, settable: c.flash !== undefined, swim,
            saved: c.saved,   // false: applied but not saved (undefined: older firmware, which saves every send)
            mode: swim && c.mode === 'swim' ? 'w' : 's', refL: swim ? c.ref[0] : DEFAULTS.refL, refR: swim ? c.ref[1] : DEFAULTS.refR,
            scaleL: swim ? c.scaleDb[0] : DEFAULTS.scaleL, scaleR: swim ? c.scaleDb[1] : DEFAULTS.scaleR};
  };
  const same = (a, b) => ['f0', 'span', 'mark', 'ruler'].every(k => Math.abs(a[k] - b[k]) < 0.006) &&
                         ['n', 'bank', 'hue', 'major'].every(k => String(a[k]) === String(b[k])) &&
                         (a.swim === false || b.swim === false ||
                          (['refL', 'refR'].every(k => Math.abs(a[k] - b[k]) < 0.0006) &&
                           ['scaleL', 'scaleR'].every(k => Math.abs(a[k] - b[k]) < 0.06) && a.mode === b.mode));

  // The panel: what the wand last reported, whether the draft has unsent edits, and a send
  // waiting for the wand's echo. A matching echo retires that send; it refills the panel only
  // if nothing was edited since that send, so a late echo never erases a newer draft. After a
  // (re)connect nothing can be sent until this wand's first cfg says it takes settings.
  function makePanel() {
    let wand = null, heard = false, sent = null, edits = 0, editsAtSend = 0, edited = false;
    let revertAt = null;                              // edit count when Revert was sent (null = none pending)
    return {
      edit() { edits++; edited = true; },
      send(v) { sent = v; editsAtSend = edits; },
      refused() { sent = null; },                     // a note from the wand, or the write failed: the draft stays
      connected() { heard = false; sent = null; revertAt = null; },
      disconnected() { heard = false; sent = null; revertAt = null; },
      // Revert: the draft stays until the wand confirms (a cfg with saved: true); edits typed
      // after the click survive even then. A failed write leaves everything as it was.
      revertSent() { revertAt = edits; },
      revertFailed() { revertAt = null; },
      echo(w) {                                       // a cfg from the wand; true = refill the panel
        wand = w; heard = true;
        if (revertAt !== null && w.saved === true) { sent = null; if (edits === revertAt) edited = false; revertAt = null; }
        if (sent && same(w, sent)) { sent = null; if (edits === editsAtSend) edited = false; }
        return !edited;
      },
      get wand() { return wand; },
      // Apply waits for a pending Revert's confirmation (editing stays open): otherwise the
      // echo of the Apply could arrive first and leave the Revert waiting forever.
      canSend: connected => connected && heard && wand.settable && revertAt === null,
      // Save and Revert exist on firmware that reports `saved`; both only matter with unsaved
      // settings. Save stores what the wand runs, so it waits until no draft or unconfirmed
      // Apply could make the fields differ from that; Revert may discard a draft on purpose.
      canSave: connected => connected && heard && wand.saved === false && !edited && !sent && revertAt === null,
      canRevert: connected => connected && heard && wand.saved === false && revertAt === null,
      status(connected) {
        if (!connected) return wand ? 'Not connected: showing the last settings the wand reported.' : 'Connect the wand to change its settings.';
        if (!heard) return 'Connected: waiting for the wand to report its settings…';
        if (!wand.settable) return 'View only: this wand runs the older preset firmware. Flash the current firmware to set it from here.';
        if (revertAt !== null) return 'Revert sent: waiting for the wand…';
        if (sent) return edits > editsAtSend ? 'Sent, then edited: waiting for the wand…' : 'Sent: waiting for the wand to confirm…';
        if (edited) return 'Edited, not applied.';
        if (wand.saved === false) return 'Applied, not saved: at power-up the wand goes back to its saved settings. ' +
                                         'Save on wand keeps these; Revert goes back now.';
        return wand.saved ? 'Matches the wand, and saved.' : 'Matches the wand.';
      },
    };
  }

  const api = {canonical, line, fromCfg, same, makePanel, DEFAULTS, MAX_HZ, MIN_RULER_S};
  if (typeof module !== 'undefined' && module.exports) module.exports = api;
  else root.VSSettings = api;
})(typeof window !== 'undefined' ? window : globalThis);
