// spectral_render.h -- LED colours, shared by the firmware, the stream and the host
// tools (plain C++, no Arduino headers).
//
// Colour rules:
//   brightness = level: b = clip(1 + (dBFS - refDbfs)/rangeDb, 0, 1), shown as b^gamma
//   HUE_DIRECTION: hue = (L-R phase + pi) / 2 pi, so zero phase is cyan. White
//     (no hue) unless BOTH channels clear the floor: no bearing from one mic.
//   HUE_RATE: hue = (rate/kappa0 + 2) / 6 of the winning atom:
//     red -2k0, yellow -k0, green steady, cyan +k0, blue +2k0.
//   Dark LEDs show a dim tick at multiples of markEveryHz.
//   Traditional SWIM (renderSwim): a red dot for L and a blue one for R, see below. A time-ruler mark (timeFlash) lights
//   every other dark LED, over the low-frequency half for a minor mark and the whole strip for a major,
//   so a moving wand draws a ruler into a long exposure.

#pragma once
#include <math.h>
#include <stdint.h>
#include "spectral_dsp.h"
#include "geometry.h"

namespace srender {

enum Hue { HUE_DIRECTION, HUE_RATE };

struct Look {
  float refDbfs;      // full brightness at this level (dB re full-scale sine)
  float rangeDb;      // b = 0 at refDbfs - rangeDb
  int ledMax;         // per-channel cap (0..255): current budget for the power bank
  float gamma;
  float markEveryHz;  // graticule tick spacing (0 = off)
  uint32_t markColor;
  float flashEveryS;  // time ruler: dark LEDs dim white once per this many seconds (0 = off)
  int flashMajor;     // every k-th ruler mark is major (0 = none)
  uint32_t flashColor, majorColor;   // minor and major ruler marks: never brighter than markColor
};
// ledMax 40 with gamma 2.2: an LED first lights at b ~ 0.14, about -48 dBFS.
constexpr Look kDefaultLook = {-12.0f, 42.0f, 40, 2.2f, 500.0f, 0x020202, 0.0f, 0, 0x010101, 0x020202};

inline float floorAmp(const Look& k) { return powf(10.0f, (k.refDbfs - k.rangeDb) / 20.0f); }

inline uint32_t hsv(float h, float s, float v, int ledMax) {   // h in cycles
  h -= floorf(h);
  const float c = v * s, hp = h * 6.0f, x = c * (1.0f - fabsf(fmodf(hp, 2.0f) - 1.0f));
  float r = 0, g = 0, b = 0;
  if (hp < 1) { r = c; g = x; } else if (hp < 2) { r = x; g = c; }
  else if (hp < 3) { g = c; b = x; } else if (hp < 4) { g = x; b = c; }
  else if (hp < 5) { r = x; b = c; } else { r = c; b = x; }
  const float m = v - c;
  auto q = [ledMax](float u) { const long n = lrintf(u * ledMax); return uint32_t(n < 0 ? 0 : n > 255 ? 255 : n); };
  return (q(r + m) << 16) | (q(g + m) << 8) | q(b + m);
}

inline bool lit(const sdsp::LedOut& o, float fa) { return o.bin >= 0 && o.amp >= fa; }
inline bool bothChannels(const sdsp::LedOut& o, float fa) {
  return hypotf(o.zL.re, o.zL.im) >= fa && hypotf(o.zR.re, o.zR.im) >= fa;
}

// The 36 LED colours (0xRRGGBB, each channel 0..ledMax) for the analyzer's last frame.
inline void render(const sdsp::Analyzer& an, Hue hue, const Look& k, uint32_t out[sdsp::NUM_LEDS]) {
  const float fa = floorAmp(k), pitch = an.settings().spanHz / (sdsp::NUM_LEDS - 1);
  for (int m = 0; m < sdsp::NUM_LEDS; ++m) {
    const sdsp::LedOut& o = an.led[m];
    out[m] = 0;
    if (lit(o, fa)) {
      const float b = fminf(fmaxf(1.0f + (20.0f * log10f(o.amp) - k.refDbfs) / k.rangeDb, 0.0f), 1.0f);
      const float v = powf(b, k.gamma);
      if (hue == HUE_RATE)
        out[m] = hsv((lrintf(an.atomKappa(o.atom) / an.kappa0()) + 2.0f) / 6.0f, 1.0f, v, k.ledMax);
      else
        out[m] = hsv(float((an.lrPhase(m) + M_PI) / sdsp::kTwoPi), bothChannels(o, fa) ? 1.0f : 0.0f, v, k.ledMax);
    } else if (k.markEveryHz > 0) {
      const float fm = an.ledFreq(m);
      if (floorf((fm - 0.5f * pitch) / k.markEveryHz) != floorf((fm + 0.5f * pitch) / k.markEveryHz))
        out[m] = k.markColor;
    }
  }
}

// Traditional SWIM: each mic's lock-in output is a dot whose position is the signed in-phase
// part, zero midway between LEDs 17 and 18 and +-scale at the strip's ends (clipped there). The
// dot's light is split linearly between the two nearest LEDs, so its total light stays the
// same between them (a camera adds light linearly). L is red and R blue; where both dots fall,
// the LED shows both (magenta). A channel that is off gives no light. No ticks or ruler.
inline float swimPosition(float inPhase, float scaleAmp) {
  const float half = 0.5f * (sdsp::NUM_LEDS - 1);
  return fminf(fmaxf(half * (1.0f + inPhase / scaleAmp), 0.0f), float(sdsp::NUM_LEDS - 1));
}
inline void renderSwim(const sdsp::Cpx z[2], const bool on[2], const float scaleAmp[2], const Look& k,
                       uint32_t out[sdsp::NUM_LEDS]) {
  float r[sdsp::NUM_LEDS] = {0}, b[sdsp::NUM_LEDS] = {0};
  for (int ch = 0; ch < 2; ++ch) {
    if (!on[ch]) continue;
    float* w = ch == 0 ? r : b;
    const float p = swimPosition(z[ch].re, scaleAmp[ch]);
    const int m = int(floorf(p));
    const float f = p - m;
    w[m] += 1.0f - f;
    if (m + 1 < sdsp::NUM_LEDS) w[m + 1] += f;
  }
  auto q = [&k](float u) { const long n = lrintf(u * k.ledMax); return uint32_t(n < 0 ? 0 : n > 255 ? 255 : n); };
  for (int m = 0; m < sdsp::NUM_LEDS; ++m) out[m] = (q(r[m]) << 16) | q(b[m]);
}

// Ruler mark, a dotted line like a ruler's ticks: a minor mark lights every other dark LED in
// the low-frequency half (LEDs 0-17: at most 9 of 36), a major one every other dark LED along the whole strip
// (at most 18). Lit LEDs and graticule ticks keep their colour. Faint on purpose: on the wand,
// 10 and 30 per channel over the whole strip were too bright (Arnav, Dec 7); length, not
// brightness, tells a major from a minor.
inline void timeFlash(const Look& k, uint32_t out[sdsp::NUM_LEDS], bool major) {
  const int end = major ? sdsp::NUM_LEDS : sdsp::NUM_LEDS / 2;
  for (int m = 0; m < end; m += 2)
    if (out[m] == 0) out[m] = major ? k.majorColor : k.flashColor;
}

}  // namespace srender
