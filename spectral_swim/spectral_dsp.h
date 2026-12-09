// spectral_dsp.h -- platform-independent DSP core for Spectral SWIM (ECE446).
//
// Pure C++ (no Arduino headers) so the identical code runs on the Teensy and
// in the host tests (host/host_sim.cpp).
//
// Conventions (cosine convention, centre-referenced phase):
//   n = 0..N-1, centre N/2, tau_n = (n - N/2)/Fs seconds
//   w[n] = exp(-(n - N/2)^2 / (2 sigma^2)), sigma = N/6 samples (sigma_s = sigma/Fs)
//   atom phase  Phi(tau) = 2 pi f tau + pi kappa tau^2   (IF slope = kappa Hz/s)
//   S = sum x[n] w[n] exp(-j Phi(tau_n))
//   For x = A cos(Phi + theta):  Z = 2 S / sum(w)  ~=  A exp(j theta)
//   FFT form: S_kappa[k] = (-1)^k * FFT{ x w exp(-j pi kappa tau^2) }[k]
//   Real input:  S_{-kappa}[k] = (-1)^k * conj( FFT{ x w exp(-j pi kappa tau^2) }[N-k] )
//   so one complex FFT yields the +kappa and -kappa atoms.
//   Natural chirp-rate unit kappa0 = 1/(2 pi sigma_s^2); mismatch loss is
//   (1 + beta^2)^(-1/4) with beta = 2 pi dkappa sigma_s^2 = dkappa/kappa0.
//   (Mann & Haykin 1995 eq. 3 writes the chirp as 2 pi c t^2, i.e. kappa = 2c.)
//   Stereo: both channels use the same atom and bin; the inter-channel phase is
//   lrPhase = arg(Z_L conj(Z_R)) = phase(L) - phase(R). For a plane wave from
//   angle theta (0 = on the R-mic side of the L->R baseline, spacing d):
//   lrPhase = -2 pi f d cos(theta) / c  (R hears it first, so L lags).
#pragma once
#include <math.h>
#include <stdint.h>

namespace sdsp {

constexpr int MAX_N = 2048;
constexpr int MIN_N = 256;
constexpr int NUM_LEDS = 36;
constexpr int MAX_ATOMS = 5;           // 0, +k0, -k0, +2k0, -2k0
constexpr double kTwoPi = 6.283185307179586;

struct Cpx { float re, im; };
inline Cpx cmul(Cpx a, Cpx b) { return {a.re * b.re - a.im * b.im, a.re * b.im + a.im * b.re}; }
inline Cpx cconj(Cpx a) { return {a.re, -a.im}; }
inline float cnorm(Cpx a) { return a.re * a.re + a.im * a.im; }

// ---------------------------------------------------------------- FFT
// In-place radix-2 DIT FFT: X[k] = sum_n x[n] exp(-j 2 pi k n / n_len).
class Fft {
 public:
  void init() {
    for (int k = 0; k < MAX_N / 2; ++k) {
      const double a = kTwoPi * k / MAX_N;
      tw_[k] = {float(cos(a)), float(-sin(a))};
    }
  }
  void run(Cpx* x, int n) const {
    for (int i = 1, j = 0; i < n; ++i) {
      int bit = n >> 1;
      for (; j & bit; bit >>= 1) j ^= bit;
      j ^= bit;
      if (i < j) { const Cpx t = x[i]; x[i] = x[j]; x[j] = t; }
    }
    for (int len = 2; len <= n; len <<= 1) {
      const int half = len >> 1, step = MAX_N / len;
      for (int i = 0; i < n; i += len) {
        for (int k = 0; k < half; ++k) {
          const Cpx v = cmul(x[i + k + half], tw_[k * step]);
          const Cpx u = x[i + k];
          x[i + k] = {u.re + v.re, u.im + v.im};
          x[i + k + half] = {u.re - v.re, u.im - v.im};
        }
      }
    }
  }
 private:
  Cpx tw_[MAX_N / 2];
};

// ---------------------------------------------------------- analyzer
struct Settings {
  float fs;          // sample rate, Hz (use AUDIO_SAMPLE_RATE_EXACT)
  int n;             // window length, power of two in [MIN_N, MAX_N]
  float centerHz;    // display centre
  float spanHz;      // display span: LED 0 = centre - span/2, LED 35 = centre + span/2
  bool bank;         // chirplet bank on/off
  bool stereo;       // analyse right channel too
  float floorAmp;    // amplitude gate, full-scale units (1.0 = full-scale sine)
};

struct LedOut {
  float amp;         // peak amplitude estimate (mono) or RMS of L/R amplitudes (stereo)
  Cpx zL, zR;        // centre-referenced complex amplitudes at the chosen bin
  int bin;           // FFT bin used, -1 if LED outside the analysable band
  int atom;          // winning atom index
};

// Inter-channel phase of one LED, radians: arg(Z_L conj(Z_R)) = phase(L) - phase(R).
inline float lrPhase(const LedOut& o) {
  const Cpx p = cmul(o.zL, cconj(o.zR));
  return atan2f(p.im, p.re);
}

struct PeakEst {      // strongest component in the displayed band, one atom
  float freqHz;       // log-parabolic interpolated peak frequency
  float amp;
  int atom;
  bool valid;
};

class Analyzer {
 public:
  void begin() { fft_.init(); }

  static int clampN(int n) {
    int p = MIN_N;
    while (p < n && p < MAX_N) p <<= 1;
    return p;
  }

  void configure(const Settings& s) {
    s_ = s;
    s_.n = clampN(s.n);
    const int n = s_.n;
    sigma_ = n / 6.0;                                           // samples
    kappa0_ = float(double(s_.fs) * s_.fs / (kTwoPi * sigma_ * sigma_));  // Hz/s
    sumW_ = 0;
    for (int i = 0; i < n; ++i) {
      const double d = i - n / 2;
      const double w = exp(-d * d / (2 * sigma_ * sigma_));
      w_[i] = float(w);
      sumW_ += float(w);
      // pi kappa0 tau^2 = d^2 / (2 sigma^2): phase is 1/2 rad at +-1 sigma
      for (int c = 0; c < 2; ++c) {
        const double ph = (c + 1) * d * d / (2 * sigma_ * sigma_);
        kern_[c][i] = {float(w * cos(ph)), float(-w * sin(ph))};
      }
    }
    // LED cells: half-open frequency intervals around each LED centre.
    const float pitch = s_.spanHz / (NUM_LEDS - 1);
    kMin_ = n; kMax_ = -1;
    for (int m = 0; m < NUM_LEDS; ++m) {
      const float fm = ledFreq(m);
      int lo = int(ceilf((fm - 0.5f * pitch) * n / s_.fs));
      int hi = int(ceilf((fm + 0.5f * pitch) * n / s_.fs)) - 1;
      if (lo > hi) lo = hi = int(lrintf(fm * n / s_.fs));
      if (lo < 1) lo = 1;
      if (hi > n / 2 - 1) hi = n / 2 - 1;
      if (fm <= 0 || fm >= 0.5f * s_.fs || lo > hi) { cell_[m][0] = -1; cell_[m][1] = -2; continue; }
      cell_[m][0] = lo; cell_[m][1] = hi;
      if (lo < kMin_) kMin_ = lo;
      if (hi > kMax_) kMax_ = hi;
    }
  }

  const Settings& settings() const { return s_; }
  float kappa0() const { return kappa0_; }
  float sigmaSeconds() const { return float(sigma_ / s_.fs); }
  int numAtoms() const { return s_.bank ? MAX_ATOMS : 1; }
  float atomKappa(int a) const {
    static const float mult[MAX_ATOMS] = {0, 1, -1, 2, -2};
    return mult[a] * kappa0_;
  }
  float ledFreq(int m) const {
    return s_.centerHz + (m - 0.5f * (NUM_LEDS - 1)) * s_.spanHz / (NUM_LEDS - 1);
  }
  float binFreq(int k) const { return k * s_.fs / s_.n; }

  float lrPhase(int m) const { return sdsp::lrPhase(led[m]); }

  // xL, xR: n samples each, full-scale units (int16 / 32768). xR ignored unless stereo.
  void analyze(const float* xL, const float* xR) {
    const int n = s_.n;
    const int passes = s_.bank ? 3 : 1;
    for (int p = 0; p < passes; ++p) {
      prepare(bufL_, xL, p);
      fft_.run(bufL_, n);
      if (s_.stereo) { prepare(bufR_, xR, p); fft_.run(bufR_, n); }
      if (p == 0) {
        scanAtom(0, +1);
      } else {
        scanAtom(2 * p - 1, +1);   // +kappa: atoms 1, 3
        scanAtom(2 * p, -1);       // -kappa: atoms 2, 4
      }
    }
    // Strongest single-atom peak (atom 0 = stationary baseline for comparison).
    best = atomPeak_[0];
    for (int a = 1; a < numAtoms(); ++a)
      if (atomPeak_[a].valid && atomPeak_[a].amp > best.amp) best = atomPeak_[a];
    stat = atomPeak_[0];
    selectPerPeak();
  }

  LedOut led[NUM_LEDS];
  PeakEst stat, best;

 private:
  void prepare(Cpx* buf, const float* x, int pass) const {
    const int n = s_.n;
    if (pass == 0) {
      for (int i = 0; i < n; ++i) buf[i] = {x[i] * w_[i], 0.0f};
    } else {
      const Cpx* k = kern_[pass - 1];
      for (int i = 0; i < n; ++i) buf[i] = {x[i] * k[i].re, x[i] * k[i].im};
    }
  }

  // Centre-referenced coefficient for bin k of the +kappa (sign>0) or -kappa atom.
  Cpx coef(const Cpx* buf, int k, int sign) const {
    Cpx c = (sign > 0) ? buf[k] : cconj(buf[(s_.n - k) & (s_.n - 1)]);
    if (k & 1) { c.re = -c.re; c.im = -c.im; }    // exp(j 2 pi k (N/2) / N) = (-1)^k
    return c;
  }
  float power(int k, int sign) const {
    float p = cnorm(coef(bufL_, k, sign));
    if (s_.stereo) p += cnorm(coef(bufR_, k, sign));
    return p;
  }
  float ampFromPower(float p) const {
    return 2.0f * sqrtf(s_.stereo ? 0.5f * p : p) / sumW_;
  }

  void scanAtom(int a, int sign) {
    // Per-LED: strongest bin in the cell.
    for (int m = 0; m < NUM_LEDS; ++m) {
      pw_[a][m] = 0; bin_[a][m] = -1;
      for (int k = cell_[m][0]; k <= cell_[m][1]; ++k) {
        const float p = power(k, sign);
        if (bin_[a][m] < 0 || p > pw_[a][m]) { pw_[a][m] = p; bin_[a][m] = k; }
      }
      if (bin_[a][m] >= 0) {   // store normalized Z = 2 S / sum(w) (peak amplitude, centre phase)
        const float g = 2.0f / sumW_;
        const Cpx l = coef(bufL_, bin_[a][m], sign);
        zL_[a][m] = {g * l.re, g * l.im};
        if (s_.stereo) {
          const Cpx r = coef(bufR_, bin_[a][m], sign);
          zR_[a][m] = {g * r.re, g * r.im};
        } else {
          zR_[a][m] = Cpx{0, 0};
        }
      }
    }
    // Strongest bin across the whole displayed band, log-parabolic interpolation
    // of frequency AND peak height (exact for an untruncated Gaussian window, also
    // for a mismatched chirp, whose |spectrum| is still Gaussian). Using the raw
    // bin maximum would scallop by up to 1.2 dB (N/6 Gaussian, half-bin offset),
    // more for narrow matched peaks than for wide mismatched ones, which biases
    // the bank-over-STFT ratio low.
    PeakEst& pe = atomPeak_[a];
    pe.valid = false; pe.atom = a; pe.amp = 0; pe.freqHz = 0;
    if (kMax_ < kMin_) return;
    int kb = kMin_; float pb = power(kMin_, sign);
    for (int k = kMin_ + 1; k <= kMax_; ++k) {
      const float p = power(k, sign);
      if (p > pb) { pb = p; kb = k; }
    }
    float delta = 0, logPeak = logf(pb + 1e-30f);
    if (kb > 1 && kb < s_.n / 2 - 1) {
      const float l = logf(power(kb - 1, sign) + 1e-30f);
      const float c = logPeak;
      const float r = logf(power(kb + 1, sign) + 1e-30f);
      const float den = l - 2 * c + r;
      if (den < 0) delta = 0.5f * (l - r) / den;
      if (delta > 0.5f) delta = 0.5f;
      if (delta < -0.5f) delta = -0.5f;
      logPeak = c - 0.25f * (l - r) * delta;   // parabola vertex height
    }
    pe.freqHz = (kb + delta) * s_.fs / s_.n;
    pe.amp = ampFromPower(expf(logPeak));
    pe.valid = pe.amp >= s_.floorAmp;
  }

  // Choose the atom per detected peak, not per bin: a per-bin maximum over
  // atoms widens the skirts of stationary tones (chirped atoms leak further).
  void selectPerPeak() {
    const int na = numAtoms();
    float env[NUM_LEDS];
    for (int m = 0; m < NUM_LEDS; ++m) {
      env[m] = 0;
      for (int a = 0; a < na; ++a) if (pw_[a][m] > env[m]) env[m] = pw_[a][m];
    }
    int peaks[NUM_LEDS], peakAtom[NUM_LEDS], np = 0;
    for (int m = 0; m < NUM_LEDS; ++m) {
      if (cell_[m][0] < 0) continue;
      const bool left = (m == 0) || env[m] >= env[m - 1];
      const bool right = (m == NUM_LEDS - 1) || env[m] > env[m + 1];
      if (left && right && ampFromPower(env[m]) >= s_.floorAmp) {
        int qa = 0;
        for (int a = 1; a < na; ++a) if (pw_[a][m] > pw_[qa][m]) qa = a;
        peaks[np] = m; peakAtom[np] = qa; ++np;
      }
    }
    for (int m = 0; m < NUM_LEDS; ++m) {
      int sel = -1, bestDist = NUM_LEDS + 1;
      for (int i = 0; i < np; ++i) {
        const int d = (peaks[i] > m) ? peaks[i] - m : m - peaks[i];
        if (d < bestDist || (d == bestDist && env[peaks[i]] > env[peaks[sel]])) {
          bestDist = d; sel = i;
        }
      }
      const int q = (sel >= 0) ? peakAtom[sel] : 0;
      LedOut& o = led[m];
      o.atom = q;
      o.bin = bin_[q][m];
      if (o.bin < 0) { o.amp = 0; o.zL = o.zR = Cpx{0, 0}; continue; }
      o.amp = ampFromPower(pw_[q][m]);
      o.zL = zL_[q][m];
      o.zR = zR_[q][m];
    }
  }

  Settings s_{};
  Fft fft_;
  double sigma_ = 1;
  float kappa0_ = 0, sumW_ = 1;
  int kMin_ = 0, kMax_ = -1;
  int cell_[NUM_LEDS][2];
  float w_[MAX_N];
  Cpx kern_[2][MAX_N];
  Cpx bufL_[MAX_N], bufR_[MAX_N];
  float pw_[MAX_ATOMS][NUM_LEDS];
  int bin_[MAX_ATOMS][NUM_LEDS];
  Cpx zL_[MAX_ATOMS][NUM_LEDS], zR_[MAX_ATOMS][NUM_LEDS];
  PeakEst atomPeak_[MAX_ATOMS];
};

// ------------------------------------------------- traditional SWIM lock-in
// One fixed reference per mic. The reference phase is a 32-bit accumulator (one turn = 2^32)
// counted in audio samples from an anchor, so it stays exact across the sample counter's wrap
// and never jumps when the frequency changes at an anchor. For x = A cos(ref phase + phi),
// frame() returns about A exp(j phi): the real part is the signed in-phase displacement.
// The other term, at twice the reference, is down by exp(-(2 pi 2f sigma)^2 / 2) (sigma in s):
// under 1 % from 125 Hz to 21.93 kHz at N = 512; nearer 0 Hz or 22.05 kHz it moves the dot.
// The window is the analyzer's (Gaussian, sigma = N/6), so frames line up with the spectrum's.
class LockIn {
 public:
  // fs: sample rate; milliHz = 0 turns the channel off. The phase at `anchor` keeps its value.
  void configure(int n, double fs, int32_t milliHz, uint32_t anchor) {
    anchorPhase_ = on() ? phaseAt(anchor) : 0;
    anchor_ = anchor;
    n_ = Analyzer::clampN(n);
    inc_ = milliHz > 0 ? uint32_t(floor(double(milliHz) * 4294967296.0 / (fs * 1000.0) + 0.5)) : 0;
    if (!inc_) return;
    const double sigma = n_ / 6.0, cyclesPerSample = inc_ / 4294967296.0;
    double sumW = 0;
    for (int i = 0; i < n_; ++i) sumW += exp(-(i - n_ / 2) * double(i - n_ / 2) / (2 * sigma * sigma));
    for (int i = 0; i < n_; ++i) {
      const double t = i - n_ / 2, w = 2.0 / sumW * exp(-t * t / (2 * sigma * sigma)), a = -kTwoPi * cyclesPerSample * t;
      k_[i] = {float(w * cos(a)), float(w * sin(a))};
    }
  }
  bool on() const { return inc_ != 0; }
  uint32_t inc() const { return inc_; }                         // reference, 2^-32 turns per sample
  void follow(const LockIn& o, uint32_t at) { anchor_ = at; anchorPhase_ = o.phaseAt(at); }   // same inc
  double refHz(double fs) const { return inc_ * fs / 4294967296.0; }   // the quantized reference
  uint32_t phaseAt(uint32_t sample) const { return anchorPhase_ + (sample - anchor_) * inc_; }
  // x: the frame's n samples, the first at centre - n/2. Unsigned wrap is intended.
  Cpx frame(const float* x, uint32_t centre) const {
    float re = 0, im = 0;
    for (int i = 0; i < n_; ++i) { re += x[i] * k_[i].re; im += x[i] * k_[i].im; }
    const float a = float(phaseAt(centre) * (kTwoPi / 4294967296.0)), c = cosf(a), s = sinf(a);
    return {re * c + im * s, im * c - re * s};   // times exp(-j a)
  }
 private:
  int n_ = MIN_N;
  uint32_t inc_ = 0, anchor_ = 0, anchorPhase_ = 0;
  Cpx k_[MAX_N];
};

// Retunes both SWIM references at ONE sample `at`. A channel that keeps its frequency keeps
// its phase, and a retuned channel continues from its own phase at `at`; a channel switched
// on starts at phase 0 there. Two channels on one frequency always share one phase, so equal
// mic signals give equal dots whatever order the dots were switched on or tuned in. The
// channel whose frequency did not change supplies that phase (its dot does not jump); if both
// changed, L does.
inline void retune(LockIn li[2], int n, double fs, const int32_t milliHz[2], uint32_t at) {
  const uint32_t was[2] = {li[0].inc(), li[1].inc()};
  for (int ch = 0; ch < 2; ++ch) li[ch].configure(n, fs, milliHz[ch], at);
  if (!li[0].on() || li[0].inc() != li[1].inc()) return;
  const int lead = (was[0] != li[0].inc() && was[1] == li[1].inc()) ? 1 : 0;
  li[1 - lead].follow(li[lead], at);
}

}  // namespace sdsp
