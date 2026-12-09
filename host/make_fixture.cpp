// make_fixture.cpp -- synthetic virtualSWIM recording, made with the real DSP, LED
// renderer, Streamer and time ruler (the same headers the firmware compiles), so it is
// what the wand would send for these inputs with the default settings. Output is labelled "src":"synthetic" and the viewer says so on screen.
//
// Build/run (from host/):
//   g++ -O2 -std=c++17 -I../spectral_swim make_fixture.cpp -o make_fixture
//   ./make_fixture > ../virtualswim/fixture_synthetic.jsonl
//
// Script (time from the start, seconds):
//  time ruler on throughout: a mark every 1 s, every 5th major (the defaults)
//  bank, colour = L-R phase, wand held still
//   0.0-2.0  steady 1.2 kHz tone from broadside             -> flat cyan band
//   2.0-5.0  rising glide 0.7 -> 3.2 kHz, broadside         -> band climbs left to right
//   5.0-8.5  steady 2 kHz while the source moves from the L end to the R end
//            (35 mm, +73 deg -> -73 deg)                    -> same height, hue changes
//   6.6      10 frames dropped                               -> gap in the history
//  colour switched to sweep rate from virtualSWIM: display only, so no restart and no gap
//   steady 2 kHz, then glides at +10, -10, +20, -20 kHz/s and a slow 1.5 kHz/s glide
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <random>
#include <vector>
#include "spectral_dsp.h"
#include "spectral_stream.h"
#include "spectral_config.h"
#include "geometry.h"
using namespace sdsp;

static const double FS = 44100.0;   // the Teensy 4's AUDIO_SAMPLE_RATE_EXACT
static Analyzer an;

struct Piece { double dur; std::function<double(double)> f;   // instantaneous frequency (Hz), local time
               std::function<double(double)> tau; double amp; };

int main() {
  an.begin();
  const sconfig::Config conf = sconfig::kDefault;
  srender::Look look = srender::kDefaultLook;
  look.markEveryHz = conf.markHz; look.flashEveryS = conf.rulerS; look.flashMajor = conf.majorEvery;
  sconfig::Ruler ruler;
  const double te = geom::MIC_SPACING_M / geom::SPEED_OF_SOUND;   // endfire delay, s

  // Two settings segments; each is a list of pieces.
  auto c = [](double v) { return [v](double) { return v; }; };
  std::vector<Piece> p1 = {
    {2.0, c(1200), c(0), 0.1},
    {3.0, [](double t) { return 700 + 2500 * t / 3.0; }, c(0), 0.1},
    {3.5, c(2000), [te](double t) { return te * (1 - 2 * t / 3.5); }, 0.1},
  };
  auto glide = [](double f0, double k) { return [f0, k](double t) { return f0 + k * t; }; };
  std::vector<Piece> p3 = {
    {0.9, c(2000), c(0), 0.1},
    {0.2, glide(1000, 10000), c(0), 0.1}, {0.15, c(3000), c(0), 0.0},
    {0.2, glide(3000, -10000), c(0), 0.1}, {0.15, c(1000), c(0), 0.0},
    {0.1, glide(1000, 20000), c(0), 0.1}, {0.15, c(3000), c(0), 0.0},
    {0.1, glide(3000, -20000), c(0), 0.1}, {0.3, c(1000), c(0), 0.0},
    {1.33, glide(1000, 1500), c(0), 0.1}, {0.5, c(3000), c(0), 0.0},
  };
  struct Seg { srender::Hue hue; int n; bool bank; std::vector<Piece> pieces; };
  std::vector<Seg> segs = {{srender::HUE_DIRECTION, 1024, true, p1},
                           {srender::HUE_RATE, 1024, true, p3}};

  // Render the whole signal at the sample rate: cumulative phase (cycles), delay, amplitude.
  std::vector<double> cyc, tau, amp; std::vector<int> segOf;
  double phase = 0;
  for (size_t si = 0; si < segs.size(); ++si)
    for (const auto& p : segs[si].pieces) {
      const int ns = int(lround(p.dur * FS));
      for (int i = 0; i < ns; ++i) {
        const double t = i / FS;
        cyc.push_back(phase); tau.push_back(p.tau(t)); amp.push_back(p.amp); segOf.push_back(int(si));
        phase += p.f(t) / FS;
      }
    }
  const size_t total = cyc.size();
  auto cycAt = [&](double idx) {   // linear interpolation of cumulative phase
    if (idx <= 0) return cyc[0];
    const size_t i = size_t(idx);
    if (i + 1 >= total) return cyc[total - 1];
    return cyc[i] + (cyc[i + 1] - cyc[i]) * (idx - i);
  };
  std::mt19937 rng(11); std::normal_distribution<float> noise(0, 0.0015f);
  std::vector<float> L(total), R(total);
  for (size_t i = 0; i < total; ++i) {
    // R is delayed by tau relative to L (tau > 0: source off the L end, L-R phase > 0).
    L[i] = float(amp[i] * cos(kTwoPi * cycAt(double(i)))) + noise(rng);
    R[i] = float(amp[i] * cos(kTwoPi * cycAt(i - tau[i] * FS))) + noise(rng);
  }

  printf("{\"t\":\"note\",\"text\":\"Generated test signal (host/make_fixture.cpp), not a recording.\"}\n");
  struct OutPort {                                   // stdout; room() = 0 drops columns
    bool lost = false;
    int room() { return lost ? 0 : 1 << 20; }
    void write(const char* b, int n) { fwrite(b, 1, n, stdout); }
  } out;
  sstream::Streamer streamer; streamer.on = true; streamer.every = 1;
  Settings s{}; s.fs = float(FS); s.centerHz = conf.centerHz; s.spanHz = conf.spanHz; s.stereo = true;
  s.floorAmp = srender::floorAmp(look);
  int cur = -1, n = 0;
  uint32_t frame = 0;
  for (size_t end = 1024; end <= total;) {
    const int si = segOf[end - 1];
    if (si != cur) {
      // Only the colour changes between the segments: like the firmware's applyDisplay(), at a
      // column start (one frame per column here), with no restart and no fresh-audio jump.
      const bool analysis = cur < 0 || segs[si].n != n || segs[si].bank != s.bank;
      cur = si; n = segs[si].n; s.n = n; s.bank = segs[si].bank;
      if (analysis) an.configure(s);
      streamer.restart();
    }
    const Seg& sg = segs[cur];
    an.analyze(&L[end - n], &R[end - n]);
    uint32_t rgb[NUM_LEDS];
    srender::render(an, sg.hue, look, rgb);
    const double t = end / FS;
    const uint32_t centre = uint32_t(end - n / 2);
    const auto mk = ruler.step(centre, n / 2, uint32_t(lrint(conf.rulerS * FS)), conf.majorEvery,
                               std::max(n / 2, int(0.04 * FS)), uint32_t(sconfig::kMinRulerS * FS));
    out.lost = t > 6.6 && t <= 6.6 + 10 * (n / 2) / FS;   // 10 columns lost in transit
    streamer.push(out, "synthetic", 0, sg.hue, an, look, rgb, false, centre, frame++, mk.onset, mk.at);
    end += n / 2;
  }
  return 0;
}
