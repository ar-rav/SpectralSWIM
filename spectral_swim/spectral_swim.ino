// Spectral SWIM -- ECE446 final project firmware (Teensy 4.0 + SGTL5000 + 36 LEDs).
// Two mics (L IN, R IN) on the LED line, 35 mm apart (geometry.h). Runs stand-alone
// from a power bank. Each LED is a complex lock-in at one frequency (spectral_dsp.h);
// colours come from spectral_render.h:
//   position = frequency, brightness = level, colour = L-R phase or sweep rate.
// Traditional SWIM mode instead runs one lock-in per mic at its own reference and shows its
// in-phase part as a dot's position: L red, R blue.
// Settings (mode, band, window, bank, colour, ticks, time flash, SWIM references and scales)
// are set from virtualSWIM and
// kept in EEPROM (spectral_config.h), so they survive a power cycle without reflashing.
// USB serial (none of it needed for the stand-alone demo): '?' status, 's...' settings,
// 'S' save them to EEPROM, 'R' back to the saved ones,
// 'l' CSV frame log, 'v'/'x' virtualSWIM stream on/off (spectral_stream.h), '1'..'9'
// analysis frames per streamed column.

#include <OctoWS2811.h>
#include <Audio.h>
#include <Wire.h>
#include <SPI.h>
#include <EEPROM.h>
#include "spectral_dsp.h"
#include "spectral_render.h"
#include "spectral_stream.h"
#include "spectral_config.h"
#include "geometry.h"

// ============================== SETTINGS ===================================
// Band, window, bank, colour, tick spacing and time ruler: sconfig::kDefault until
// virtualSWIM sends new ones (stored in EEPROM at address 0). The L-R phase is
// unambiguous below c/(2d) = 4.90 kHz. Window n: Gaussian sigma = n/6, hop n/2;
// bank: chirplet atoms {0, +-k0, +-2k0}, k0 = 1/(2 pi sigma^2).
// Brightness, LED cap and gamma live in spectral_render.h (kDefaultLook), so the host
// fixture and the viewer always match the wand; ticks and ruler come from the settings.
sconfig::Config conf = sconfig::kDefault;
srender::Look look = srender::kDefaultLook;
constexpr uint32_t FLASH_MS = 40;          // a ruler mark lasts at least this long (one camera frame)

// Codec line-in sensitivity per channel, in 1.5 dB steps: 0 = 3.12 Vpp full scale (least
// sensitive) .. 15 = 0.24 Vpp. L is trimmed up 2 steps (3.0 dB) for the Dec 7 build. After the
// Dec 9 resolder, at 2 kHz, a phone 2 cm from each mic in turn read R about 3.8 dB above L; tones
// 15 cm away put the gap at +0.8 to +2.5 dB. 2 steps leaves those estimates at -2.2 to +0.8 dB, the
// smallest worst case of any whole step (1 step: up to +2.3). R stays at the least sensitive.
constexpr int LINE_IN_LEVEL_L = 2;
constexpr int LINE_IN_LEVEL_R = 0;

// Pins.
constexpr int LED_PIN = 2;
constexpr int SPEAKER_ENABLE_PIN = 3;   // speaker removed: hold the amplifier off

// ============================ HARDWARE / GRAPH =============================
constexpr int NUM_LEDS = sdsp::NUM_LEDS;
byte pinList[] = {LED_PIN};
constexpr int bufferWords = (NUM_LEDS * 3 + 3) / 4;
DMAMEM int displayMemory[bufferWords];
int drawingMemory[bufferWords];
OctoWS2811 leds(NUM_LEDS, displayMemory, drawingMemory, WS2811_GRB | WS2811_800kHz, 1, pinList);

// Copies left and right input blocks of the same audio update into one ring,
// so the channels stay sample-aligned. Missing blocks are zero-filled and counted.
// The ring itself (count, missing, L, R, frame()) is sstream::Ring, tested on the host.
class StereoTap : public AudioStream, public sstream::Ring<8192, AUDIO_BLOCK_SAMPLES> {
 public:
  StereoTap() : AudioStream(2, inputQueue_) {}
  void update() override {
    audio_block_t* l = receiveReadOnly(0);
    audio_block_t* r = receiveReadOnly(1);
    write(l ? l->data : nullptr, r ? r->data : nullptr);
    if (l) release(l);
    if (r) release(r);
  }
 private:
  audio_block_t* inputQueue_[2];
};

AudioInputI2S        i2sIn;
AudioOutputI2S       i2sOut;      // unconnected (silent); keeps the standard I2S clock setup
StereoTap            tap;
AudioConnection      cordL(i2sIn, 0, tap, 0);
AudioConnection      cordR(i2sIn, 1, tap, 1);
AudioControlSGTL5000 codec;

// ================================ STATE =====================================
sdsp::Analyzer analyzer;
sdsp::LockIn lockIn[2];            // traditional SWIM: one reference per mic (L, R)
float swimScaleAmp[2] = {1, 1};    // SWIM full scale per channel, linear (1 = full-scale sine)
float frameL[sdsp::MAX_N], frameR[sdsp::MAX_N];
uint32_t nextEnd = 0, frameCount = 0, overruns = 0, logDropped = 0;
bool codecOk = false;              // codec enable, input select and line-in levels all acknowledged ('?')
bool logging = false;
sstream::Streamer streamer;        // virtualSWIM stream
sconfig::Ruler ruler;              // time ruler marks on the LEDs and in the stream
sconfig::LineReader lineReader;    // frames 's' settings lines on the serial port
sconfig::Config pending;           // display-only settings waiting for the next column start
sconfig::Settings session;         // live settings (latest requested) and saved ones (EEPROM)
bool displayPending = false;
uint32_t lastSaveUs = 0;           // last EEPROM save: duration, and audio samples short of
int32_t lastSaveShort = 0;         //   what that time should have delivered (shown by '?')
struct UsbPort {                   // never blocks: room() is what fits without waiting
  int room() { return Serial ? Serial.availableForWrite() : -1; }
  void write(const char* b, int n) { Serial.write(b, n); }
} usb;

struct Stats {                     // debug statistics, reset when reported
  uint32_t procMaxUs = 0, procSumUs = 0, frames = 0;   // analysis only (analyzer.analyze)
  uint32_t svcMaxUs = 0;                               // whole frame: copy, analysis, LEDs, stream, log
  double sumSqL = 0, sumSqR = 0;
  uint32_t samples = 0, clipL = 0, clipR = 0;
  int peakL = 0, peakR = 0;
} stats;

// ================================ HELPERS ==================================
int windowN() { return analyzer.settings().n; }
int hop() { return windowN() / 2; }

srender::Hue hue() { return conf.rate ? srender::HUE_RATE : srender::HUE_DIRECTION; }

void setLook(const sconfig::Config& c) {
  conf = c;
  look.markEveryHz = c.markHz;
  look.flashEveryS = c.rulerS;
  look.flashMajor = c.majorEvery;
  for (int ch = 0; ch < 2; ++ch) swimScaleAmp[ch] = powf(10.0f, c.scaleDb[ch] / 20.0f);
  displayPending = false;
  streamer.restart();              // at a column start or a restart: nothing held is lost; resends cfg
}

void configureAnalyzer(const sconfig::Config& c) {
  sdsp::Settings s;
  s.fs = AUDIO_SAMPLE_RATE_EXACT;
  s.n = c.n;
  s.centerHz = c.centerHz;
  s.spanHz = c.spanHz;
  s.bank = c.bank;
  s.stereo = true;
  s.floorAmp = srender::floorAmp(look);
  analyzer.configure(s);
}

// No restart: colour, ticks, ruler, SWIM scales, and the inactive mode's fields
// (sconfig::sameAnalysis). In SWIM a band or bank edit still configures the idle analyzer, so
// cfg reports it; the lock-ins and their framing carry on.
void applyDisplay(const sconfig::Config& c) {
  const bool band = !sconfig::sameBand(c, conf);
  setLook(c);
  if (band) configureAnalyzer(c);
}

// The mode, the window or the active mode's own fields: the measurement restarts on fresh audio.
void applyConfig(const sconfig::Config& c) {
  setLook(c);
  configureAnalyzer(c);
  const uint32_t at = tap.count;   // one instant for both references and the first frame
  // SWIM only: spectrum mode skips the kernels, and entering SWIM is a restart.
  if (c.swim) sdsp::retune(lockIn, c.n, AUDIO_SAMPLE_RATE_EXACT, c.refMilliHz, at);
  nextEnd = sstream::frameEndAfterChange(at, c.n);   // first frame: new audio only
  stats = Stats();
}

void loadConfig() {
  sconfig::Stored st; EEPROM.get(0, st);
  session.live = session.saved = sconfig::unpack(st);
  applyConfig(session.live);
}

// Saves happen only on 'S' (or the original eight-field line from older pages), never per
// trial. The Teensy 4 emulates EEPROM in 15 flash sectors of 2048 two-byte entries: each
// changed byte appends one entry, and a full sector is erased and compacted. A save changes
// at most 4 bytes per sector, and this record (64 bytes) leaves room for over 400 saves per
// erase, so wear is negligible at hand speed. Flash writes and erases run with interrupts
// masked, so audio can be lost while it saves (an erase, once per few hundred saves, takes
// longest). The save is timed with the cycle counter (micros() needs the SysTick interrupt)
// and compared with the audio that arrived meanwhile; returns true if audio was lost.
bool saveConfig(const sconfig::Config& c) {
  const uint32_t cyc0 = ARM_DWT_CYCCNT, s0 = tap.count;
  EEPROM.put(0, sconfig::pack(c));
  lastSaveUs = (ARM_DWT_CYCCNT - cyc0) / (F_CPU_ACTUAL / 1000000);
  lastSaveShort = int32_t(lrintf(lastSaveUs * 1e-6f * analyzer.settings().fs)) - int32_t(tap.count - s0);
  return lastSaveShort > 3 * AUDIO_BLOCK_SAMPLES;   // more than block-timing jitter
}

// ============================== PER FRAME ==================================
void render(uint32_t centreSample) {
  uint32_t rgb[NUM_LEDS];
  srender::render(analyzer, hue(), look, rgb);
  const float fs = analyzer.settings().fs;
  const sconfig::Ruler::Out mk = ruler.step(centreSample, hop(), uint32_t(lrintf(conf.rulerS * fs)),
                                            conf.majorEvery, max(uint32_t(hop()), uint32_t(FLASH_MS * 1e-3f * fs)),
                                            uint32_t(sconfig::kMinRulerS * fs));
  // The stream carries the analysis colours and, as tm, where each ruler mark starts.
  streamer.push(usb, "wand", 0, hue(), analyzer, look, rgb, false, centreSample, frameCount, mk.onset, mk.at);
  if (mk.drive) srender::timeFlash(look, rgb, mk.drive == 2);
  for (int m = 0; m < NUM_LEDS; ++m) leds.setPixel(m, rgb[m]);
  leds.show();
}

// CSV lines never wait for a slow or absent reader: without room for a whole line the
// line is dropped and counted (the 'S' line and '?' report it), like the stream's columns.
bool logRoom() { return Serial && Serial.availableForWrite() >= 160; }

void logFrame(uint32_t ncAbs, uint32_t procUs) {
  if (!logRoom()) { logDropped++; return; }
  const auto& st = analyzer.stat;   // stationary atom (= plain STFT)
  const auto& be = analyzer.best;   // best atom of the bank
  int mx = 0;
  for (int m = 1; m < NUM_LEDS; ++m) if (analyzer.led[m].amp > analyzer.led[mx].amp) mx = m;
  // L-R phase of the loudest LED; nan unless both mics hear it (the LEDs' own rule)
  const float ph = srender::bothChannels(analyzer.led[mx], srender::floorAmp(look))
                   ? analyzer.lrPhase(mx) * 57.29578f : NAN;
  Serial.printf("F,%lu,%lu,%.2f,%.5f,%.2f,%.5f,%d,%.0f,%lu,%.1f,%d\n", frameCount, ncAbs,
                st.freqHz, st.amp, be.freqHz, be.amp, be.atom, analyzer.atomKappa(be.atom),
                procUs, ph, mx);
}

// Traditional SWIM: one dot per mic, streamed as columns (no frame log yet).
void swimFrame(uint32_t centreSample) {
  const uint32_t t0 = micros();
  const bool on[2] = {lockIn[0].on(), lockIn[1].on()};
  const sdsp::Cpx z[2] = {on[0] ? lockIn[0].frame(frameL, centreSample) : sdsp::Cpx{0, 0},
                          on[1] ? lockIn[1].frame(frameR, centreSample) : sdsp::Cpx{0, 0}};
  const uint32_t dt = micros() - t0;
  stats.procMaxUs = max(stats.procMaxUs, dt);
  stats.procSumUs += dt;
  stats.frames++;
  uint32_t rgb[NUM_LEDS];
  srender::renderSwim(z, on, swimScaleAmp, look, rgb);
  streamer.pushSwim(usb, "wand", 0, hue(), analyzer, look, rgb, z, on, swimScaleAmp, centreSample, frameCount);
  for (int m = 0; m < NUM_LEDS; ++m) leds.setPixel(m, rgb[m]);
  leds.show();
}

void processFrame() {
  const int n = windowN();
  const sstream::NextFrame nf = sstream::nextFrame(tap.count, nextEnd, n, StereoTap::RING, 4 * AUDIO_BLOCK_SAMPLES);
  if (!nf.ready) return;                                     // frame not complete yet
  const uint32_t svc0 = micros();
  if (nf.jumped) {                                           // fell behind: jump to the newest audio
    overruns++;
    nextEnd = nf.end;
    streamer.dropHold();                                     // no column spans the skipped audio
  }
  const uint32_t start = nextEnd - n;
  tap.frame(start, n, frameL, frameR);
  for (int i = n - hop(); i < n; ++i) {                      // stats on new samples only
    const uint32_t idx = (start + i) & (StereoTap::RING - 1);
    const int l = tap.L[idx], r = tap.R[idx];
    stats.sumSqL += double(l) * l; stats.sumSqR += double(r) * r;
    stats.peakL = max(stats.peakL, abs(l)); stats.peakR = max(stats.peakR, abs(r));
    stats.clipL += abs(l) >= 32700; stats.clipR += abs(r) >= 32700;
  }
  stats.samples += hop();
  nextEnd += hop();

  if (displayPending && streamer.atColumnStart()) applyDisplay(pending);   // a whole column, one look
  if (conf.swim) {
    swimFrame(start + n / 2);
    frameCount++;
    stats.svcMaxUs = max(stats.svcMaxUs, micros() - svc0);
    return;
  }
  const uint32_t t0 = micros();
  analyzer.analyze(frameL, frameR);
  const uint32_t dt = micros() - t0;
  stats.procMaxUs = max(stats.procMaxUs, dt);
  stats.procSumUs += dt;
  stats.frames++;

  render(start + n / 2);
  if (logging) logFrame(start + n / 2, dt);
  frameCount++;
  stats.svcMaxUs = max(stats.svcMaxUs, micros() - svc0);
}

// ============================ SERIAL (DEBUG) ===============================
void printStatus() {
  const auto& s = analyzer.settings();
  Serial.printf("settings (live): N=%d (%.1f ms, %.0f frames/s), %s, colour = %s, kappa0=%.0f Hz/s, "
                "axis %.1f..%.1f Hz, ticks %.1f Hz, ruler %.2f s, major every %ld\n",
                s.n, s.n * 1e3f / s.fs, s.fs / hop(), s.bank ? "chirplet bank" : "STFT",
                conf.rate ? "sweep rate" : "direction", analyzer.kappa0(),
                s.centerHz - s.spanHz / 2, s.centerHz + s.spanHz / 2, conf.markHz, conf.rulerS, long(conf.majorEvery));
  Serial.printf("mode: %s; SWIM L ref %.3f Hz, full scale %.1f dB; R ref %.3f Hz, full scale %.1f dB (0 Hz = off)%s\n",
                conf.swim ? "SWIM" : "spectrum", conf.refMilliHz[0] / 1000.0, conf.scaleDb[0],
                conf.refMilliHz[1] / 1000.0, conf.scaleDb[1], conf.swim ? " (no frame log in SWIM yet)" : "");
  Serial.printf("%s\n", session.isSaved() ? "saved: a power-up loads these settings"
                                          : "NOT saved: a power-up loads the saved settings ('S' saves, 'R' reverts)");
  if (stats.samples) {
    // dBFS re a full-scale sine (rms 32768/sqrt 2), the same reference as look.refDbfs.
    const double fsq = double(stats.samples) * 32768.0 * 32768.0 / 2.0;
    Serial.printf("input: L %.1f dBFS rms, peak %d%s | R %.1f dBFS rms, peak %d%s\n",
                  10 * log10(stats.sumSqL / fsq + 1e-12), stats.peakL, stats.clipL ? " CLIPPING" : "",
                  10 * log10(stats.sumSqR / fsq + 1e-12), stats.peakR, stats.clipR ? " CLIPPING" : "");
  }
  Serial.printf("mics: %.1f mm, %s, line-in level L %d R %d; virtualSWIM stream %s, %d frames/column, "
                "%lu columns sent, %lu dropped\n", geom::MIC_SPACING_M * 1e3f, geom::BASELINE, LINE_IN_LEVEL_L,
                LINE_IN_LEVEL_R, streamer.on ? "on" : "off", streamer.every,
                streamer.sent, streamer.dropped);
  Serial.printf("timing: analysis max %lu us, mean %lu us; whole frame max %lu us (hop %.0f us); overruns %lu, "
                "missing blocks %lu, log lines dropped %lu, audio memory max %d, audio cpu max %.1f%%, codec %s\n",
                stats.procMaxUs, stats.frames ? stats.procSumUs / stats.frames : 0, stats.svcMaxUs,
                hop() * 1e6f / s.fs, overruns, tap.missing, logDropped,
                AudioMemoryUsageMax(), AudioProcessorUsageMax(), codecOk ? "ok" : "NOT RESPONDING");
  Serial.printf("last settings save: %lu us, audio short %ld samples\n", lastSaveUs, long(lastSaveShort));
  stats = Stats();
}

void printParams() {               // machine-readable header for the host/ scripts
  const auto& s = analyzer.settings();
  Serial.printf("P,%.5f,%d,%d,%.6f,%.1f,%.2f,%.2f,%d\n", s.fs, s.n, hop(),   // band to 0.01 Hz: settings are in tenths
                analyzer.sigmaSeconds(), analyzer.kappa0(), s.centerHz, s.spanHz, int(s.bank));
  Serial.printf("G,%.4f,%s,%s\n", geom::MIC_SPACING_M, geom::BASELINE, geom::BUILD);   // mic geometry of this build
}

// Settings lines, 'S' and 'R' go through sconfig::Settings (host-tested). Refusals go out as a
// stream note, which the viewer shows. A save comes before any restart, so the first frame
// after it holds only audio that arrived after the save. Display-only edits wait for the next
// column start and keep the measurement running, unless the save lost audio.
bool storeConfig(const sconfig::Config& c) {
  const bool lost = saveConfig(c);
  Serial.printf("settings saved to EEPROM in %lu us, audio short %ld samples\n", lastSaveUs, long(lastSaveShort));
  return lost;
}

void applySettings(const sconfig::Config& c, bool lost) {
  const bool changed = !sconfig::same(c, displayPending ? pending : conf);
  if (!sconfig::sameAnalysis(c, conf) || lost) {
    applyConfig(c);
    if (logging) printParams();
  } else {
    pending = c; displayPending = true;      // also acknowledges an unchanged line with a fresh cfg
  }
  Serial.printf("settings %s; %s\n", !changed ? "unchanged" : displayPending ? "display only (no restart)" : "applied, analysis restarted",
                session.isSaved() ? "saved" : "not saved ('S' saves, 'R' reverts)");
}

void settingsLine(const char* text) {
  if (!session.line(text, storeConfig, applySettings))
    Serial.println("{\"t\":\"note\",\"text\":\"The wand refused the settings line "
                   "(s<centre Hz> <span Hz> <N> <bank 0/1> <d|r> <tick Hz> <ruler s> <major every> "
                   "[<s|w> <L ref Hz> <R ref Hz> <L scale dB> <R scale dB>])\"}");
}

void pollSerial() {
  while (Serial.available()) {
    const int c = Serial.read();
    switch (lineReader.feed(c)) {
      case sconfig::LineReader::Busy: continue;
      case sconfig::LineReader::Line: settingsLine(lineReader.text()); continue;
      case sconfig::LineReader::Overlong:
        Serial.println("{\"t\":\"note\",\"text\":\"The wand refused a settings line that was too long\"}");
        continue;
      case sconfig::LineReader::Command: break;
    }
    if (c >= '1' && c <= '9') { streamer.setEvery(c - '0'); continue; }
    switch (c) {
      case '?': printStatus(); break;
      case 'l': logging = !logging; if (logging) printParams(); break;
      case 'v': streamer.on = true; streamer.restart(); break;   // virtualSWIM stream on
      case 'x': streamer.stop(); break;                           // stream off
      case 'S': session.save(storeConfig, applySettings); break;  // live settings to EEPROM
      case 'R': session.revert(applySettings); break;             // back to the saved settings
      case '\n': case '\r': case ' ': break;
      default: Serial.println("? status, s... settings line, S save settings, R revert to saved, l frame log on/off, "
                              "v/x stream on/off, 1-9 frames/column"); break;
    }
  }
}

// ================================ MAIN =====================================
void setup() {
  // Audio memory first: the I2S objects start updating before setup() runs, and
  // without blocks every update reaches the tap empty (counted as missing).
  AudioMemory(16);                 // the graph holds only a few blocks at a time
  pinMode(SPEAKER_ENABLE_PIN, OUTPUT);
  digitalWrite(SPEAKER_ENABLE_PIN, LOW);
  delay(200);
  codecOk = codec.enable();
  codecOk = codec.inputSelect(AUDIO_INPUT_LINEIN) && codecOk;
  // The Teensy library writes its first argument to ADC_VOL_RIGHT (CHIP_ANA_ADC_CTRL bits 7:4),
  // so R goes first. Checked on the wand (Dec 9): L's quiet level rose 3.0 dB for 2 steps and
  // 6.0 dB for 4, and setting R did not move it.
  codecOk = codec.lineInLevel(LINE_IN_LEVEL_R, LINE_IN_LEVEL_L) && codecOk;
  codec.volume(0.0f);
  leds.begin();
  for (int m = 0; m < NUM_LEDS; ++m) leds.setPixel(m, 0);
  leds.show();
  Serial.begin(115200);            // USB: works with or without a host attached
  analyzer.begin();
  streamer.settings = &conf;       // cfg lines report the mode and SWIM settings,
  streamer.saved = &session.saved; //   and whether they are saved
  loadConfig();
}

void loop() {
  pollSerial();
  processFrame();

  static uint32_t lastStats = 0;
  if (logging && millis() - lastStats >= 1000 && logRoom()) {   // per-second timing line
    lastStats = millis();
    // S,ms,analysis max us,analysis mean us,overruns,missing blocks,audio mem,audio cpu %,frames,
    //   log lines dropped,whole-frame max us   (the last two were added Dec 7; readers ignore S)
    Serial.printf("S,%lu,%lu,%lu,%lu,%lu,%d,%.1f,%lu,%lu,%lu\n", lastStats, stats.procMaxUs,
                  stats.frames ? stats.procSumUs / stats.frames : 0, overruns, tap.missing,
                  AudioMemoryUsageMax(), AudioProcessorUsageMax(), frameCount, logDropped, stats.svcMaxUs);
    stats.procMaxUs = stats.procSumUs = stats.frames = stats.svcMaxUs = 0;
  }
}
