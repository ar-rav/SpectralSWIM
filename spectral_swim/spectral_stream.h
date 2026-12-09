// spectral_stream.h -- the virtualSWIM stream, shared by the firmware, the host
// fixture and the host tests, so all three run the same code (plain C++).
//
// Format v1, one JSON object per line (anything else on the port is ignored):
//   {"t":"cfg",...}  on stream start and on any change: preset (0 = settings from
//                    virtualSWIM), hue mode, window, every (analysis frames per column),
//                    ledHz[36], brightness settings, tick spacing and colour, flash
//                    (time-ruler period, s, 0 = off), flashMajor (every k-th mark major),
//                    geometry; from the wand (not the fixture) also mode ("spectrum" or "swim"),
//                    ref (SWIM references L and R, Hz, 0 = off), scaleDb (SWIM full scale) and
//                    saved (false: the live settings differ from those a power-up loads)
//   {"t":"f",...}    one column = `every` analysis frames, each LED holding its
//                    strongest frame (short sounds are never skipped): q (number of the
//                    column's last frame; a jump of more than `every` = dropped columns),
//                    s (audio sample index of the column centre), p (preset), ind
//                    (old firmware: preset indicator showing), tm (time ruler: tm[0] is the
//                    scheduled tick in device audio samples since boot, tm[1] 1 minor / 2
//                    major; this column holds the first eligible analysis frame for that
//                    tick, whose centre follows the tick by less than one hop, and the LEDs
//                    light later still: half a window plus processing). rgb are the
//                    analysis colours, without the ruler's white, rgb (36 x RRGGBB as on the LEDs),
//                    db (dBFS), ph (L-R degrees, null = no bearing), k (atom/k0)
//   SWIM mode sends the same column record without tm, db, ph and k: rgb holds the dots
//   (per LED and colour the brightest frame of the column, so a moving dot leaves its path, as
//   in a photo), and sw holds each mic's mean in-phase and quadrature part over the column in
//   units of its full scale ([L, R], each [i, q], +-1 = the strip's end; null = reference off).
#pragma once
#include <stdarg.h>
#include <stdio.h>
#include <algorithm>
#include "spectral_render.h"
#include "spectral_config.h"

namespace sstream {

using sdsp::NUM_LEDS;
constexpr int kMaxLine = 1200;   // longest line is about 750 characters

// After a preset change the first frame is scheduled to END n samples after `now`,
// so it holds only new audio and its centre (now + n/2) comes after every earlier
// centre (all <= now). Streamed column times therefore always increase.
inline uint32_t frameEndAfterChange(uint32_t now, int n) { return now + uint32_t(n); }

// Peak hold over the frames of one column: per LED the loudest frame wins, its colour
// and numbers together. The column centre is midway between its first and last frame.
struct Hold {
  sdsp::LedOut led[NUM_LEDS];
  uint32_t rgb[NUM_LEDS];
  bool ind = false;
  int count = 0;
  uint32_t first = 0, last = 0;   // frame centres, audio samples
  int tmKind = 0; uint32_t tmS = 0;   // ruler mark starting in this column (kept whichever frame wins)
  void add(const sdsp::Analyzer& an, const uint32_t frameRgb[], bool indicator, uint32_t centre,
           int markKind = 0, uint32_t markS = 0) {
    if (count == 0) { first = centre; ind = false; tmKind = 0; }
    if (markKind) { tmKind = markKind; tmS = markS; }   // one per column: the ruler period exceeds a column
    last = centre;
    for (int m = 0; m < NUM_LEDS; ++m)
      if (count == 0 || an.led[m].amp > led[m].amp) { led[m] = an.led[m]; rgb[m] = frameRgb[m]; }
    ind = ind || indicator;
    ++count;
  }
  uint32_t centre() const { return first + (last - first) / 2; }
  // Traditional SWIM: z = each mic's lock-in output, scale = its full-scale amplitude.
  float sw[2][2] = {};
  bool swOn[2] = {};
  void addSwim(const uint32_t frameRgb[], const sdsp::Cpx z[2], const bool on[2], const float scale[2],
               uint32_t centre) {
    if (count == 0) { first = centre; ind = false; tmKind = 0; }
    last = centre;
    for (int m = 0; m < NUM_LEDS; ++m) {
      if (count == 0) { rgb[m] = frameRgb[m]; continue; }
      uint32_t v = 0;
      for (int sh = 0; sh <= 16; sh += 8) v |= std::max((rgb[m] >> sh) & 255u, (frameRgb[m] >> sh) & 255u) << sh;
      rgb[m] = v;
    }
    for (int ch = 0; ch < 2; ++ch) {
      swOn[ch] = on[ch];
      if (count == 0) sw[ch][0] = sw[ch][1] = 0;
      if (on[ch]) { sw[ch][0] += z[ch].re / scale[ch]; sw[ch][1] += z[ch].im / scale[ch]; }
    }
    ++count;
  }
};

// Bounded appender: after any overflow len() is -1 and nothing more is written.
class Line {
 public:
  Line(char* buf, int cap) : b_(buf), cap_(cap) {}
  void put(const char* fmt, ...) {
    if (n_ < 0) return;
    va_list ap; va_start(ap, fmt);
    const int k = vsnprintf(b_ + n_, cap_ - n_, fmt, ap);
    va_end(ap);
    n_ = (k < 0 || n_ + k >= cap_) ? -1 : n_ + k;
  }
  int len() const { return n_; }
 private:
  char* b_; int cap_, n_ = 0;
};

inline int formatConfig(char* buf, int cap, const char* src, int preset1, srender::Hue hue, int every,
                        const sdsp::Analyzer& an, const srender::Look& k, const sconfig::Config* set = nullptr,
                        const sconfig::Config* saved = nullptr) {
  const auto& s = an.settings();
  Line o(buf, cap);
  o.put("{\"t\":\"cfg\",\"v\":1,\"src\":\"%s\",\"preset\":%d,\"hue\":\"%s\",\"fs\":%.3f,\"n\":%d,"
        "\"hop\":%d,\"every\":%d,\"bank\":%d,\"kappa0\":%.1f,\"f0\":%.2f,\"span\":%.2f,\"ledHz\":[",
        src, preset1, hue == srender::HUE_RATE ? "rate" : "direction", s.fs, s.n, s.n / 2, every,
        int(s.bank), an.kappa0(), s.centerHz, s.spanHz);
  for (int m = 0; m < NUM_LEDS; ++m) o.put("%s%.1f", m ? "," : "", an.ledFreq(m));
  o.put("]");
  if (set) o.put(",\"mode\":\"%s\",\"ref\":[%.3f,%.3f],\"scaleDb\":[%.1f,%.1f]", set->swim ? "swim" : "spectrum",
                 set->refMilliHz[0] / 1000.0, set->refMilliHz[1] / 1000.0, set->scaleDb[0], set->scaleDb[1]);
  if (set && saved) o.put(",\"saved\":%s", sconfig::same(*set, *saved) ? "true" : "false");
  o.put(",\"ledMax\":%d,\"gamma\":%.2f,\"refDb\":%.1f,\"rangeDb\":%.1f,\"floorDb\":%.1f,\"markHz\":%.1f,"
        "\"mark\":\"%06lx\",\"flash\":%.2f,\"flashMajor\":%d,\"d\":%.4f,\"c\":%.1f,\"baseline\":\"%s\",\"build\":\"%s\"}\n",
        k.ledMax, k.gamma, k.refDbfs, k.rangeDb, k.refDbfs - k.rangeDb, k.markEveryHz,
        (unsigned long)k.markColor, k.flashEveryS, k.flashMajor, geom::MIC_SPACING_M, geom::SPEED_OF_SOUND, geom::BASELINE, geom::BUILD);
  return o.len();
}

// One column line from a held block; q = number of its last analysis frame.
inline int formatColumn(char* buf, int cap, uint32_t q, int preset1, const Hold& h,
                        const sdsp::Analyzer& an, const srender::Look& k) {
  const float fa = srender::floorAmp(k);
  Line o(buf, cap);
  o.put("{\"t\":\"f\",\"q\":%lu,\"s\":%lu,\"p\":%d,%s", (unsigned long)q,
        (unsigned long)h.centre(), preset1, h.ind ? "\"ind\":1," : "");
  if (h.tmKind) o.put("\"tm\":[%lu,%d],", (unsigned long)h.tmS, h.tmKind);
  o.put("\"rgb\":\"");
  for (int m = 0; m < NUM_LEDS; ++m) o.put("%06lx", (unsigned long)h.rgb[m]);
  o.put("\",\"db\":[");
  for (int m = 0; m < NUM_LEDS; ++m) {
    const char* sep = m ? "," : "";
    if (srender::lit(h.led[m], fa)) o.put("%s%ld", sep, lrintf(20.0f * log10f(h.led[m].amp)));
    else o.put("%snull", sep);
  }
  o.put("],\"ph\":[");
  for (int m = 0; m < NUM_LEDS; ++m) {
    const char* sep = m ? "," : "";
    if (srender::lit(h.led[m], fa) && srender::bothChannels(h.led[m], fa))
      o.put("%s%ld", sep, lrintf(sdsp::lrPhase(h.led[m]) * 57.29578f));
    else o.put("%snull", sep);
  }
  o.put("],\"k\":[");
  for (int m = 0; m < NUM_LEDS; ++m) o.put("%s%ld", m ? "," : "", lrintf(an.atomKappa(h.led[m].atom) / an.kappa0()));
  o.put("]}\n");
  return o.len();
}

// One SWIM column line from a held block (Hold::addSwim); q = number of its last frame.
inline int formatSwimColumn(char* buf, int cap, uint32_t q, int preset1, const Hold& h) {
  Line o(buf, cap);
  o.put("{\"t\":\"f\",\"q\":%lu,\"s\":%lu,\"p\":%d,\"rgb\":\"", (unsigned long)q, (unsigned long)h.centre(), preset1);
  for (int m = 0; m < NUM_LEDS; ++m) o.put("%06lx", (unsigned long)h.rgb[m]);
  o.put("\",\"sw\":[");
  for (int ch = 0; ch < 2; ++ch) {
    if (!h.swOn[ch]) { o.put("%snull", ch ? "," : ""); continue; }
    o.put("%s[%.3f,%.3f]", ch ? "," : "", h.sw[ch][0] / h.count, h.sw[ch][1] / h.count);
  }
  o.put("]}\n");
  return o.len();
}

// The audio ring: 16-bit stereo blocks in (the firmware's StereoTap writes one per audio
// interrupt; an absent channel is written as zeros and counted), float frames out. Pure, so
// the host tests feed it blocks on the same 128-sample grid.
template <uint32_t SIZE, int BLOCK>
struct Ring {
  static_assert((SIZE & (SIZE - 1)) == 0 && SIZE % BLOCK == 0, "a power of two, in whole blocks");
  static constexpr uint32_t RING = SIZE;
  int16_t L[SIZE], R[SIZE];
  volatile uint32_t count = 0;     // samples written since start (wraps)
  volatile uint32_t missing = 0;   // blocks with a channel absent
  void write(const int16_t* l, const int16_t* r) {
    const uint32_t base = count & (SIZE - 1);
    for (int i = 0; i < BLOCK; ++i) { L[base + i] = l ? l[i] : 0; R[base + i] = r ? r[i] : 0; }
    if (!l || !r) missing = missing + 1;
    count = count + BLOCK;
  }
  // Samples start .. start+n-1, scaled to +-1 (full-scale sine = amplitude 1).
  void frame(uint32_t start, int n, float* fl, float* fr) const {
    for (int i = 0; i < n; ++i) {
      const uint32_t k = (start + uint32_t(i)) & (SIZE - 1);
      fl[i] = L[k] * (1.0f / 32768.0f);
      fr[i] = R[k] * (1.0f / 32768.0f);
    }
  }
};

// The firmware's frame scheduler, pure so the host tests can drive it. avail = samples
// written so far, nextEnd = where the next frame should end. If the frame is not complete
// yet, wait; if the reader fell so far behind that the ring may already overwrite the
// frame (less than `guard` samples of headroom), jump to the newest audio instead.
struct NextFrame { bool ready, jumped; uint32_t end; };
inline NextFrame nextFrame(uint32_t avail, uint32_t nextEnd, uint32_t n, uint32_t ring, uint32_t guard) {
  if (int32_t(avail - nextEnd) < 0) return {false, false, nextEnd};
  if (avail - nextEnd > ring - n - guard) return {true, true, avail};
  return {true, false, nextEnd};
}

// Collects analysis frames into columns and writes whole lines to a Port, never
// waiting on it. A Port provides room() (bytes it can take without blocking; < 0 when
// nobody is listening) and write(buf, len). Without room for whole lines the column
// is dropped and counted; q keeps counting, so the viewer shows the gap.
class Streamer {
 public:
  bool on = false;
  int every = 1;                      // analysis frames per column, 1..9
  const sconfig::Config* settings = nullptr;   // the wand's settings, for cfg (none in the fixture)
  const sconfig::Config* saved = nullptr;      // what a power-up loads, for cfg's "saved"
  uint32_t sent = 0, dropped = 0;
  void restart() { cfgDue = true; hold.count = 0; }   // after a settings change or stream start
  // Display-only edits apply at a column start. With the stream off there are no columns, so
  // they apply at once (a half-built column from before 'x' must not hold them back).
  bool atColumnStart() const { return !on || hold.count == 0; }
  void stop() { on = false; hold.count = 0; }          // 'x': the half-built column is dropped
  void setEvery(int e) { nextEvery = e; }             // from the next column on: no frame is lost
  // The scheduler skipped audio: a column must never span the hole, so the frames held so
  // far are dropped. The viewer then sees the hole as audio time no column covers.
  void dropHold() { hold.count = 0; }
  template <class Port>
  void push(Port& port, const char* src, int preset1, srender::Hue hue, const sdsp::Analyzer& an,
            const srender::Look& k, const uint32_t rgb[], bool indicator, uint32_t centre, uint32_t frameNo,
            int markKind = 0, uint32_t markS = 0) {
    if (!on) return;
    if (nextEvery && hold.count == 0) { every = nextEvery; nextEvery = 0; cfgDue = true; }
    hold.add(an, rgb, indicator, centre, markKind, markS);
    if (hold.count < every) return;
    send(port, src, preset1, hue, an, k, frameNo, false);   // uses the hold, so it is cleared after
    hold.count = 0;
  }
  // Traditional SWIM: the same columns, holding the dots (an = the idle analyzer, for cfg only).
  template <class Port>
  void pushSwim(Port& port, const char* src, int preset1, srender::Hue hue, const sdsp::Analyzer& an,
                const srender::Look& k, const uint32_t rgb[], const sdsp::Cpx z[2], const bool chOn[2],
                const float scale[2], uint32_t centre, uint32_t frameNo) {
    if (!on) return;
    if (nextEvery && hold.count == 0) { every = nextEvery; nextEvery = 0; cfgDue = true; }
    hold.addSwim(rgb, z, chOn, scale, centre);
    if (hold.count < every) return;
    send(port, src, preset1, hue, an, k, frameNo, true);
    hold.count = 0;
  }
 private:
  template <class Port>
  void send(Port& port, const char* src, int preset1, srender::Hue hue, const sdsp::Analyzer& an,
            const srender::Look& k, uint32_t frameNo, bool swim) {
    if (port.room() < kMaxLine * (cfgDue ? 2 : 1)) { dropped++; return; }
    if (cfgDue) {
      const int len = formatConfig(buf, sizeof buf, src, preset1, hue, every, an, k, settings, saved);
      if (len > 0) port.write(buf, len);
      cfgDue = false;
    }
    const int len = swim ? formatSwimColumn(buf, sizeof buf, frameNo, preset1, hold)
                         : formatColumn(buf, sizeof buf, frameNo, preset1, hold, an, k);
    if (len > 0) { port.write(buf, len); sent++; }
  }
  Hold hold;
  bool cfgDue = true;
  int nextEvery = 0;                  // requested rate, 0 = none pending
  char buf[kMaxLine];
};

}  // namespace sstream
