// Host tests for spectral_dsp.h (same code as the firmware).
// Build:  g++ -O2 -std=c++17 -I../spectral_swim host_sim.cpp -o host_sim
// Run:    ./host_sim test            -> unit checks, exit code 0 on pass
//         ./host_sim log N rate theta [offsetDeg] > k<rate>.log
//                                    -> simulated stereo firmware log (triangle chirp,
//                                       source at theta degrees, noise) for the scripts;
//                                       offsetDeg adds a fixed L-R mic phase mismatch
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>
#include "spectral_dsp.h"
#include "geometry.h"
#include <string>
#include "spectral_stream.h"
#include "spectral_config.h"
using namespace sdsp;

static const float FS = 44100.0f;   // Teensy 4 AUDIO_SAMPLE_RATE_EXACT (Teensyduino 1.62, read from the device)
static Analyzer an;
static int fails = 0;
#define CHECK(cond, ...) do { if (!(cond)) { ++fails; printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); } \
                              else { printf("ok:   "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static float wrapPi(float a) { while (a > M_PI) a -= 2 * M_PI; while (a <= -M_PI) a += 2 * M_PI; return a; }

static Settings baseSettings(int n, bool stereo) {
  Settings s{};
  s.fs = FS; s.n = n; s.centerHz = 2000; s.spanHz = 3000;
  s.bank = true; s.stereo = stereo; s.floorAmp = 1e-4f;
  return s;
}

static void testFft() {
  Fft f; f.init();
  const int n = 512;
  std::vector<Cpx> x(n), X(n);
  std::mt19937 g(1); std::normal_distribution<float> d;
  for (auto& v : x) v = {d(g), d(g)};
  X = x; f.run(X.data(), n);
  double err = 0;
  for (int k = 0; k < n; ++k) {
    double re = 0, im = 0;
    for (int i = 0; i < n; ++i) {
      const double a = -kTwoPi * double(k) * i / n;
      re += x[i].re * cos(a) - x[i].im * sin(a);
      im += x[i].re * sin(a) + x[i].im * cos(a);
    }
    err = fmax(err, hypot(re - X[k].re, im - X[k].im));
  }
  CHECK(err < 1e-3, "FFT matches direct DFT (max err %.2e)", err);
}

// Matched atom on an exact bin: amplitude and centre phase recovered, for
// stationary, +kappa0 (direct FFT) and -2kappa0 (conjugate-mirror trick).
static void testAtoms() {
  for (int n : {512, 1024, 2048}) {
    an.configure(baseSettings(n, false));
    const int k = int(lrintf(1800.0f * n / FS));
    const float f = an.binFreq(k), A = 0.3f, th = 0.7f;
    for (int a : {0, 1, 4}) {
      const float kap = an.atomKappa(a);
      std::vector<float> x(n);
      for (int i = 0; i < n; ++i) {
        const double t = (i - n / 2) / double(FS);
        x[i] = A * cos(kTwoPi * f * t + M_PI * kap * t * t + th);
      }
      an.analyze(x.data(), nullptr);
      // find LED containing bin k
      int m = int(lrintf((f - (2000 - 1500)) / (3000.0f / 35)));
      const LedOut& o = an.led[m];
      const float amp = hypotf(o.zL.re, o.zL.im), ph = atan2f(o.zL.im, o.zL.re);
      CHECK(o.atom == a && o.bin == k && fabsf(amp - A) < 0.003f && fabsf(wrapPi(ph - th)) < 0.01f,
            "N=%d atom %d (kappa=%.0f Hz/s): picked atom %d, |Z|=%.4f (0.3), phase=%.4f (0.7)",
            n, a, kap, o.atom, amp, ph);
    }
  }
}

// Peak amplitude from the band-wide peak search is interpolated: a tone half a
// bin off the grid must still read its true amplitude (raw max bin: -1.2 dB).
static void testPeakAmplitude() {
  for (int n : {512, 1024, 2048}) {
    Settings s = baseSettings(n, false); s.bank = false;
    an.configure(s);
    const float f = (int(lrintf(2000.0f * n / FS)) + 0.5f) * FS / n, A = 0.25f;
    std::vector<float> x(n);
    for (int i = 0; i < n; ++i) x[i] = A * cos(kTwoPi * f * (i - n / 2) / FS);
    an.analyze(x.data(), nullptr);
    const float errDb = 20 * log10f(an.stat.amp / A);
    CHECK(fabsf(errDb) < 0.05f && fabsf(an.stat.freqHz - f) < 0.01f * FS / n,
          "N=%d half-bin tone: peak amp error %.3f dB, freq %.2f Hz (%.2f)", n, errDb, an.stat.freqHz, f);
  }
}

// The formulas quoted in the paper, against the running code:
//   kappa0 = 1/(2 pi sigma_s^2); STFT peak loss (1+beta^2)^(-1/4), beta = kappa/kappa0;
//   bank gain = max_a rho((kappa - kappa_a)/kappa0) / rho(kappa/kappa0).
static double rho(double beta) { return pow(1 + beta * beta, -0.25); }
static std::vector<float> chirp(int n, double f, double kappa) {
  std::vector<float> x(n);
  for (int i = 0; i < n; ++i) { const double t = (i - n / 2) / double(FS); x[i] = float(0.3 * cos(kTwoPi * f * t + M_PI * kappa * t * t)); }
  return x;
}
static void testTheory() {
  for (int n : {512, 1024, 2048}) {
    an.configure(baseSettings(n, false));
    const double sig = n / 6.0 / FS, k0 = 1 / (kTwoPi * sig * sig);
    CHECK(fabs(an.kappa0() / k0 - 1) < 1e-5, "N=%d kappa0 %.1f Hz/s = 1/(2 pi sigma_s^2) %.1f", n, an.kappa0(), k0);
  }
  const int n = 1024;
  an.configure(baseSettings(n, false));
  const double f = an.binFreq(int(lrint(2000.0 * n / FS)));   // a tone exactly on a bin
  double lossErr = 0, gainErr = 0;
  for (double k : {0.0, 5000.0, 10000.0, 15000.0, 20000.0, 26000.0, 30000.0, 40000.0}) {
    Settings s = baseSettings(n, false); an.configure(s);
    auto x = chirp(n, f, k);
    an.analyze(x.data(), nullptr);
    const double k0 = an.kappa0(), stft = an.stat.amp;
    lossErr = fmax(lossErr, fabs(20 * log10(stft / 0.3) - 20 * log10(rho(k / k0))));
    s.bank = true; an.configure(s); an.analyze(x.data(), nullptr);
    double best = 0;
    for (int a = 0; a < MAX_ATOMS; ++a) best = fmax(best, rho((k - an.atomKappa(a)) / k0));
    gainErr = fmax(gainErr, fabs(20 * log10(an.best.amp / an.stat.amp) - 20 * log10(best / rho(k / k0))));
  }
  CHECK(lossErr < 0.05, "STFT loss curve (1+beta^2)^(-1/4): max error %.3f dB over 0-40 kHz/s", lossErr);
  CHECK(gainErr < 0.05, "bank gain over STFT vs theory: max error %.3f dB over 0-40 kHz/s", gainErr);
}

// ---------------------------------------------------------------- stereo phase suite
// Convention under test: forward transform with exp(-j 2 pi f t), centre-referenced;
// dphi = arg(Z_L conj(Z_R)); R delayed by tau relative to L  =>  dphi = wrap(+2 pi f tau).
// For a sweep s(t) = cos(2 pi (f0 t + kappa t^2 / 2)) with R = s(t - tau), the L-R phase
// at the frame centre (t = 0) is 2 pi (f0 tau - kappa tau^2 / 2): an independent expectation.
struct StereoCase { const char* name; int n; bool bank; double f0, kappa, tau, gainR; bool swap; };
static void runStereoCase(const StereoCase& c) {
  Settings s = baseSettings(c.n, true); s.bank = c.bank; s.floorAmp = 1e-3f;
  an.configure(s);
  std::vector<float> L(c.n), R(c.n);
  for (int i = 0; i < c.n; ++i) {
    const double t = (i - c.n / 2) / double(FS), tr = t - c.tau;
    const float a = float(0.2 * cos(kTwoPi * (c.f0 * t + 0.5 * c.kappa * t * t) + 0.4));
    const float b = float(0.2 * c.gainR * cos(kTwoPi * (c.f0 * tr + 0.5 * c.kappa * tr * tr) + 0.4));
    L[i] = c.swap ? b : a; R[i] = c.swap ? a : b;
  }
  an.analyze(L.data(), R.data());
  int m = 0; for (int i = 1; i < NUM_LEDS; ++i) if (an.led[i].amp > an.led[m].amp) m = i;
  double expect = kTwoPi * (c.f0 * c.tau - 0.5 * c.kappa * c.tau * c.tau);
  if (c.swap) expect = -expect;
  const float got = an.lrPhase(m), err = wrapPi(float(got - expect));
  CHECK(fabsf(err) < 0.5f * float(M_PI) / 180.0f,
        "%-34s LED %2d atom %+.0f k0: L-R %+8.3f deg, expected %+8.3f deg (err %.3f)", c.name, m,
        an.atomKappa(an.led[m].atom) / an.kappa0(), got * 57.29578f, wrapPi(float(expect)) * 57.29578f,
        err * 57.29578f);
}
static void testStereoSuite() {
  const double d = geom::MIC_SPACING_M, cs = geom::SPEED_OF_SOUND, te = d / cs;   // endfire delay
  const double halfBin = 0.5 * FS / 1024;
  const StereoCase cases[] = {
    {"identical channels",                  1024, true,  2000, 0, 0, 1, false},
    {"2 kHz, R delayed 62.5 us (+45)",      1024, true,  2000, 0, 62.5e-6, 1, false},
    {"2 kHz, 35 mm endfire, L end",         1024, true,  2000, 0, te, 1, false},
    {"2 kHz, 35 mm endfire, R end",         1024, true,  2000, 0, -te, 1, false},
    {"channels swapped (sign flips)",       1024, true,  2000, 0, te, 1, true},
    {"unequal amplitude (R x0.3)",          1024, true,  2000, 0, te, 0.3, false},
    {"off-bin tone (+half bin)",            1024, true,  2000 + halfBin, 0, te, 1, false},
    {"plain STFT path",                     1024, false, 2000, 0, te, 1, false},
    {"rising sweep +10 kHz/s (+k0 atom)",   1024, true,  2000, 10000, te, 1, false},
    {"falling sweep -10 kHz/s (-k0, mirror)",1024, true, 2000, -10000, te, 1, false},
    {"rising sweep +20 kHz/s (+2k0)",       1024, true,  2000, 20000, te, 1, false},
    {"falling sweep -20 kHz/s (-2k0, mirror)",1024, true, 2000, -20000, te, 1, false},
    {"falling sweep, N = 2048 bank",        2048, true,  2000, -5000, te, 1, false},
    {"wrap +179 deg (maths; 35 mm max 73.5)",1024, true,  2000, 0, 179.0 / 360 / 2000, 1, false},
    {"wrap -179 deg (maths; 35 mm max 73.5)",1024, true,  2000, 0, -179.0 / 360 / 2000, 1, false},
    {"wrap: true +181 reads -179",          1024, true,  2000, 0, 181.0 / 360 / 2000, 1, false},
  };
  for (const auto& c : cases) runStereoCase(c);
  // The falling sweeps must actually exercise the mirrored (-kappa) branch.
  {
    Settings s = baseSettings(1024, true); an.configure(s);
    std::vector<float> L(1024), R(1024);
    for (int i = 0; i < 1024; ++i) { const double t = (i - 512) / double(FS);
      L[i] = R[i] = float(0.2 * cos(kTwoPi * (2000 * t - 0.5 * 20000 * t * t))); }
    an.analyze(L.data(), R.data());
    int m = 0; for (int i = 1; i < NUM_LEDS; ++i) if (an.led[i].amp > an.led[m].amp) m = i;
    CHECK(an.atomKappa(an.led[m].atom) < 0, "falling sweep selects a negative-rate atom (%.0f Hz/s)",
          an.atomKappa(an.led[m].atom));
  }
  // A silent channel must fail the firmware's both-channels test (LED goes white).
  {
    Settings s = baseSettings(1024, true); s.floorAmp = 1e-3f; an.configure(s);
    std::vector<float> L(1024), R(1024, 0.0f);
    for (int i = 0; i < 1024; ++i) L[i] = float(0.2 * cos(kTwoPi * 2000 * (i - 512) / FS));
    an.analyze(L.data(), R.data());
    int m = 0; for (int i = 1; i < NUM_LEDS; ++i) if (an.led[i].amp > an.led[m].amp) m = i;
    const float aL = hypotf(an.led[m].zL.re, an.led[m].zL.im), aR = hypotf(an.led[m].zR.re, an.led[m].zR.im);
    CHECK(aL >= s.floorAmp && aR < s.floorAmp, "silent R: |Z_L| %.4f >= floor, |Z_R| %.2g < floor -> no hue",
          aL, aR);
  }
}

// Stream peak hold: a column of 4 frames keeps, per LED, the loudest frame, and the
// column centre is midway between its first and last frame. A one-frame blip survives.
static void testHold() {
  const int n = 1024;
  an.configure(baseSettings(n, true));
  sstream::Hold h;
  uint32_t rgb[NUM_LEDS];
  for (int f = 0; f < 4; ++f) {
    std::vector<float> L(n), R(n);
    const float a = f == 2 ? 0.3f : 0.01f;            // frame 2 is the loud one
    for (int i = 0; i < n; ++i) L[i] = R[i] = a * float(cos(kTwoPi * 2000 * (i - n / 2) / FS));
    an.analyze(L.data(), R.data());
    srender::render(an, srender::HUE_DIRECTION, srender::kDefaultLook, rgb);
    h.add(an, rgb, false, uint32_t(1000 + f * n / 2));
  }
  int m = 0; for (int i = 1; i < NUM_LEDS; ++i) if (h.led[i].amp > h.led[m].amp) m = i;
  char buf[sstream::kMaxLine];
  const int len = sstream::formatColumn(buf, sizeof buf, 99, 1, h, an, srender::kDefaultLook);
  CHECK(h.led[m].amp > 0.2f && len > 0 && strstr(buf, "\"s\":1768,") != nullptr,
        "hold keeps the loud frame (|Z| %.3f vs 0.01 quiet) and centres the column at sample 1768 (%d-char line)", h.led[m].amp, len);
}

// The firmware's stream path end to end: frames every hop through sstream::Streamer at
// 4 frames per column, with a preset change from 1024 to 2048 samples part-way (the
// firmware's own scheduling rule), then a switch to 2 frames per column requested in the
// middle of a column. Every column must be stamped at the midpoint of its first and last
// frame, stamps must keep increasing, and no frame may be lost at the rate switch.
struct CapturePort {
  std::string out;
  int room() { return 1 << 20; }
  void write(const char* b, int n) { out.append(b, n); }
};
static void testStreamPath() {
  sstream::Streamer st; st.on = true; st.every = 4; st.restart();
  CapturePort port;
  std::vector<uint32_t> expect, group;
  int n = 1024;
  an.configure(baseSettings(n, true));
  std::vector<float> x(2048);
  for (int i = 0; i < 2048; ++i) x[i] = float(0.1 * cos(kTwoPi * 2000 * i / FS));
  uint32_t end = 5000, rgb[NUM_LEDS];
  size_t want = 4, nextWant = 0;
  for (uint32_t frame = 0; frame < 60; ++frame) {
    if (frame == 30) {                                // button press 100 samples after the last frame
      const uint32_t now = end - n / 2 + 100;
      n = 2048; an.configure(baseSettings(n, true)); st.restart(); group.clear();
      end = sstream::frameEndAfterChange(now, n);
    }
    if (frame == 44) { st.setEvery(2); nextWant = 2; }   // viewer asks for 2 with 2 of 4 frames held
    an.analyze(x.data(), x.data());
    srender::render(an, srender::HUE_DIRECTION, srender::kDefaultLook, rgb);
    const uint32_t centre = end - n / 2;
    if (group.empty() && nextWant) { want = nextWant; nextWant = 0; }
    group.push_back(centre);
    if (group.size() == want) { expect.push_back(group.front() + (group.back() - group.front()) / 2); group.clear(); }
    st.push(port, "test", frame < 30 ? 1 : 4, srender::HUE_DIRECTION, an, srender::kDefaultLook, rgb, false, centre, frame);
    end += n / 2;
  }
  std::vector<uint32_t> got;
  for (size_t p = port.out.find("{\"t\":\"f\""); p != std::string::npos; p = port.out.find("{\"t\":\"f\"", p + 1))
    got.push_back(uint32_t(strtoul(port.out.c_str() + port.out.find("\"s\":", p) + 4, nullptr, 10)));
  bool increasing = true;
  for (size_t i = 1; i < got.size(); ++i) increasing = increasing && got[i] > got[i - 1];
  const bool rateCfg = port.out.find("\"every\":2,") != std::string::npos;
  CHECK(got == expect && increasing && st.sent == got.size() && rateCfg,
        "stream path: %zu columns, each stamped at its frames' midpoint (%s), stamps increase across the 1024->2048 "
        "change (%s), 4->2 frames per column at a column boundary with a new cfg line (%s)",
        got.size(), got == expect ? "yes" : "NO", increasing ? "yes" : "NO", rateCfg ? "yes" : "NO");
}

// The firmware scheduler (sstream::nextFrame) plus Streamer::dropHold: when the reader
// falls behind, it jumps to the newest audio and the half-built column is discarded, so
// no column spans the hole and the viewer can see the hole as uncovered audio time.
static void testOverrunJump() {
  const uint32_t ring = 8192, n = 1024, hop = 512, guard = 512;
  const auto wait = sstream::nextFrame(1000, 1024, n, ring, guard);
  const auto go = sstream::nextFrame(1500, 1024, n, ring, guard);
  const auto jump = sstream::nextFrame(1024 + ring - n - guard + 1, 1024, n, ring, guard);
  const auto wrap = sstream::nextFrame(5u, 0xFFFFFF00u, n, ring, guard);        // counter wrapped
  CHECK(!wait.ready && go.ready && !go.jumped && go.end == 1024 && jump.ready && jump.jumped &&
        jump.end == 1024 + ring - n - guard + 1 && wrap.ready && !wrap.jumped,
        "scheduler: waits for a whole frame, keeps the hop grid, jumps only when the ring is nearly full, survives wrap");

  an.configure(baseSettings(int(n), true));
  std::vector<float> x(n);
  for (uint32_t i = 0; i < n; ++i) x[i] = float(0.1 * cos(kTwoPi * 2000 * i / FS));
  uint32_t rgb[NUM_LEDS];
  srender::render(an, srender::HUE_DIRECTION, srender::kDefaultLook, rgb);
  sstream::Streamer st; st.on = true; st.every = 4; st.restart();
  CapturePort port;
  uint32_t end = 4096, avail = end, frame = 0;
  std::vector<uint32_t> centres;
  for (int k = 0; k < 10; ++k) {
    if (k == 6) avail += 7000;                       // a stall, two frames into the second column
    const auto nf = sstream::nextFrame(avail, end, n, ring, guard);
    if (nf.jumped) { end = nf.end; st.dropHold(); }
    an.analyze(x.data(), x.data());
    st.push(port, "test", 1, srender::HUE_DIRECTION, an, srender::kDefaultLook, rgb, false, end - n / 2, frame++);
    centres.push_back(end - n / 2);
    end += hop; avail = std::max(avail, end);
  }
  std::vector<uint32_t> got;
  for (size_t p = port.out.find("{\"t\":\"f\""); p != std::string::npos; p = port.out.find("{\"t\":\"f\"", p + 1))
    got.push_back(uint32_t(strtoul(port.out.c_str() + port.out.find("\"s\":", p) + 4, nullptr, 10)));
  // column 1 = frames 0-3; frames 4-5 are dropped with the jump; column 2 = frames 6-9 after it
  const uint32_t c1 = centres[0] + (centres[3] - centres[0]) / 2, c2 = centres[6] + (centres[9] - centres[6]) / 2;
  CHECK(got.size() == 2 && got[0] == c1 && got[1] == c2 && centres[6] - centres[5] > 7000,
        "overrun: the partial column is discarded, the next column holds only audio after the jump "
        "(columns at %u and %u, expected %u and %u)", got.size() > 0 ? got[0] : 0, got.size() > 1 ? got[1] : 0, c1, c2);
}

// Phase-cue tests agreed in review (synthetic only, not a hardware accuracy claim).
// A path set: each path has an amplitude and an arrival delay at each mic (seconds).
struct Path { double a, dL, dR; };
static void stereoFrame(int n, double f, const std::vector<Path>& ps, std::vector<float>& L, std::vector<float>& R) {
  L.assign(n, 0); R.assign(n, 0);
  for (int i = 0; i < n; ++i) {
    const double t = (i - n / 2) / double(FS);
    for (const auto& p : ps) {
      L[i] += float(p.a * cos(kTwoPi * f * (t - p.dL)));
      R[i] += float(p.a * cos(kTwoPi * f * (t - p.dR)));
    }
  }
}
static int loudestLed() { int m = 0; for (int k = 1; k < NUM_LEDS; ++k) if (an.led[k].amp > an.led[m].amp) m = k; return m; }
static double expectedPhase(double f, const std::vector<Path>& ps) {   // arg(Z_L conj Z_R) of the path sum
  double lr = 0, li = 0, rr = 0, ri = 0;
  for (const auto& p : ps) {
    lr += p.a * cos(kTwoPi * f * p.dL); li -= p.a * sin(kTwoPi * f * p.dL);
    rr += p.a * cos(kTwoPi * f * p.dR); ri -= p.a * sin(kTwoPi * f * p.dR);
  }
  return atan2(li * rr - lr * ri, lr * rr + li * ri);
}
// Settings from virtualSWIM: the line parser (clamp, quantization, refusals), the EEPROM
// record, the line framer and the time ruler.
static void testConfig() {
  using sconfig::Config;
  Config c = sconfig::kDefault;   // a parse starts from the current settings (SWIM fields kept)
  CHECK(sconfig::parse("2000 3000 1024 1 d 500 1 5", &c) && c.centerHz == 2000 && c.n == 1024 && c.bank == 1 &&
        c.rate == 0 && c.markHz == 500 && c.rulerS == 1 && c.majorEvery == 5, "settings line parses (the defaults)");
  CHECK(sconfig::same(c, sconfig::kDefault), "the documented default line equals kDefault");
  CHECK(sconfig::parse(" 500 1000 2048 0 r 0 0 0 ", &c) && c.rate == 1 && c.bank == 0 && c.rulerS == 0, "spaces, r, all off");
  CHECK(sconfig::parse("1000 5000 1024 1 d 500 1 5", &c) && c.centerHz == 2500 && c.spanHz == 5000,
        "band below 0 Hz: centre moved to span/2 (1 kHz -> %.1f Hz), span kept", c.centerHz);
  CHECK(sconfig::parse("21000 5000 1024 1 d 500 1 5", &c) && c.centerHz == 22050 - 2500, "band above Nyquist: centre moved down");
  CHECK(sconfig::parse("2000.123 3000.06 1024 1 d 12.34 0.999 5", &c) && c.centerHz == 2000.1f &&
        c.spanHz == 3000.1f && c.markHz == 12.3f && c.rulerS == 1.0f, "typed values rounded to 0.1 Hz and 0.01 s");
  // GPT's case: the moved centre must sit on the grid, or the echo re-rounds it (500.25 -> 500.3).
  CHECK(sconfig::parse("0 1000.5 1024 1 d 500 1 5", &c) && c.centerHz == 500.3f, "odd-tenth span at 0 Hz: centre %.4f (500.3)", c.centerHz);
  CHECK(sconfig::parse("2000.05 3000 1024 1 d 500 1 5", &c) && c.centerHz == 2000.1f, "a typed half tenth rounds up (2000.05 -> 2000.1), as in the viewer");
  CHECK(sconfig::parse("22050 999.9 1024 1 d 500 1 5", &c) && c.centerHz == 21550.0f, "odd-tenth span at the top: centre %.4f (21550.0)", c.centerHz);
  {   // every echo is a fixed point: wand -> cfg text (%.2f) -> wand changes nothing, at both band edges
    bool stable = true; char t[96];
    for (float sp : {0.1f, 0.3f, 999.9f, 1000.5f, 3000.0f, 22049.9f, 22050.0f})
      for (float f : {0.0f, 1.0f, 2000.04f, 2000.05f, 21000.0f, 22050.0f}) {
        Config a{}, b{};
        snprintf(t, sizeof t, "%.2f %.2f 1024 1 d 500 1 5", f, sp);
        if (!sconfig::parse(t, &a)) { stable = false; continue; }
        snprintf(t, sizeof t, "%.2f %.2f 1024 1 d %.1f %.2f 5", a.centerHz, a.spanHz, a.markHz, a.rulerS);
        stable = stable && sconfig::parse(t, &b) && sconfig::same(a, b) &&
                 a.centerHz - a.spanHz / 2 >= -1e-3f && a.centerHz + a.spanHz / 2 <= sconfig::kMaxHz + 1e-2f;
      }
    CHECK(stable, "clamped bands survive the echo unchanged and stay inside 0..22.05 kHz");
  }
  char buf[96]; Config r1{}, r2{};                      // round trip at the stream's precision
  sconfig::parse("1234.56 777.77 512 1 d 33.33 0.47 3", &r1);
  snprintf(buf, sizeof buf, "%.2f %.2f %d %d %c %.1f %.2f %d", r1.centerHz, r1.spanHz, int(r1.n), int(r1.bank),
           r1.rate ? 'r' : 'd', r1.markHz, r1.rulerS, int(r1.majorEvery));
  CHECK(sconfig::parse(buf, &r2) && sconfig::same(r1, r2), "values survive wand -> cfg -> wand unchanged ('%s')", buf);
  CHECK(sconfig::parse("2000 3000 1024 1 d 500 0.35 5", &c), "ruler at the 0.35 s floor accepted");
  const char* bad[] = {"2000 3000 1000 1 d 500 1 5", "2000 3000 1024 2 d 500 1 5", "2000 3000 1024 1 x 500 1 5",
                       "2000 0 1024 1 d 500 1 5", "2000 30000 1024 1 d 500 1 5", "2000 3000 1024 1 d 500 1",
                       "2000 3000 1024 1 d 500 1 5 9", "nan 3000 1024 1 d 500 1 5", "2000 inf 1024 1 d 500 1 5",
                       "2000 3000 1024 1 d 500 0.34 5", "2000 3000 1024 1 d 500 0.2 5", "2000 3000 1024 1 d -1 1 5",
                       "2000 3000 1024 1 d 500 1 -1", ""};
  for (const char* b : bad) { Config k = sconfig::kDefault;
    CHECK(!sconfig::parse(b, &k) && sconfig::same(k, sconfig::kDefault), "refused, nothing changed: '%s'", b); }
  Config m = sconfig::kDefault; m.centerHz = 1000; m.spanHz = 1000; m.rulerS = 5;
  sconfig::Stored st = sconfig::pack(m);
  CHECK(sconfig::same(sconfig::unpack(st), m), "EEPROM record round-trips");
  st.c.spanHz += 1;
  CHECK(sconfig::same(sconfig::unpack(st), sconfig::kDefault), "corrupt record falls back to defaults");
  st = sconfig::pack(m); st.version = 1;
  CHECK(sconfig::same(sconfig::unpack(st), sconfig::kDefault), "record from the older layout (v1) gives defaults");
  sconfig::Stored blank; memset(&blank, 0xff, sizeof blank);
  CHECK(sconfig::same(sconfig::unpack(blank), sconfig::kDefault), "erased EEPROM (0xFF) gives defaults");

  // Line framer: an overlong line is discarded through its newline; its tail is never commands.
  {
    sconfig::LineReader lr; std::string cmds; int lines = 0, over = 0;
    auto feed = [&](const std::string& t) { for (char ch : t) switch (lr.feed(ch)) {
      case sconfig::LineReader::Command: cmds += ch; break;
      case sconfig::LineReader::Line: lines++; break;
      case sconfig::LineReader::Overlong: over++; break;
      default: break; } };
    feed("?s" + std::string(200, '1') + "vxlm9\n?");
    CHECK(cmds == "??" && over == 1 && lines == 0, "overlong settings line discarded whole (commands seen: '%s')", cmds.c_str());
    feed("s2000 3000 1024 1 d 500 1 5\r\n");
    CHECK(lines == 1 && !strcmp(lr.text(), "2000 3000 1024 1 d 500 1 5") && cmds == "??\n",
          "the next line is read normally");
  }

  // Ruler: one mark per period, never replayed, majors every k-th, lit for >= 40 ms.
  const uint32_t fs = 44100, minGap = uint32_t(sconfig::kMinRulerS * fs);
  for (uint32_t hopS : {128u, 512u, 1024u}) {
    sconfig::Ruler ru; const uint32_t period = fs, len = std::max(hopS, 1764u);
    int onsets[10] = {0}, majors = 0, lit = 0; bool atTick = true;
    for (uint32_t c0 = 77; c0 < 10 * period; c0 += hopS) {
      const auto o = ru.step(c0, hopS, period, 5, len, minGap);
      if (o.onset) { onsets[c0 / period]++; majors += o.onset == 2; atTick = atTick && o.at % period == 0 && c0 - o.at < hopS; }
      lit += o.drive != 0;
    }
    bool one = true; for (int k : onsets) one = one && k == 1;
    CHECK(one && majors == 2 && atTick && lit >= 10 * int(len / hopS),
          "hop %u: one mark per second at the tick, majors at 0 s and 5 s (%d), lit %d frames", hopS, majors, lit);
  }
  {   // stream off mid-column: a queued display edit must not wait for a column that never ends
    sstream::Streamer st; st.on = true; st.every = 4;
    sdsp::Analyzer an; an.begin(); sdsp::Settings s{}; s.fs = 44100; s.n = 1024; s.centerHz = 2000; s.spanHz = 3000;
    s.stereo = true; s.floorAmp = 1e-3f; an.configure(s);
    struct NullPort { int room() { return 1 << 20; } void write(const char*, int) {} } port;
    uint32_t z[sdsp::NUM_LEDS] = {0};
    st.push(port, "t", 0, srender::HUE_DIRECTION, an, srender::kDefaultLook, z, false, 512, 0);
    const bool heldBefore = !st.atColumnStart();
    st.on = false;
    const bool offOk = st.atColumnStart();
    st.on = true; st.push(port, "t", 0, srender::HUE_DIRECTION, an, srender::kDefaultLook, z, false, 1024, 1);
    st.stop();
    CHECK(heldBefore && offOk && st.atColumnStart(), "stream off: display edits apply at once; x drops the half column");
  }
  {   // worst case for the flash rate: 1 s marks, then 0.35 s marks right after one; plus a catch-up jump
    sconfig::Ruler ru; std::vector<uint32_t> on; const uint32_t hopS = 1024;
    uint32_t c0 = 3;
    for (; c0 < 2 * fs; c0 += hopS) if (ru.step(c0, hopS, fs, 0, hopS, minGap).onset) on.push_back(c0);
    for (; c0 < 6 * fs; c0 += hopS) if (ru.step(c0, hopS, uint32_t(0.35 * fs), 0, hopS, minGap).onset) on.push_back(c0);
    c0 += 3 * fs;                                                     // overrun jump: 3 s skipped
    for (int k = 0; k < 200; ++k, c0 += hopS) if (ru.step(c0, hopS, uint32_t(0.35 * fs), 0, hopS, minGap).onset) on.push_back(c0);
    bool ok = on.size() > 10;
    for (size_t i = 3; i < on.size(); ++i) ok = ok && on[i] - on[i - 3] > fs;
    CHECK(ok, "no 4 ruler marks within 1 s across a settings change and a jump (%zu marks)", on.size());
  }
  CHECK(!sconfig::Ruler().step(0, 512, 0, 5, 1764, minGap).drive, "ruler off: no marks");
  srender::Look k = srender::kDefaultLook;
  {   // ruler marks: faint (no channel above the graticule tick), short minor, long major; data and ticks kept
    auto chan = [](uint32_t c, int sh) { return int((c >> sh) & 0xff); };
    bool dim = true;
    for (int sh : {0, 8, 16}) dim = dim && chan(k.flashColor, sh) <= chan(k.majorColor, sh) && chan(k.majorColor, sh) <= chan(k.markColor, sh);
    CHECK(dim && k.flashColor != 0, "ruler marks are on but no brighter per channel than a graticule tick");
    for (int major = 0; major < 2; ++major) {
      uint32_t dark[sdsp::NUM_LEDS] = {0};
      srender::timeFlash(k, dark, major);
      int n = 0, top = -1;
      for (int m = 0; m < sdsp::NUM_LEDS; ++m) if (dark[m]) { ++n; top = m; }
      CHECK(major ? n == 18 && top == 34 && dark[0] == k.majorColor : n == 9 && top == 16 && dark[0] == k.flashColor,
            "%s mark on a dark frame: %d LEDs, up to LED %d", major ? "major" : "minor", n, top);
    }
    uint32_t rgb[sdsp::NUM_LEDS] = {0}; rgb[2] = k.markColor; rgb[4] = 0x280000;
    srender::timeFlash(k, rgb, true);
    CHECK(rgb[2] == k.markColor && rgb[4] == 0x280000 && rgb[1] == 0, "a mark keeps ticks and data, skips odd LEDs");
  }

  // Stream: a mark starting in the 2nd of 4 frames is kept in the column, whichever frame wins.
  {
    sdsp::Analyzer an; an.begin(); sdsp::Settings s{}; s.fs = 44100; s.n = 1024; s.centerHz = 2000; s.spanHz = 3000;
    s.stereo = true; s.floorAmp = srender::floorAmp(k); an.configure(s);
    std::vector<float> x(1024, 0.0f); an.analyze(x.data(), x.data());
    sstream::Hold h; uint32_t z[sdsp::NUM_LEDS] = {0};
    for (int f = 0; f < 4; ++f) h.add(an, z, false, 1000 + 512 * f, f == 1 ? 2 : 0, 1400);
    char line[sstream::kMaxLine]; sstream::formatColumn(line, sizeof line, 7, 0, h, an, k);
    CHECK(strstr(line, "\"tm\":[1400,2]") != nullptr, "column carries the ruler mark: tm = [sample, kind]");
    h.add(an, z, false, 9999); h.count = 0; h.add(an, z, false, 3000);
    sstream::formatColumn(line, sizeof line, 8, 0, h, an, k);
    CHECK(strstr(line, "\"tm\"") == nullptr, "the next column without a mark has no tm");
  }
  printf("ok:   settings line, EEPROM record, line framer, time ruler and tm field\n");
}

static void testPhaseCue() {
  const int n = 1024;
  const float fa = srender::floorAmp(srender::kDefaultLook);
  Settings st = baseSettings(n, true); st.floorAmp = fa; an.configure(st);
  std::vector<float> L, R;
  // 1. Signed delays: both spacings, five angles, pitches across the band (off-bin too),
  //    swapped mics, and both sides of the +-180 deg wrap. Plane wave, theta = 0 on the R side.
  double worst = 0; bool swapOk = true;
  for (double d : {0.035, 0.050})
    for (double f : {600.0, 1234.5, 2000.0, 2777.7, 3400.0})
      for (double th : {0.0, 45.0, 90.0, 135.0, 180.0}) {
        const double tau = d * cos(th * M_PI / 180) / geom::SPEED_OF_SOUND;   // L hears it tau after R
        stereoFrame(n, f, {{0.1, tau, 0}}, L, R); an.analyze(L.data(), R.data());
        const double want = wrapPi(float(-kTwoPi * f * tau)), got = an.lrPhase(loudestLed());
        worst = std::max(worst, fabs(double(wrapPi(float(got - want)))) * 180 / M_PI);
        an.analyze(R.data(), L.data());
        swapOk = swapOk && fabs(double(wrapPi(float(an.lrPhase(loudestLed()) + got)))) < 0.01;
      }
  for (double deg : {179.0, -179.0}) {                   // just inside the wrap, either side
    const double tau = deg / 360.0 / 2000.0;
    stereoFrame(n, 2000, {{0.1, 0, tau}}, L, R); an.analyze(L.data(), R.data());
    worst = std::max(worst, fabs(double(wrapPi(float(an.lrPhase(loudestLed()) - deg * M_PI / 180)))) * 180 / M_PI);
  }
  CHECK(worst < 0.5 && swapOk, "phase cue: 35 mm (current) and 50 mm (Dec 2 build), 5 angles, 0.6-3.4 kHz, wrap edges: worst error %.3f deg; "
        "swapped mics negate the phase (%s)", worst, swapOk ? "yes" : "NO");

  // 2. Confidence. A dead mic turns the LED white; but the two-mic level gate tests only
  //    audibility: independent noise in each mic passes it with a random phase. Pinned here
  //    as a known limitation until a coherence measure exists.
  stereoFrame(n, 2000, {{0.1, 0, 0}}, L, R); std::fill(R.begin(), R.end(), 0.0f);
  an.analyze(L.data(), R.data());
  const bool deadWhite = !srender::bothChannels(an.led[loudestLed()], fa);
  std::mt19937 rng(11); std::normal_distribution<float> g(0, 0.05f);
  int pass = 0; double sx = 0, sy = 0; const int frames = 60;
  for (int k = 0; k < frames; ++k) {
    for (int i = 0; i < n; ++i) { L[i] = g(rng); R[i] = g(rng); }
    an.analyze(L.data(), R.data());
    const int m = 17;                                    // a mid-band LED
    if (srender::bothChannels(an.led[m], fa)) { ++pass; sx += cos(an.lrPhase(m)); sy += sin(an.lrPhase(m)); }
  }
  const double rbar = pass ? hypot(sx, sy) / pass : 1;   // 1 = steady phase, 0 = random
  CHECK(deadWhite && pass > frames / 2 && rbar < 0.5,
        "phase cue confidence: dead mic -> white (%s); independent noise in both mics passes the level gate in "
        "%d/%d frames with mean resultant length %.2f (random phase): the gate is not a coherence test",
        deadWhite ? "yes" : "NO", pass, frames, rbar);

  // 3. Reflection: direct sound from the L end plus a 0.6x echo from the R end, 1.3 ms later.
  //    The estimator must return the phase of the mixture (it does its job), which is far from
  //    the direct-path prediction: a steady, confident, wrong direction cue.
  const double d = geom::MIC_SPACING_M, c = geom::SPEED_OF_SOUND, f = 2000;
  const std::vector<Path> mix = {{0.1, 0, d / c}, {0.06, 1.3e-3 + d / c, 1.3e-3}};
  stereoFrame(n, f, mix, L, R); an.analyze(L.data(), R.data());
  const double got = an.lrPhase(loudestLed()), want = expectedPhase(f, mix);
  const double direct = expectedPhase(f, {mix[0]});
  const double errMix = fabs(double(wrapPi(float(got - want)))) * 180 / M_PI;
  const double offDirect = fabs(double(wrapPi(float(got - direct)))) * 180 / M_PI;
  CHECK(errMix < 1.0 && offDirect > 20, "reflection: phase matches the two-path mixture within %.2f deg and sits "
        "%.0f deg from the direct-path cue (%.1f deg): an acoustic ambiguity, not an estimator error",
        errMix, offDirect, direct * 180 / M_PI);
}

// A stationary tone must not be widened by the chirp bank (per-peak selection).
static void testNoSkirtWidening() {
  const int n = 1024;
  std::vector<float> x(n);
  for (int i = 0; i < n; ++i) x[i] = 0.3f * cos(kTwoPi * 2000.0 * (i - n / 2) / FS);
  int lit[2];
  for (int b = 0; b < 2; ++b) {
    Settings s = baseSettings(n, false); s.bank = b; s.floorAmp = 0.3f * 0.1f;  // -20 dB
    an.configure(s); an.analyze(x.data(), nullptr);
    lit[b] = 0; for (auto& o : an.led) lit[b] += o.amp >= s.floorAmp;
  }
  CHECK(lit[0] == lit[1], "stationary tone LEDs above -20 dB: bank off %d, bank on %d", lit[0], lit[1]);
}

// Simulated end-to-end log in the firmware's format: triangle chirp 1->3->1 kHz
// at `rate` Hz/s from a source at angle theta (stereo, geometry.h spacing), plus noise.
static double chirpPhaseCycles(double t, double rate) {   // integral of the IF, cycles
  if (rate <= 0) return 2000.0 * t;                         // rate 0: steady 2 kHz control tone
  const double lo = 1000, hi = 3000, T = 2 * (hi - lo) / rate;
  const double period = (lo + hi) / 2 * T;                  // cycles per full triangle
  const double k = floor(t / T), u = t - k * T, h = T / 2;
  const double upCycles = lo * h + 0.5 * rate * h * h;      // = period / 2
  const double c = (u < h) ? lo * u + 0.5 * rate * u * u
                           : upCycles + hi * (u - h) - 0.5 * rate * (u - h) * (u - h);
  return k * period + c;
}
static void makeLog(int n, float rate, float noise, float thetaDeg, float offsetDeg) {
  Settings s = baseSettings(n, true);
  s.floorAmp = srender::floorAmp(srender::kDefaultLook);   // the firmware's gate (LOOK = kDefaultLook)
  an.configure(s);
  n = an.settings().n;                                  // framing follows the analyzer, not the request
  const int hop = n / 2, total = int(FS * 6);
  const double tau = geom::MIC_SPACING_M * cos(thetaDeg * M_PI / 180) / geom::SPEED_OF_SOUND;   // R leads by tau
  const double off = offsetDeg * M_PI / 180;                        // added to L-R phase
  std::mt19937 rng(7); std::normal_distribution<float> d(0, noise);
  std::vector<float> L(total), R(total);
  for (int i = 0; i < total; ++i) {
    const double t = i / double(FS);
    L[i] = 0.125f * sin(kTwoPi * chirpPhaseCycles(t, rate) + off) + d(rng);
    R[i] = 0.125f * sin(kTwoPi * chirpPhaseCycles(t + tau, rate)) + d(rng);
  }
  printf("P,%.5f,%d,%d,%.6f,%.1f,%.2f,%.2f,%d\n", FS, n, hop, an.sigmaSeconds(), an.kappa0(),
         s.centerHz, s.spanHz, int(s.bank));
  printf("G,%.4f,%s,%s\n", geom::MIC_SPACING_M, geom::BASELINE, geom::BUILD);   // as the firmware logs it
  uint32_t frame = 0;
  for (int end = n; end <= total; end += hop, ++frame) {
    an.analyze(&L[end - n], &R[end - n]);
    int mx = 0;
    for (int m = 1; m < NUM_LEDS; ++m) if (an.led[m].amp > an.led[mx].amp) mx = m;
    printf("F,%u,%u,%.2f,%.5f,%.2f,%.5f,%d,%.0f,0,%.1f,%d\n", frame, unsigned(end - n + n / 2),
           an.stat.freqHz, an.stat.amp, an.best.freqHz, an.best.amp, an.best.atom,
           an.atomKappa(an.best.atom),
           srender::bothChannels(an.led[mx], s.floorAmp) ? an.lrPhase(mx) * 57.29578f : NAN, mx);   // firmware's gate
  }
}

// Whole-argument number parsing: "1024x", "" and "nan" are rejected, not read as 1024 or 0.
static bool parseNum(const char* t, double& v) {
  char* end = nullptr;
  v = strtod(t, &end);
  return end != t && *end == 0 && std::isfinite(v);
}

// Traditional SWIM: lock-in, dot rendering, the extended settings line and the cfg fields.
// SWIM test signals come from the absolute sample number (64-bit, so they run on past the
// 32-bit counter's wrap) in double precision, independently of LockIn's phase accumulator.
template <class F>
static void fillFrame(std::vector<float>& x, int n, uint64_t centre, F sig) {
  for (int i = 0; i < n; ++i) x[i] = float(sig(int64_t(centre) - n / 2 + i));
}
static double wandHz(double hz, double fs) {   // the reference as the wand quantizes it (2^-32 turn/sample)
  return double(llround(hz * 4294967296.0 / fs)) * fs / 4294967296.0;
}

static void testSwim() {
  const double fs = 44100.0, w0 = sdsp::kTwoPi * wandHz(2000.0, fs) / fs;   // rad per sample
  const int n = 512, hop = n / 2;
  static sdsp::LockIn li, two[2];
  std::vector<float> x(n), y(n);
  const auto err = [](sdsp::Cpx z, double re, double im) { return std::max(fabs(z.re - re), fabs(z.im - im)); };
  // A 0.6-peak 2 kHz cosine at +0.4 rad from a reference that starts (phase 0) 512 samples
  // before the counter wraps; frames straddle the wrap, then one jumps 10007 samples ahead
  // (an overrun) and stays coherent.
  {
    const uint64_t a = 0xFFFFFE00ull;
    li.configure(n, fs, 2000000, uint32_t(a));
    const auto sig = [&](int64_t s) { return 0.6 * cos(w0 * double(s - int64_t(a)) + 0.4); };
    double worst = 0;
    for (uint64_t c : {a + 256, a + 512, a + 768, a + 1024, a + 1024 + 10007}) {
      fillFrame(x, n, c, sig);
      worst = std::max(worst, err(li.frame(x.data(), uint32_t(c)), 0.6 * cos(0.4), 0.6 * sin(0.4)));
    }
    CHECK(worst < 1e-3, "SWIM lock-in recovers 0.6 exp(+0.4j) across the 32-bit wrap and an overrun jump (error %.1e)", worst);
    CHECK(fabs(li.refHz(fs) - 2000.0) < 1e-5, "reference quantized within 10 uHz (%.7f Hz)", li.refHz(fs));
  }
  // A mic approaching the source at 0.86 m/s: the received phase rises at f v / c = 5 Hz.
  // Z turns forward (counter-clockwise) by 2 pi 5 hop / fs every hop, which I/Q shows and a
  // cosine dot alone cannot.
  {
    const double up = sdsp::kTwoPi * 5.0 / fs;
    const auto sig = [&](int64_t s) { return 0.3 * cos((w0 + up) * double(s - 0xFFFFFE00ll)); };
    double prev = 0, step = 0; bool forward = true;
    for (int f = 0; f < 20; ++f) {
      const uint64_t c = 1000000u + uint64_t(hop) * f;
      fillFrame(x, n, c, sig);
      const sdsp::Cpx z = li.frame(x.data(), uint32_t(c));
      const double ang = atan2(z.im, z.re);
      if (f) { step = remainder(ang - prev, sdsp::kTwoPi); forward = forward && step > 0; }
      prev = ang;
    }
    CHECK(forward && fabs(step - up * hop) < 1e-3,
          "an approaching mic turns Z forward by %.4f rad per hop (expected %.4f)", step, up * hop);
  }
  // A retune keeps the phase continuous at its sample; 0 Hz turns the channel off.
  {
    sdsp::LockIn a; a.configure(n, fs, 2000000, 0);
    const uint32_t before = a.phaseAt(123456);
    a.configure(n, fs, 2000001, 123456);
    CHECK(a.phaseAt(123456) == before, "retune at a sample keeps the reference phase there");
    a.configure(n, fs, 0, 0);
    CHECK(!a.on(), "reference 0 Hz: channel off");
  }
  // Two mics, one reference (Astra's case, Dec 9): L on at sample 0, R switched on at the same
  // 2 kHz one audio block (128 samples) later. Before the fix R started at phase 0 there, so
  // identical signals read 70.2 degrees apart. Now R takes L's phase: equal outputs, one LED.
  {
    const auto sig = [&](int64_t s) { return 0.4 * cos(w0 * double(s) + 1.1); };
    fillFrame(x, n, 1024, sig);
    double worst = 0;
    for (int first = 0; first < 2; ++first) {             // L first, then R first
      two[0] = two[1] = sdsp::LockIn();
      int32_t ref[2] = {0, 0};
      ref[first] = 2000000; sdsp::retune(two, n, fs, ref, 0);
      ref[1 - first] = 2000000; sdsp::retune(two, n, fs, ref, 128);
      const sdsp::Cpx z[2] = {two[0].frame(x.data(), 1024), two[1].frame(x.data(), 1024)};
      worst = std::max(worst, err(z[0], z[1].re, z[1].im));
      const bool on[2] = {true, true}; const float sc[2] = {0.4f, 0.4f};
      uint32_t out[sdsp::NUM_LEDS]; srender::renderSwim(z, on, sc, srender::kDefaultLook, out);
      bool magenta = true;
      for (uint32_t v : out) magenta = magenta && (v >> 16) == (v & 0xFF) && ((v >> 8) & 0xFF) == 0;
      CHECK(magenta, "%s on first, then the other at the same reference: red and blue on the same LEDs (magenta)",
            first ? "R" : "L");
    }
    CHECK(worst < 1e-6, "identical signals give identical I/Q whichever dot came on first (difference %.1e)", worst);
    // The real mic phase survives: L hears the tone d/c after R (source off R's end). With a
    // shared reference arg(Z_L conj Z_R) = -2 pi f d / c, -73.5 degrees for 35 mm at 2 kHz.
    const double tau = geom::MIC_SPACING_M / geom::SPEED_OF_SOUND * fs;   // samples
    fillFrame(y, n, 1024, [&](int64_t s) { return 0.4 * cos(w0 * (double(s) - tau) + 1.1); });
    const sdsp::Cpx zl = two[0].frame(y.data(), 1024), zr = two[1].frame(x.data(), 1024);
    const double dphi = atan2(zl.im * zr.re - zl.re * zr.im, zl.re * zr.re + zl.im * zr.im) * 180 / M_PI;
    const double want = -360.0 * wandHz(2000.0, fs) * geom::MIC_SPACING_M / geom::SPEED_OF_SOUND;
    CHECK(fabs(dphi - want) < 0.05, "a real L-R delay still reads %.2f degrees (expected %.2f)", dphi, want);
  }
  // Which channel supplies the shared phase: the one whose frequency did not change; L if both did.
  {
    const auto run = [&](int32_t l0, int32_t r0, int32_t l1, int32_t r1, uint32_t* oldL, uint32_t* oldR) {
      two[0] = two[1] = sdsp::LockIn();
      const int32_t a[2] = {l0, r0}, b[2] = {l1, r1};
      sdsp::retune(two, n, fs, a, 0);
      *oldL = two[0].phaseAt(5000); *oldR = two[1].phaseAt(5000);
      sdsp::retune(two, n, fs, b, 5000);
      return two[0].phaseAt(9000) == two[1].phaseAt(9000) && two[0].phaseAt(5000) == two[1].phaseAt(5000);
    };
    uint32_t pl, pr;
    bool shared = run(2000000, 1500000, 2000000, 2000000, &pl, &pr);
    CHECK(shared && two[0].phaseAt(5000) == pl, "R retuned onto L's frequency takes L's phase (L's dot does not move)");
    shared = run(1500000, 2000000, 2000000, 2000000, &pl, &pr);
    CHECK(shared && two[1].phaseAt(5000) == pr, "L retuned onto R's frequency takes R's phase (R's dot does not move)");
    shared = run(1000000, 1500000, 2000000, 2000000, &pl, &pr);
    CHECK(shared && two[0].phaseAt(5000) == pl, "both retuned to one frequency: L's phase, continuous at the change");
    shared = run(2000000, 2000000, 2000001, 2000000, &pl, &pr);
    CHECK(!shared && two[0].phaseAt(5000) == pl && two[1].phaseAt(5000) == pr,
          "a trim that separates them keeps each channel's own phase at the change");
  }
  // Another tone 2 kHz away is rejected (N = 512 needs about 664 Hz for -60 dB).
  {
    for (int i = 0; i < n; ++i) x[i] = float(0.5 * cos(sdsp::kTwoPi * 4000.0 * i / fs));
    const sdsp::Cpx z = li.frame(x.data(), n / 2);
    CHECK(hypot(z.re, z.im) < 0.5e-3, "a 4 kHz tone leaves %.1e at the 2 kHz reference (< -60 dB)", hypot(z.re, z.im));
  }
  // Dots: zero sits between LEDs 17 and 18; +-scale at the ends; L red, R blue, overlap magenta.
  {
    const srender::Look k = srender::kDefaultLook;
    const float sc[2] = {0.1f, 0.1f};
    uint32_t out[sdsp::NUM_LEDS];
    const bool lOnly[2] = {true, false}, both[2] = {true, true}, none[2] = {false, false};
    sdsp::Cpx z[2] = {{0, 0}, {0, 0}};
    srender::renderSwim(z, lOnly, sc, k, out);
    const uint32_t half = uint32_t(lrintf(0.5f * k.ledMax)) << 16;
    bool rest = true; for (int m = 0; m < sdsp::NUM_LEDS; ++m) if (m != 17 && m != 18) rest = rest && out[m] == 0;
    CHECK(out[17] == half && out[18] == half && rest, "L at zero: half red on LEDs 17 and 18, the rest dark");
    z[0] = {0.1f, 0}; srender::renderSwim(z, lOnly, sc, k, out);
    CHECK(out[35] == uint32_t(k.ledMax) << 16, "L at +scale: LED 35 full red");
    z[0] = {-0.5f, 0}; srender::renderSwim(z, lOnly, sc, k, out);
    CHECK(out[0] == uint32_t(k.ledMax) << 16, "L beyond -scale: clipped to LED 0");
    z[0] = {0.05f, 0.3f}; srender::renderSwim(z, lOnly, sc, k, out);   // p = 26.25: only the real part counts
    CHECK(out[26] == uint32_t(lrintf(0.75f * k.ledMax)) << 16 && out[27] == uint32_t(lrintf(0.25f * k.ledMax)) << 16,
          "L at +scale/2: light split 3:1 between LEDs 26 and 27");
    z[0] = {0.1f, 0}; z[1] = {0.1f, 0}; srender::renderSwim(z, both, sc, k, out);
    CHECK(out[35] == ((uint32_t(k.ledMax) << 16) | uint32_t(k.ledMax)), "L and R on one LED: red and blue together");
    z[1] = {-0.1f, 0}; srender::renderSwim(z, both, sc, k, out);
    CHECK(out[0] == uint32_t(k.ledMax) && out[35] == uint32_t(k.ledMax) << 16, "R alone at -scale: LED 0 blue");
    srender::renderSwim(z, none, sc, k, out);
    bool dark = true; for (uint32_t v : out) dark = dark && v == 0;
    CHECK(dark, "both channels off: strip dark");
  }
  // Settings: the extended form, the original form keeping SWIM fields, refusals, the longest line.
  {
    sconfig::Config c = sconfig::kDefault;
    CHECK(sconfig::parse("2000 3000 512 1 d 500 1 5 w 2000 1500.0005 -30 -42.06", &c) && c.swim == 1 &&
          c.refMilliHz[0] == 2000000 && c.refMilliHz[1] == 1500001 && c.scaleDb[1] == -42.1f && c.n == 512,
          "extended line: SWIM, refs on a 1 mHz grid (halves up), scale on 0.1 dB");
    sconfig::Config d = c;
    CHECK(sconfig::parse("2000 3000 1024 1 d 500 1 5", &d) && d.swim == 0 && d.refMilliHz[1] == 1500001 &&
          d.scaleDb[1] == -42.1f, "original eight-field line: spectrum, SWIM fields kept");
    CHECK(!sconfig::sameAnalysis(c, d), "a mode change restarts the analysis");
    sconfig::Config e = c; e.scaleDb[0] = -20;
    CHECK(sconfig::sameAnalysis(c, e) && !sconfig::same(c, e), "a scale change is display only");
    sconfig::Config sp = sconfig::kDefault, sp2 = sp; sp2.refMilliHz[0] = 2000001;
    CHECK(sconfig::sameAnalysis(sp, sp2) && !sconfig::same(sp, sp2),
          "in spectrum mode a reference edit is kept but does not restart the spectrum");
    sp.swim = sp2.swim = 1;
    CHECK(!sconfig::sameAnalysis(sp, sp2), "in SWIM mode a reference edit restarts the lock-in");
    // Restart table, shared with test_viewer.js (the decoder's audio continuity): only the mode,
    // the window and the active mode's own fields restart.
    {
      struct Row { const char* what; int swim; void (*edit)(sconfig::Config&); bool restart; };
      const Row rows[] = {
        {"spectrum: L reference", 0, [](sconfig::Config& k) { k.refMilliHz[0] += 1000; }, false},
        {"spectrum: centre", 0, [](sconfig::Config& k) { k.centerHz += 500; }, true},
        {"spectrum: bank", 0, [](sconfig::Config& k) { k.bank = 0; }, true},
        {"spectrum: window", 0, [](sconfig::Config& k) { k.n = 512; }, true},
        {"spectrum: colour", 0, [](sconfig::Config& k) { k.rate = 1; }, false},
        {"SWIM: L reference", 1, [](sconfig::Config& k) { k.refMilliHz[0] += 1000; }, true},
        {"SWIM: centre", 1, [](sconfig::Config& k) { k.centerHz += 500; }, false},
        {"SWIM: bank", 1, [](sconfig::Config& k) { k.bank = 0; }, false},
        {"SWIM: window", 1, [](sconfig::Config& k) { k.n = 512; }, true},
        {"SWIM: L scale", 1, [](sconfig::Config& k) { k.scaleDb[0] = -20; }, false},
        {"spectrum -> SWIM", 0, [](sconfig::Config& k) { k.swim = 1; }, true},
        {"SWIM -> spectrum", 1, [](sconfig::Config& k) { k.swim = 0; }, true},
      };
      int wrong = 0;
      for (const Row& r : rows) {
        sconfig::Config from = sconfig::kDefault; from.swim = r.swim;
        sconfig::Config to = from; r.edit(to);
        if (sconfig::sameAnalysis(from, to) == r.restart || sconfig::same(from, to)) {
          ++wrong; printf("      wrong: %s\n", r.what);
        }
      }
      CHECK(wrong == 0, "restart table: %d of 12 rows wrong (every row's edit is also stored)", wrong);
    }
    // Command path with counting stubs: trials apply only; S writes once; R discards a trim.
    {
      sconfig::Settings ss; int stores = 0, applies = 0; bool lostSeen = false, lose = false;
      const auto store = [&](const sconfig::Config&) { ++stores; return lose; };
      const auto apply = [&](const sconfig::Config&, bool lost) { ++applies; lostSeen = lost; };
      ss.line("2000 3000 512 1 d 500 1 5 w 2000.001 0 -30 -30", store, apply);
      ss.line("2000 3000 512 1 d 500 1 5 w 2000.002 0 -30 -30", store, apply);
      CHECK(stores == 0 && applies == 2 && !ss.isSaved() && ss.live.refMilliHz[0] == 2000002,
            "two trial references: two live acknowledgements, no EEPROM write");
      ss.save(store, apply);
      CHECK(stores == 1 && applies == 3 && ss.isSaved() && sconfig::same(ss.saved, ss.live), "S: one EEPROM write");
      ss.save(store, apply);
      CHECK(stores == 1 && applies == 4, "S again: nothing to write, still acknowledged");
      ss.line("2000 3000 512 1 d 500 1 5 w 2000.250 0 -30 -30", store, apply);
      ss.revert(apply);
      CHECK(stores == 1 && ss.isSaved() && ss.live.refMilliHz[0] == 2000002, "R: a poor trim is discarded, nothing written");
      lose = true;
      ss.line("2000 3000 1024 1 d 500 1 5", store, apply);
      CHECK(stores == 2 && lostSeen && ss.isSaved() && ss.live.swim == 0 && ss.live.refMilliHz[0] == 2000002,
            "the original eight-field line (older pages) saves at once, keeps the saved SWIM fields and passes on lost audio");
      ss.line("2000 3000 1024 1 d 500 1 5", store, apply);
      CHECK(stores == 2, "an unchanged original line writes nothing");
      // Astra's case: a trial reference, then the eight-field recovery command. The trial must
      // not reach EEPROM: the saved and live records take the SAVED SWIM fields.
      {
        sconfig::Settings t; int writes = 0;
        const auto st = [&](const sconfig::Config&) { ++writes; return false; };
        const auto ap = [&](const sconfig::Config&, bool) {};
        const sconfig::Config pre = t.saved;              // 2000.000 Hz, -30 dB
        t.line("2000 3000 512 1 d 500 1 5 w 2000.123 0 -24 -30", st, ap);
        t.line("2400 3000 1024 1 d 500 1 5", st, ap);
        const sconfig::Config boot = sconfig::unpack(sconfig::pack(t.saved));   // what a power-up loads
        CHECK(writes == 1 && boot.refMilliHz[0] == pre.refMilliHz[0] && boot.scaleDb[0] == pre.scaleDb[0] &&
              boot.centerHz == 2400 && boot.swim == 0 && sconfig::same(t.live, t.saved),
              "trial reference, then the eight-field line: saved ref %.3f Hz and scale %.1f dB are the pre-trial ones; "
              "the trial is over", boot.refMilliHz[0] / 1000.0, boot.scaleDb[0]);
      }
      const int before = applies;
      CHECK(!ss.line("2000 3000 1024 1 d 500 1 5 w", store, apply) && stores == 2 && applies == before,
            "a refused line neither applies nor writes");
    }
    const char* bad[] = {"2000 3000 512 1 d 500 1 5 x 2000 0 -30 -30", "2000 3000 512 1 d 500 1 5 w 2000 0 -30",
                         "2000 3000 512 1 d 500 1 5 w 2000 0 -30 -30 1", "2000 3000 512 1 d 500 1 5 w -1 0 -30 -30",
                         "2000 3000 512 1 d 500 1 5 w 22050 0 -30 -30", "2000 3000 512 1 d 500 1 5 w 2000 0 1 -30",
                         "2000 3000 512 1 d 500 1 5 w 2000 0 -30 -121", "2000 3000 512 1 d 500 1 5 w nan 0 -30 -30",
                         "2000 3000 512 1 d 500 1 5 w 2000 0 -30 inf"};
    for (const char* b : bad) { sconfig::Config k = sconfig::kDefault;
      CHECK(!sconfig::parse(b, &k) && sconfig::same(k, sconfig::kDefault), "refused, nothing changed: '%s'", b); }
    sconfig::Config top = sconfig::kDefault;
    CHECK(sconfig::parse("2000 3000 512 1 d 500 1 5 w 22049.999 0 0 -120", &top) && top.refMilliHz[0] == 22049999,
          "top reference 22049.999 Hz and the scale limits accepted");
    // The longest line virtualSWIM can send fits the line reader.
    const std::string longest = "s22050.00 22050.00 2048 1 d 22050.0 3600.00 1000 w 22049.999 22049.999 -120.0 -120.0\n";
    sconfig::LineReader lr; int lines = 0, over = 0;
    for (char ch : longest) { const auto r = lr.feed(ch); lines += r == sconfig::LineReader::Line; over += r == sconfig::LineReader::Overlong; }
    CHECK(lines == 1 && over == 0, "the longest settings line (%d characters) fits the reader", int(longest.size()));
    // The wand's cfg echo carries the SWIM fields, and they parse back unchanged.
    sdsp::Settings st{}; st.fs = float(fs); st.n = 512; st.centerHz = 2000; st.spanHz = 3000; st.bank = true;
    st.stereo = true; st.floorAmp = srender::floorAmp(srender::kDefaultLook);
    an.configure(st);
    char buf[sstream::kMaxLine];
    sstream::formatConfig(buf, sizeof buf, "wand", 0, srender::HUE_DIRECTION, 1, an, srender::kDefaultLook, &c);
    const char* m = strstr(buf, "\"mode\":\"swim\",\"ref\":[2000.000,1500.001],\"scaleDb\":[-30.0,-42.1]");
    CHECK(m != nullptr, "cfg from the wand reports mode, refs and scales");
    sstream::formatConfig(buf, sizeof buf, "wand", 0, srender::HUE_DIRECTION, 1, an, srender::kDefaultLook, &c, &c);
    const bool savedTrue = strstr(buf, "\"saved\":true") != nullptr;
    sstream::formatConfig(buf, sizeof buf, "wand", 0, srender::HUE_DIRECTION, 1, an, srender::kDefaultLook, &c,
                          &sconfig::kDefault);
    CHECK(savedTrue && strstr(buf, "\"saved\":false"), "cfg reports whether the live settings are saved");
    sstream::formatConfig(buf, sizeof buf, "host", 0, srender::HUE_DIRECTION, 1, an, srender::kDefaultLook);
    CHECK(!strstr(buf, "\"mode\""), "cfg without settings (the fixture) has no SWIM fields");
    sconfig::Config back = sconfig::kDefault;
    CHECK(sconfig::parse("2000.00 3000.00 512 1 d 500.0 1.00 5 w 2000.000 1500.001 -30.0 -42.1", &back) &&
          sconfig::same(back, c), "SWIM values survive wand -> cfg -> wand unchanged");
    sconfig::Stored rec = sconfig::pack(c);
    CHECK(sconfig::same(sconfig::unpack(rec), c), "EEPROM record keeps the SWIM fields");
    rec.version = 2;
    CHECK(sconfig::same(sconfig::unpack(rec), sconfig::kDefault), "record from the v2 layout gives defaults");
  }
  printf("ok:   SWIM lock-in, dots, settings line and cfg fields\n");
}

// SWIM columns in the stream: two frames per column through Streamer::pushSwim, L on and R
// off. The column's rgb must be the brighter of its frames per LED and colour (a dot that
// moves leaves its path), sw the mean in-phase and quadrature part in units of full scale
// with null for the channel that is off, the stamp the frames' midpoint, and the cfg before
// it must say "swim". No spectrum fields (db, ph, k, tm) go out in SWIM.
static void testSwimStream() {
  sconfig::Config set = sconfig::kDefault; set.swim = true; set.refMilliHz[1] = 0;
  sstream::Streamer st; st.on = true; st.every = 2; st.settings = &set; st.restart();
  CapturePort port;
  an.configure(baseSettings(512, true));
  const bool on[2] = {true, false};
  const float scale[2] = {0.5f, 0.5f};
  const sdsp::Cpx zs[4][2] = {{{0.1f, 0.02f}, {0, 0}}, {{0.3f, 0.04f}, {0, 0}},
                              {{-0.2f, 0.0f}, {0, 0}}, {{-0.4f, -0.1f}, {0, 0}}};
  uint32_t rgb[4][NUM_LEDS];
  for (int f = 0; f < 4; ++f) {
    srender::renderSwim(zs[f], on, scale, srender::kDefaultLook, rgb[f]);
    st.pushSwim(port, "test", 0, srender::HUE_DIRECTION, an, srender::kDefaultLook, rgb[f], zs[f], on, scale,
                1000 + 256 * f, f);
  }
  auto hexMax = [&](int a, int b) {
    std::string h; char t[8];
    for (int m = 0; m < NUM_LEDS; ++m) {
      uint32_t v = 0;
      for (int sh = 0; sh <= 16; sh += 8) v |= std::max((rgb[a][m] >> sh) & 255u, (rgb[b][m] >> sh) & 255u) << sh;
      snprintf(t, sizeof t, "%06x", unsigned(v)); h += t;
    }
    return h;
  };
  const std::string want1 = "{\"t\":\"f\",\"q\":1,\"s\":1128,\"p\":0,\"rgb\":\"" + hexMax(0, 1) + "\",\"sw\":[[0.400,0.060],null]}\n";
  const std::string want2 = "{\"t\":\"f\",\"q\":3,\"s\":1640,\"p\":0,\"rgb\":\"" + hexMax(2, 3) + "\",\"sw\":[[-0.600,-0.100],null]}\n";
  const size_t c1 = port.out.find("{\"t\":\"f\"");
  const bool cfgFirst = port.out.rfind("{\"t\":\"cfg\"", c1) == 0 && port.out.find("\"mode\":\"swim\"") < c1;
  const bool cols = port.out.compare(c1, std::string::npos, want1 + want2) == 0;
  int twoLit = 0;                                   // the dot moved from LED 21 to LED 28: both stay lit
  for (int m = 0; m < NUM_LEDS; ++m) twoLit += (std::max(rgb[0][m], rgb[1][m]) >> 16) > 0;
  CHECK(cfgFirst && cols && st.sent == 2 && twoLit == 2 && port.out.find("\"db\"") == std::string::npos,
        "SWIM stream: cfg (mode swim) then 2 columns of 2 frames: brightest-frame rgb (path over %d LEDs), mean sw "
        "+0.400/+0.060 and -0.600/-0.100 of full scale, R null, stamped at midpoints, no spectrum fields (%s)",
        twoLit, cols ? "exact" : port.out.c_str());
}

// The ring itself (Astra, Dec 9): an absent channel must become zeros, never the stale audio
// left in its slots from one ring lap earlier, and the other channel must be written intact.
// Phase and counters alone cannot tell stale audio from zeros, so every sample is compared.
static void testRing() {
  constexpr int B = 128; constexpr uint32_t SIZE = 1024;      // 8 blocks per lap
  static sstream::Ring<SIZE, B> rg;
  rg.count = 0u - SIZE;                                        // the lap of interest crosses the 32-bit wrap
  int16_t a[B], b[B];
  const auto fill = [&](int lap, int blk) {                   // distinct nonzero values per lap, block, channel
    for (int i = 0; i < B; ++i) { a[i] = int16_t(1000 * lap + 10 * blk + i % 7 + 1); b[i] = int16_t(-a[i]); }
  };
  for (int blk = 0; blk < 8; ++blk) { fill(1, blk); rg.write(a, b); }   // first lap: stale contents everywhere
  const uint32_t before = rg.missing;
  // Second lap: block 2 has L absent, block 4 R absent, block 6 both absent; the rest present.
  int wrong = 0;
  for (int blk = 0; blk < 8; ++blk) {
    fill(2, blk);
    const bool noL = blk == 2 || blk == 6, noR = blk == 4 || blk == 6;
    const uint32_t start = rg.count;
    rg.write(noL ? nullptr : a, noR ? nullptr : b);
    std::vector<float> fl(B), fr(B);
    rg.frame(start, B, fl.data(), fr.data());
    for (int i = 0; i < B; ++i) {
      wrong += fl[i] != (noL ? 0.0f : a[i] / 32768.0f);
      wrong += fr[i] != (noR ? 0.0f : b[i] / 32768.0f);
    }
  }
  CHECK(wrong == 0 && rg.missing - before == 3,
        "ring: an absent L, R or both is written as zeros over last lap's audio, the other channel intact "
        "(%d of 2048 samples wrong), one missing count per affected block (%u)", wrong, unsigned(rg.missing - before));
}

// Real-grid audio (Astra, Dec 9): a continuous 2 kHz tone as signed 16-bit, 128-sample blocks
// through the firmware's own ring, scheduler, analyzer and SWIM lock-ins. R at 0.030 peak,
// L 6 dB above the colour floor; the source is off L's end, so R hears it d/c later and the
// L-R phase is +2 pi f d / c = +73.47 degrees at 35 mm. The counter starts near its 32-bit wrap
// and the ring wraps every 64 blocks; one block arrives empty (zeros, as the tap writes it),
// and the reader stalls long enough to force an overrun jump.
static void testBlocks() {
  static sstream::Ring<8192, 128> rg;
  const int n = 512, hop = n / 2, B = 128;
  const uint32_t guard = 4 * B;
  Settings s = baseSettings(n, true); s.floorAmp = srender::floorAmp(srender::kDefaultLook);
  an.configure(s);
  const double fa = s.floorAmp, aL = 2 * fa, aR = 0.030, f = 2000.0;
  const double tauS = geom::MIC_SPACING_M / geom::SPEED_OF_SOUND * FS;           // samples
  const double want = 360.0 * f * geom::MIC_SPACING_M / geom::SPEED_OF_SOUND;    // degrees
  rg.count = 0u - 200u * B;                         // the 32-bit counter wraps at block 200
  const uint64_t t0 = rg.count;                    // absolute time of the first written sample
  const auto q = [](double v) { return int16_t(lrint(std::min(32767.0, std::max(-32768.0, v * 32768.0)))); };
  sdsp::LockIn li[2]; const int32_t ref[2] = {2000000, 2000000};
  sdsp::retune(li, n, FS, ref, rg.count);
  std::vector<float> fl(n), fr(n);
  int16_t bl[B], br[B];
  uint32_t nextEnd = sstream::frameEndAfterChange(rg.count, n), lostAt = 0, lastCentre = 0;
  int clean = 0, damaged = 0, damagedFinite = 0, gated = 0, jumps = 0, badStep = 0;
  double worstAn = 0, worstLock = 0, worstAmp = 0, worstDamaged = 0;
  for (int blk = 0; blk < 400; ++blk) {
    const uint64_t a = t0 + uint64_t(blk) * B;
    for (int i = 0; i < B; ++i) {
      const double t = double(a + i - t0);
      bl[i] = q(aL * cos(kTwoPi * f * t / FS + 0.3));
      br[i] = q(aR * cos(kTwoPi * f * (t - tauS) / FS + 0.3));
    }
    if (blk == 150) { lostAt = rg.count; rg.write(nullptr, nullptr); } else rg.write(bl, br);
    if (blk >= 250 && blk < 310) continue;         // the reader stalls for 60 blocks
    for (;;) {
      const auto nf = sstream::nextFrame(rg.count, nextEnd, n, rg.RING, guard);
      if (!nf.ready) break;
      if (nf.jumped) { nextEnd = nf.end; ++jumps; lastCentre = 0; }
      const uint32_t start = nextEnd - n, centre = start + n / 2;
      nextEnd += hop;
      if (lastCentre && centre - lastCentre != uint32_t(hop)) ++badStep;
      lastCentre = centre;
      rg.frame(start, n, fl.data(), fr.data());
      an.analyze(fl.data(), fr.data());
      int m = 0; for (int k = 1; k < NUM_LEDS; ++k) if (an.led[k].amp > an.led[m].amp) m = k;
      const double ph = an.lrPhase(m) * 180 / M_PI;
      const sdsp::Cpx zl = li[0].frame(fl.data(), centre), zr = li[1].frame(fr.data(), centre);
      const double lk = atan2(zl.im * zr.re - zl.re * zr.im, zl.re * zr.re + zl.im * zr.im) * 180 / M_PI;
      const bool hit = uint32_t(lostAt - start) < uint32_t(n) || uint32_t(start - lostAt) < uint32_t(B);
      if (hit) {
        ++damaged; damagedFinite += std::isfinite(ph) && srender::bothChannels(an.led[m], float(fa));
        worstDamaged = std::max(worstDamaged, fabs(wrapPi(float((ph - want) * M_PI / 180))) * 180 / M_PI);
        continue;
      }
      ++clean;
      gated += !srender::bothChannels(an.led[m], float(fa));
      worstAn = std::max(worstAn, fabs(wrapPi(float((ph - want) * M_PI / 180))) * 180 / M_PI);
      worstLock = std::max(worstLock, fabs(wrapPi(float((lk - want) * M_PI / 180))) * 180 / M_PI);
      worstAmp = std::max({worstAmp, fabs(hypot(zl.re, zl.im) / aL - 1), fabs(hypot(zr.re, zr.im) / aR - 1)});
    }
  }
  CHECK(rg.missing == 1 && jumps == 1 && badStep == 0 && clean > 150,
        "128-sample blocks across the 32-bit wrap: %d clean frames, one hop apart; the empty block counted "
        "(missing %u); the stall gave %d overrun jump", clean, unsigned(rg.missing), jumps);
  CHECK(gated == 0 && worstAn < 0.5 && worstLock < 0.5,
        "16-bit blocks at wand levels (L 6 dB above the floor): both channels pass the gate; L-R %+.2f deg "
        "within %.2f (spectrum) and %.2f (SWIM lock-in)", want, worstAn, worstLock);
  CHECK(worstAmp < 0.03, "levels survive 16-bit blocks: |Z| within %.1f %% of each channel's peak", 100 * worstAmp);
  CHECK(damaged > 0 && damagedFinite == damaged,
        "known limit: all %d frames overlapping the empty block still show a phase (up to %.1f deg off); "
        "the missing-block counter, not the colour, marks them", damaged, worstDamaged);
}

int main(int argc, char** argv) {
  an.begin();
  if (argc > 1 && !strcmp(argv[1], "log")) {
    double v[4] = {1024, 20000, 90, 0};               // N, rate (0 = 2 kHz tone), theta, offset
    for (int i = 0; i < 4 && i + 2 < argc; ++i)
      if (!parseNum(argv[i + 2], v[i])) { fprintf(stderr, "not a finite number: %s\n", argv[i + 2]); return 2; }
    const int n = int(v[0]);
    if (v[0] != n || Analyzer::clampN(n) != n) {
      fprintf(stderr, "N must be 256, 512, 1024 or 2048 (got %s)\n", argv[2]);
      return 2;
    }
    makeLog(n, float(v[1]), 0.01f, float(v[2]), float(v[3]));
    return 0;
  }
  testFft();
  testAtoms();
  testPeakAmplitude();
  testTheory();
  testStereoSuite();
  testNoSkirtWidening();
  testHold();
  testStreamPath();
  testOverrunJump();
  testPhaseCue();
  testConfig();
  testSwim();
  testSwimStream();
  testRing();
  testBlocks();
  printf(fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
  return fails ? 1 : 0;
}
