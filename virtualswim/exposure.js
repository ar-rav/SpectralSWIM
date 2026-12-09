// exposure.js -- traditional-SWIM long exposure from a camera, as a pure function
// (tested in Node by test_viewer.js; the camera glue lives in index.html).
//
// A real SWIM photo keeps, at every pixel, the light the LEDs left there while the
// wand moved. Here each camera frame does the same: a pixel brighter than `thr`
// (max of R, G, B) replaces the held pixel if it is at least as bright, colour and all;
// everything else fades by `decay` per frame, so the picture is a rolling exposure of the
// chosen window. acc: Float32Array (RGBA, 0..255), px: camera RGBA bytes.
(function (root) {
  'use strict';
  function accumulate(acc, px, decay, thr) {
    for (let i = 0; i < px.length; i += 4) {
      const r = px[i], g = px[i + 1], b = px[i + 2], v = Math.max(r, g, b);
      const held = decay * Math.max(acc[i], acc[i + 1], acc[i + 2]);
      if (v >= thr && v >= held) { acc[i] = r; acc[i + 1] = g; acc[i + 2] = b; }   // brighter light wins, whole pixel
      else { acc[i] *= decay; acc[i + 1] *= decay; acc[i + 2] *= decay; }
      acc[i + 3] = 255;
    }
  }
  // Decay per frame so that a mark fades to 5 % after `windowSec`.
  const decayFor = (dtSec, windowSec) => Math.exp(Math.log(0.05) * dtSec / windowSec);
  // Seconds since the previous tick (0 on the first, and after reset): real elapsed time,
  // so a mark fades on schedule even when frames arrive late or the tab was hidden.
  function makeClock() {
    let last = null;
    return {
      tick(t) { const dt = last === null ? 0 : (t - last) / 1000; last = t; return dt; },
      reset() { last = null; },
    };
  }
  const api = {accumulate, decayFor, makeClock};
  if (typeof module !== 'undefined' && module.exports) module.exports = api;
  else root.VSExposure = api;
})(typeof window !== 'undefined' ? window : globalThis);
