// spectral_config.h -- the wand's settings, set from virtualSWIM and kept in EEPROM
// (plain C++: the host tests parse and check it too).
//
// Serial command, one line, in either of two forms:
//   s<centre Hz> <span Hz> <N> <bank 0/1> <colour d/r> <tick Hz> <ruler s> <major every>
//     e.g. "s2000 3000 1024 1 d 500 1 5\n" (the spectrum defaults). This original form keeps
//     its meaning: it selects the spectrum and leaves the stored SWIM settings alone.
//   the same eight fields, then <mode s|w> <L ref Hz> <R ref Hz> <L scale dB> <R scale dB>
//     e.g. "s2000 3000 512 1 d 500 1 5 w 2000 0 -30 -30\n". Mode s = spectrum, w = traditional
//     SWIM: each mic's lock-in at its reference (0 = off) moves a dot along the strip, and the
//     in-phase part reaches the strip's end at the scale (dB re a full-scale sine).
//   The wand quantizes and clamps it, applies it and sends a fresh cfg line; a line it refuses
//   changes nothing. The extended form is not stored: 'S' saves the live settings to EEPROM
//   and 'R' goes back to the saved ones, so trial values (a reference trim) can be discarded.
//   The original form, sent by older virtualSWIM pages without a Save button (and the recovery
//   command to type in a terminal), takes its SWIM fields from the SAVED settings, saves at once
//   and becomes live: it ends any unsaved trial, and never stores a trial reference.
// Only values that are unsafe or cannot work are refused (see valid()); the rest is the
// operator's choice, and the viewer warns about odd ones.
#pragma once
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

namespace sconfig {

struct Config {
  float centerHz;     // LED 0 = centre - span/2, LED 35 = centre + span/2
  float spanHz;
  int32_t n;          // window: 256, 512, 1024 or 2048 samples
  int32_t bank;       // 1 = chirplet bank, 0 = plain STFT
  int32_t rate;       // colour: 0 = L-R phase (direction), 1 = sweep rate
  float markHz;       // dim tick every markHz on dark LEDs (0 = off)
  float rulerS;       // time ruler: a minor mark every rulerS seconds of audio (0 = off)
  int32_t majorEvery; // every k-th mark is a major one, the whole strip (0 = none)
  int32_t swim;       // display: 0 = spectrum, 1 = traditional SWIM
  int32_t refMilliHz[2];   // SWIM reference for L and R, millihertz (0 = that dot is off)
  float scaleDb[2];   // SWIM: in-phase level that reaches the strip's end, dB re full-scale sine
};
constexpr Config kDefault = {2000.0f, 3000.0f, 1024, 1, 0, 500.0f, 1.0f, 5, 0, {2000000, 0}, {-30.0f, -30.0f}};

constexpr float kMaxHz = 22050.0f;   // Nyquist at the Teensy 4's 44.1 kHz
// Photosensitivity guard for the ruler (WCAG 2.3.1: at most three flashes in any second).
// Marks closer than this are never drawn, so any four marks span at least
// 3 x 0.35 s - one hop (23 ms at N = 2048) > 1 s. A conservative limit for this marker only,
// not a safety rating of the wand.
constexpr float kMinRulerS = 0.35f;

// Accepted values sit on a fixed grid, so storing, echoing and re-sending them changes
// nothing: frequencies in tenths of a hertz, the ruler period in hundredths of a second
// (the cfg line prints enough digits). Halves round up, as in the viewer (settings.js).
constexpr long kMaxTenths = 220500;                     // kMaxHz in tenths
inline long steps(float v, float perUnit) { return long(floorf(v * perUnit + 0.5f)); }

// Arnav's rule for the band: keep the span, move the centre so the band fits 0..kMaxHz.
// In tenths, so the moved centre is on the grid too: the smallest tenth >= span/2, the
// largest <= kMaxHz - span/2.
inline long clampCentre(long c10, long s10) {
  const long lo = (s10 + 1) / 2, hi = kMaxTenths - lo;
  return c10 < lo ? lo : c10 > hi ? hi : c10;
}

constexpr int32_t kMaxRefMilliHz = 22049999;            // below Nyquist
constexpr float kMinScaleDb = -120.0f;

inline bool valid(const Config& c) {
  const bool fin = isfinite(c.centerHz) && isfinite(c.spanHz) && isfinite(c.markHz) && isfinite(c.rulerS) &&
                   isfinite(c.scaleDb[0]) && isfinite(c.scaleDb[1]);
  for (int ch = 0; ch < 2; ++ch)
    if (c.refMilliHz[ch] < 0 || c.refMilliHz[ch] > kMaxRefMilliHz || c.scaleDb[ch] < kMinScaleDb || c.scaleDb[ch] > 0)
      return false;
  const bool nOk = c.n == 256 || c.n == 512 || c.n == 1024 || c.n == 2048;   // FFT sizes the wand has
  return fin && nOk && c.spanHz > 0 && c.spanHz <= kMaxHz &&
         c.centerHz - c.spanHz / 2 >= -0.05f && c.centerHz + c.spanHz / 2 <= kMaxHz + 0.05f &&
         (c.bank == 0 || c.bank == 1) && (c.rate == 0 || c.rate == 1) &&
         c.markHz >= 0 && c.markHz <= kMaxHz &&
         (c.rulerS == 0 || (c.rulerS >= kMinRulerS && c.rulerS <= 3600)) &&
         c.majorEvery >= 0 && c.majorEvery <= 1000 && (c.swim == 0 || c.swim == 1);
}

// Parses the text after 's'. *out holds the current settings: the original eight-field form
// keeps its SWIM fields and selects the spectrum. Returns false (and leaves *out alone) unless
// the line is complete and valid after rounding to the grid and moving the centre.
inline bool parse(const char* s, Config* out, bool* extended = nullptr) {
  Config c = *out; char hue = 0, mode = 0; int n = 0, bank = 0, major = 0, used = 0, more = 0;
  float f0 = 0, span = 0, mark = 0, ruler = 0, scl[2] = {0, 0};
  double ref[2] = {0, 0};
  if (sscanf(s, " %f %f %d %d %c %f %f %d %n", &f0, &span, &n, &bank, &hue, &mark, &ruler, &major, &used) != 8 ||
      (hue != 'd' && hue != 'r'))
    return false;
  if (extended) *extended = false;
  if (s[used] == '\0') {
    c.swim = 0;
  } else {
    if (sscanf(s + used, " %c %lf %lf %f %f %n", &mode, &ref[0], &ref[1], &scl[0], &scl[1], &more) != 5 ||
        s[used + more] != '\0' || (mode != 's' && mode != 'w'))
      return false;
    for (int ch = 0; ch < 2; ++ch) {
      if (!(ref[ch] >= 0 && ref[ch] <= 1e6 && fabsf(scl[ch]) <= 1e6f)) return false;   // also NaN
      c.refMilliHz[ch] = int32_t(floor(ref[ch] * 1000 + 0.5 + 1e-6));   // 1 mHz grid; a typed half rounds up
      c.scaleDb[ch] = steps(scl[ch], 10) / 10.0f;                // 0.1 dB grid
    }
    c.swim = mode == 'w';
    if (extended) *extended = true;
  }
  // NaN, infinities and absurd sizes go before any rounding (it would hide a NaN).
  if (!(fabsf(f0) <= 1e6f && fabsf(span) <= 1e6f && fabsf(mark) <= 1e6f && fabsf(ruler) <= 1e6f)) return false;
  long c10 = steps(f0, 10), s10 = steps(span, 10);
  if (s10 > 0 && s10 <= kMaxTenths) c10 = clampCentre(c10, s10);
  c.centerHz = c10 / 10.0f; c.spanHz = s10 / 10.0f;
  c.markHz = steps(mark, 10) / 10.0f; c.rulerS = steps(ruler, 100) / 100.0f;
  c.n = n; c.bank = bank; c.rate = hue == 'r'; c.majorEvery = major;
  if (!valid(c)) return false;
  *out = c;
  return true;
}

inline bool sameBand(const Config& a, const Config& b) {       // what the spectrum analysis uses
  return a.centerHz == b.centerHz && a.spanHz == b.spanHz && a.bank == b.bank;
}
inline bool sameRefs(const Config& a, const Config& b) {       // what the SWIM lock-ins use
  return a.refMilliHz[0] == b.refMilliHz[0] && a.refMilliHz[1] == b.refMilliHz[1];
}
// Fields whose change restarts the measurement: the mode, the window, and the active mode's
// own fields. Editing the inactive mode's fields keeps the running measurement (a reference in
// spectrum mode, the band or bank in SWIM); they take effect on the next mode switch. The
// viewer's decoder applies the same rule to audio continuity (test tables in both suites).
inline bool sameAnalysis(const Config& a, const Config& b) {
  return a.swim == b.swim && a.n == b.n && (a.swim ? sameRefs(a, b) : sameBand(a, b));
}
inline bool same(const Config& a, const Config& b) {      // every stored field
  return sameAnalysis(a, b) && sameBand(a, b) && sameRefs(a, b) && a.rate == b.rate && a.markHz == b.markHz && a.rulerS == b.rulerS &&
         a.majorEvery == b.majorEvery && a.scaleDb[0] == b.scaleDb[0] && a.scaleDb[1] == b.scaleDb[1];
}

// EEPROM record: a bad magic, version or checksum means "use the defaults" (so does a record
// from an older layout, and a save interrupted by a power cut).
struct Stored { uint32_t magic, version; Config c; uint32_t sum; };
constexpr uint32_t kMagic = 0x4D495753, kVersion = 3;   // "SWIM"; v2 major ruler marks, v3 SWIM mode
inline uint32_t checksum(const Config& c) {
  const uint8_t* p = reinterpret_cast<const uint8_t*>(&c);
  uint32_t h = 2166136261u;                               // FNV-1a
  for (unsigned i = 0; i < sizeof c; ++i) h = (h ^ p[i]) * 16777619u;
  return h;
}
inline Stored pack(const Config& c) { return {kMagic, kVersion, c, checksum(c)}; }
inline Config unpack(const Stored& s) {
  return s.magic == kMagic && s.version == kVersion && s.sum == checksum(s.c) && valid(s.c) ? s.c : kDefault;
}

// The live settings (the latest applied or requested) and the saved ones (what a power-up
// loads). Pure, so the host tests drive the same command path with counting stubs.
// store(c) writes EEPROM and returns true if audio was lost meanwhile; apply(c, lost) applies
// and acknowledges with a fresh cfg (a restart if lost).
struct Settings {
  Config live = kDefault, saved = kDefault;
  bool isSaved() const { return same(live, saved); }
  template <class Store, class Apply>
  bool line(const char* text, Store store, Apply apply) {   // false: refused, nothing changes
    Config c = live; bool extended = false;
    if (!parse(text, &c, &extended)) return false;
    bool lost = false;
    if (!extended) {                    // original form: over the SAVED SWIM fields, saved at once
      c = saved; parse(text, &c);
      if (!same(c, saved)) { lost = store(c); saved = c; }
    }
    live = c;
    apply(c, lost);
    return true;
  }
  template <class Store, class Apply>
  void save(Store store, Apply apply) {                     // 'S': writes only if anything differs
    bool lost = false;
    if (!isSaved()) { lost = store(live); saved = live; }
    apply(live, lost);
  }
  template <class Apply>
  void revert(Apply apply) { live = saved; apply(live, false); }   // 'R': back to the saved settings
};

// The time ruler. Marks sit on the audio-sample grid (multiples of `period` samples since
// boot). A mark is drawn from the first frame centred at or after it, for `len` samples; a
// mark less than `minGap` samples after the previous drawn one is skipped (after a settings
// change), and a mark whose first frame was skipped by an overrun jump is never replayed.
// The mark index wraps with the 32-bit sample counter (about 27 h at 44.1 kHz).
struct Ruler {
  struct Out { int drive; int onset; uint32_t at; };   // drive/onset: 0 none, 1 minor, 2 major; at = mark sample
  Out step(uint32_t centre, uint32_t hop, uint32_t period, int majorEvery, uint32_t len, uint32_t minGap) {
    Out o{0, 0, 0};
    if (period) {
      const uint32_t tick = centre - centre % period;
      if (centre % period < hop && (!any || tick - last >= minGap)) {
        any = true; last = tick; until = tick + len;
        kind = majorEvery > 0 && (centre / period) % uint32_t(majorEvery) == 0 ? 2 : 1;
        o.onset = kind; o.at = tick;
      }
    }
    if (any && int32_t(until - centre) > 0) o.drive = kind;
    return o;
  }
 private:
  bool any = false;
  uint32_t last = 0, until = 0;
  int kind = 0;
};

// Frames 's' lines out of the serial byte stream. feed() returns Command for an ordinary
// one-character command, Busy inside a settings line, Line when a whole line is ready (text()),
// and Overlong at the end of a line that did not fit: that whole line is discarded, so its
// tail is never read as one-character commands.
class LineReader {
 public:
  enum Result { Command, Busy, Line, Overlong };
  Result feed(int c) {
    if (state_ == Idle) {
      if (c != 's') return Command;
      state_ = In; len_ = 0;
      return Busy;
    }
    if (c == '\n' || c == '\r') {
      const bool over = state_ == Skip;
      state_ = Idle; buf_[len_] = 0;
      return over ? Overlong : Line;
    }
    if (state_ == In && len_ < kMax - 1) buf_[len_++] = char(c);
    else state_ = Skip;
    return Busy;
  }
  const char* text() const { return buf_; }
 private:
  static constexpr int kMax = 128;   // the longest line virtualSWIM sends is about 90
  enum { Idle, In, Skip } state_ = Idle;
  char buf_[kMax] = {0};
  int len_ = 0;
};

}  // namespace sconfig
