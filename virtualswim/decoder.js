// decoder.js -- virtualSWIM stream decoder (format v1), shared by live input,
// replay and the Node tests. One JSON object per line; anything else (the
// firmware's CSV log lines, status text) is ignored.
//
//   const d = new VSDecoder();
//   for (const ev of d.feed(line)) ...   // events: cfg, frame, gap, reset, note
(function (root) {
  'use strict';

  const NUM_LEDS = 36;

  // LED channel value (0..ledMax, linear light after the LED gamma) -> screen value
  // (0..255, gamma-encoded), so a column on screen looks like the LED does.
  function makeScreenLut(cfg) {
    const lut = new Uint8ClampedArray(256);
    const max = cfg.ledMax || 255, g = cfg.gamma || 1;
    for (let v = 0; v < 256; v++) lut[v] = Math.round(255 * Math.pow(Math.min(v / max, 1), 1 / g));
    return lut;
  }

  function parseRgb(hex) {
    if (typeof hex !== 'string' || hex.length !== 6 * NUM_LEDS) return null;
    const out = new Uint8Array(3 * NUM_LEDS);
    for (let i = 0; i < 3 * NUM_LEDS; i++) {
      const b = parseInt(hex.substr(2 * i, 2), 16);
      if (Number.isNaN(b)) return null;
      out[i] = b;
    }
    return out;
  }

  // A configuration is used only if everything the drawing relies on is sane; otherwise
  // frames are dropped until the next good cfg line (a truncated or foreign capture).
  function validCfg(o) {
    const fin = x => typeof x === 'number' && Number.isFinite(x);
    const pair = a => Array.isArray(a) && a.length === 2 && a.every(fin);
    if (o.mode === 'swim' && !(pair(o.ref) && pair(o.scaleDb))) return false;
    return o.v === 1 && fin(o.fs) && o.fs > 0 && Number.isInteger(o.n) && [256, 512, 1024, 2048].includes(o.n) &&
      Number.isInteger(o.hop) && o.hop > 0 && Number.isInteger(o.every ?? 1) && (o.every ?? 1) >= 1 && (o.every ?? 1) <= 9 &&
      Array.isArray(o.ledHz) && o.ledHz.length === NUM_LEDS && o.ledHz.every(fin);
  }

  class VSDecoder {
    constructor() { this.reset(); }
    reset() {
      this.cfg = null;        // active configuration
      this.cfgId = 0;         // increments on every cfg line
      this.lastQ = null;      // last frame number under the current configuration (gap check)
      this.lastS = null;      // last column time seen
      this.lastEnd = null;    // audio sample where the last column's coverage ends (null = no continuity)
      this.missingS = 0;      // seconds of audio with no column (transport drops and wand overruns)
      this.topQ = null;       // highest frame number seen: the wand's counter only restarts on reboot
      this.frames = 0; this.dropped = 0; this.bad = 0;
    }
    // Returns a list of events for one line of input.
    feed(line) {
      const ev = [];
      line = String(line).trim();
      if (!line || line[0] !== '{') return ev;
      let o;
      try { o = JSON.parse(line); } catch (e) { this.bad++; return ev; }
      if (o.t === 'cfg') {
        if (!validCfg(o)) {
          this.cfg = null; this.lastQ = null; this.lastEnd = null;   // frames wait for a usable cfg
          ev.push({type: 'note', text: o.v !== 1 ? `Unsupported stream version ${o.v}` : 'Ignoring an invalid configuration line'});
          return ev;
        }
        const prev = this.cfg;
        const mark = typeof o.mark === 'string' && o.mark.length === 6 ? parseInt(o.mark, 16) : null;
        this.cfg = Object.assign({every: 1}, o, {id: ++this.cfgId, lut: makeScreenLut(o),
          markRgb: mark === null ? null : [mark >> 16, (mark >> 8) & 255, mark & 255]});
        this.lastQ = null;    // sequence continuity restarts with a new configuration
        // Audio continuity survives a column-rate or display-only change (colour, ticks, ruler,
        // the inactive mode's fields); a new preset, window, mode or active-mode field (band and
        // bank in spectrum, the references in SWIM) starts on fresh audio, so the space before
        // it is not "missing". The wand restarts on the same rule (sconfig::sameAnalysis).
        const swim = o.mode === 'swim', active = swim ? [] : ['bank', 'f0', 'span'];
        const sameAnalysis = prev && ['preset', 'n', 'hop', 'fs', 'mode', ...active].every(k => prev[k] === o[k]) &&
                             (!swim || String(prev.ref) === String(o.ref));
        if (!sameAnalysis) this.lastEnd = null;
        ev.push({type: 'cfg', cfg: this.cfg});
      } else if (o.t === 'f') {
        if (!this.cfg) { this.bad++; return ev; }    // a frame needs its configuration
        const rgb = parseRgb(o.rgb);
        if (!rgb) { this.bad++; return ev; }
        if (this.topQ !== null && o.q < this.topQ) {     // frame counter went back: the wand rebooted
          ev.push({type: 'reset'});
          this.lastQ = null; this.lastEnd = null;
        }
        this.topQ = o.q;
        const step = this.cfg.every;                     // analysis frames per column
        let missing = 0;                                  // columns lost in transit (frame counter)
        if (this.lastQ !== null && o.q > this.lastQ + step) {
          missing = Math.max(0, Math.round((o.q - this.lastQ) / step) - 1);
          this.dropped += missing;
        }
        // The drawing trusts audio time: any stretch no column covers is a gap, whatever its cause.
        const halfW = this.cfg.hop * step / 2, start = o.s - halfW;
        if (this.lastEnd !== null && start - this.lastEnd > this.cfg.hop / 2) {
          const seconds = (start - this.lastEnd) / this.cfg.fs;
          this.missingS += seconds;
          ev.push({type: 'gap', fromS: this.lastEnd, toS: start, missing, seconds});
        }
        this.lastQ = o.q; this.lastS = o.s; this.lastEnd = o.s + halfW; this.frames++;
        ev.push({type: 'frame', frame: {
          q: o.q, s: o.s, t: o.s / this.cfg.fs, preset: o.p, ind: !!o.ind, rgb,
          tm: Array.isArray(o.tm) && o.tm.length === 2 && Number.isFinite(o.tm[0]) ? {s: o.tm[0], major: o.tm[1] === 2} : null,
          db: o.db || [], ph: o.ph || [], k: o.k || [], cfg: this.cfg,
          // SWIM columns: [L, R], each [in-phase, quadrature] / full scale, or null (reference off)
          sw: Array.isArray(o.sw) && o.sw.length === 2 ? o.sw.map(z => Array.isArray(z) && z.length === 2 && z.every(Number.isFinite) ? z : null) : null}});
      } else if (o.t === 'note') {
        ev.push({type: 'note', text: String(o.text || '')});
      }
      return ev;
    }
  }

  // Same colour rules as spectral_render.h, for legends (hue in cycles, s, v in 0..1).
  function hsvToRgb(h, s, v) {
    h -= Math.floor(h);
    const c = v * s, hp = h * 6, x = c * (1 - Math.abs((hp % 2) - 1));
    let r = 0, g = 0, b = 0;
    if (hp < 1) { r = c; g = x; } else if (hp < 2) { r = x; g = c; }
    else if (hp < 3) { g = c; b = x; } else if (hp < 4) { g = x; b = c; }
    else if (hp < 5) { r = x; b = c; } else { r = c; b = x; }
    const m = v - c;
    return [r + m, g + m, b + m].map(u => Math.round(255 * u));
  }

  const api = {VSDecoder, validCfg, parseRgb, makeScreenLut, hsvToRgb, NUM_LEDS};
  if (typeof module !== 'undefined' && module.exports) module.exports = api;
  else root.VS = api;
})(typeof window !== 'undefined' ? window : globalThis);
