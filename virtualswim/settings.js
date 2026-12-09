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

  // Always use the trial-settings command. Only an explicit Save should write EEPROM.
  const line = v => `s${v.f0.toFixed(2)} ${v.span.toFixed(2)} ${v.n} ${v.bank} ${v.hue} ${v.mark.toFixed(1)} ` +
    `${v.ruler.toFixed(2)} ${v.major} ${v.mode} ${v.refL.toFixed(3)} ${v.refR.toFixed(3)} ` +
    `${v.scaleL.toFixed(1)} ${v.scaleR.toFixed(1)}\n`;
  const pair = xs => Array.isArray(xs) && xs.length === 2 && xs.every(Number.isFinite);
  const fromCfg = c => {
    if (!['spectrum', 'swim'].includes(c.mode) || !pair(c.ref) || !pair(c.scaleDb) ||
        typeof c.saved !== 'boolean' || ![c.f0, c.span, c.n, c.markHz, c.flash, c.flashMajor].every(Number.isFinite) ||
        ![0, 1].includes(c.bank) || !['direction', 'rate'].includes(c.hue)) return null;
    return {f0: c.f0, span: c.span, n: c.n, bank: c.bank, hue: c.hue === 'rate' ? 'r' : 'd',
            mark: c.markHz, ruler: c.flash, major: c.flashMajor, saved: c.saved,
            mode: c.mode === 'swim' ? 'w' : 's', refL: c.ref[0], refR: c.ref[1],
            scaleL: c.scaleDb[0], scaleR: c.scaleDb[1]};
  };
  const same = (a, b) => ['f0', 'span', 'mark', 'ruler'].every(k => Math.abs(a[k] - b[k]) < 0.006) &&
                         ['n', 'bank', 'hue', 'major', 'mode'].every(k => a[k] === b[k]) &&
                         ['refL', 'refR'].every(k => Math.abs(a[k] - b[k]) < 0.0006) &&
                         ['scaleL', 'scaleR'].every(k => Math.abs(a[k] - b[k]) < 0.06);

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
        heard = !!w;
        if (!heard) return false;
        wand = w;
        if (revertAt !== null && w.saved === true) { sent = null; if (edits === revertAt) edited = false; revertAt = null; }
        if (sent && same(w, sent)) { sent = null; if (edits === editsAtSend) edited = false; }
        return !edited;
      },
      get wand() { return wand; },
      // Apply waits for a pending Revert's confirmation (editing stays open): otherwise the
      // echo of the Apply could arrive first and leave the Revert waiting forever.
      canSend: connected => connected && heard && revertAt === null,
      // Save and Revert only matter with unsaved
      // settings. Save stores what the wand runs, so it waits until no draft or unconfirmed
      // Apply could make the fields differ from that; Revert may discard a draft on purpose.
      canSave: connected => connected && heard && wand.saved === false && !edited && !sent && revertAt === null,
      canRevert: connected => connected && heard && wand.saved === false && revertAt === null,
      status(connected) {
        if (!connected) return wand ? 'Not connected: showing the last settings the wand reported.' : 'Connect the wand to change its settings.';
        if (!heard) return 'Connected: waiting for the wand to report its settings…';
        if (revertAt !== null) return 'Revert sent: waiting for the wand…';
        if (sent) return edits > editsAtSend ? 'Sent, then edited: waiting for the wand…' : 'Sent: waiting for the wand to confirm…';
        if (edited) return 'Edited, not applied.';
        if (wand.saved === false) return 'Applied, not saved: at power-up the wand goes back to its saved settings. ' +
                                         'Save on wand keeps these; Revert goes back now.';
        return 'Matches the wand, and saved.';
      },
    };
  }

  // The panel's first choice, the kind of analysis: the spectrum with the chirplet bank, the
  // spectrum with the plain STFT, or traditional SWIM. The line keeps mode and bank as two
  // fields; in SWIM the bank keeps its last value (keptBank), so switching back restores it.
  const kindOf = v => v.mode === 'w' ? 'swim' : Number(v.bank) ? 'bank' : 'stft';
  const fromKind = (kind, keptBank) => kind === 'swim' ? {mode: 'w', bank: Number(keptBank) ? 1 : 0}
                                                       : {mode: 's', bank: kind === 'bank' ? 1 : 0};
  // The fields each kind uses (the panel shows only these; the others keep their values and
  // still go out in the line, so switching back restores them). The window serves all three.
  const SPECTRUM = ['kind', 'f0', 'span', 'n', 'hue', 'mark', 'ruler', 'major'];
  const FIELDS = {bank: SPECTRUM, stft: SPECTRUM, swim: ['kind', 'n', 'refL', 'refR', 'scaleL', 'scaleR']};
  // Choices that cannot work, greyed out in the drop-downs: sweep colour needs the chirplets
  // (with the plain STFT every sound would show as steady).
  const disabledOptions = kind => ({hue: kind === 'stft' ? ['r'] : []});

  // The wire format includes inactive settings. Keep valid edits, but an unfinished hidden
  // input must not block Apply or replace that field on the wand.
  function panelValues(raw, wand) {
    const values = Object.assign({}, raw);
    const hidden = [];
    const active = FIELDS[raw.kind];
    const other = raw.kind === 'swim' ? FIELDS.bank : FIELDS.swim;
    for (const key of other) {
      if (active.includes(key)) continue;
      if (canonical({...DEFAULTS, [key]: raw[key]}).why.length) {
        values[key] = (wand || DEFAULTS)[key];
        hidden.push(key);
      }
    }
    return {...canonical(values), hidden};
  }

  const api = {canonical, panelValues, line, fromCfg, same, makePanel, kindOf, fromKind, FIELDS, disabledOptions,
               DEFAULTS, MAX_HZ, MIN_RULER_S};
  if (typeof module !== 'undefined' && module.exports) module.exports = api;
  else root.VSSettings = api;
})(typeof window !== 'undefined' ? window : globalThis);
