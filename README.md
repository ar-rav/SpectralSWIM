# SpectralSWIM

**A SWIM that listens.** SpectralSWIM is a stick of 36 LEDs that shows the spectrum of any
sound around it. It keeps sweeping sounds sharp and colours each pitch by the phase difference between the microphones, a cue to direction. A browser viewer, **virtualSWIM**, shows the same picture on a laptop.

[Open virtualSWIM](https://ar-rav.github.io/SpectralSWIM/virtualswim/) · [Replay the traditional SWIM demo](https://ar-rav.github.io/SpectralSWIM/virtualswim/?demo=swim) · [Replay the spectrum demo](https://ar-rav.github.io/SpectralSWIM/virtualswim/?replay=fixture_synthetic.jsonl)

University of Toronto, Fall 2026.
Team: Arnav Ravi, Marius Frouin, Audita Ahmed, Gabriel Portron.

## Aim
Our goal is to make sound visible where it happens. This is a small step toward XR audio, where
sounds get a visual overlay in the real world.

Steve Mann's Sequential Wave Imprinting Machine (SWIM, 1974) is a light bar driven by a
signal. Sweep it through a long-exposure photograph and the signal is drawn into the picture,
at the place where it was. With a lock-in amplifier, it shows the waves a speaker sends into a
room. That only works for sounds the wand plays itself.

We wanted the same kind of picture for sounds we don't make: voices, whistles, sirens and
birds. We also wanted it to show where each sound comes from.

## What we tried
1. **A laser microphone** (our first idea, abandoned). A laser points at a reflective surface
   and a light sensor sits in the reflected beam. Sound shakes the surface, so the light on the
   sensor changes. It failed for three reasons:
   - the laser's own oscillations;
   - the light sensor ran in photodiode mode;
   - the reflected beam was hard to keep on the sensor.

   It left us with the question we kept: *which tones are in a signal, and can we see them?*
2. **SpectralSWIM** (built and measured). We took the Lab 4 SWIM, removed its speaker and added
   two microphones. Every LED is a lock-in amplifier tuned to its own pitch:

   | LED property | What it shows |
   |---|---|
   | position | pitch: 0.5–3.5 kHz, 85.7 Hz per LED (the band is a setting) |
   | brightness | level: full at −12 dBFS, first light near −48 dBFS |
   | colour | the phase between the two mics, a direction cue (cyan = near-zero phase). It can show sweep rate instead. White means only one mic hears the sound. |

   A bank of five Mann–Haykin *chirplets* slides along with sweeping sounds, so they stay
   sharp. It costs three FFTs per microphone.
3. **virtualSWIM** (built). The same picture in a browser, from the wand's USB stream. It has
   two views:
   - **time history:** the wand stays still and time scrolls past;
   - **camera long exposure:** traditional SWIM, with the laptop camera supplying the wand's
     position.

   See [virtualswim/README.md](virtualswim/README.md).
4. **A self-mixing laser microphone** (proposed, not built). Light from the target re-enters
   the laser and changes the laser's own output, which the photodiode built into the laser
   package reads. There is no separate sensor to aim, which removes the third failure above.
   A target moving at 1 mm/s gives a 2.35 kHz beat at 850 nm. That is inside the wand's band,
   so SpectralSWIM could show it directly. The theory is being drafted
   for the team's paper (not yet in this repository).

## What it achieves
Every measured number below comes from the **earlier build** (2 Dec 2026), which had the mics
**across** the stick, 4.5–5 cm apart. The current build (7 Dec) has them **along** the stick,
35 mm apart, and has had quiet tone and live-viewer checks. Its phase accuracy at known angles remains unmeasured.

| Claim | Result |
|---|---|
| Real time on a Teensy 4.0 | Bank, N = 1024: the analysis takes 1.40 ms of each 11.61 ms hop (12 %), at 86 frames/s, with no overruns. The `?` command also reports whole-frame time. Runs from a power bank. |
| Chirplets raise the spectral peak on sweeps | At 20 kHz/s: +1.76 dB over the plain STFT at 30 cm and +2.34 dB at 10 cm. Theory is +3.26 dB; simulation matches theory within 0.02 dB. |
| Steady tones stay sharp | Gain on a steady tone: 0.00 dB. A 2 kHz tone lights the same LEDs with the bank on or off. |
| Colour follows direction | At 2 kHz the phase swung 183° across five source angles, against 189–210° predicted. RMS phase residual is 31° with the 90° reading used as zero, and 14° with a fitted spacing of 4.0 cm. |
| virtualSWIM | Decoder, fixture and exposure maths pass their tests. On the wand: 87 / 43 / 21.7 / 10.7 columns/s at 1 / 2 / 4 / 8 frames per column. |

**Simulation** (same code, synthetic triangle sweeps, N = 1024): bank gain over the STFT.

| Sweep rate | 5 kHz/s | 10 kHz/s | 15 kHz/s | 20 kHz/s | 30 kHz/s | 40 kHz/s |
|---|---|---|---|---|---|---|
| Simulated | 0.00 dB | 1.36 dB | 2.05 dB | 3.24 dB | 3.66 dB | 2.84 dB |
| Theory | 0.00 dB | 1.37 dB | 2.04 dB | 3.26 dB | 3.64 dB | 2.83 dB |

In the room, the gain stalls near two thirds of theory. Our hypothesis is echoes. An echo of a
sweep, delayed by τ, is the same sweep shifted in frequency by κτ. It was tested once: moving
the phone closer raised the gain.

## Limits
- Only linear sweeps are modelled. Warblets and adaptive chirplets are not implemented.
- Two mics give one angle, a cone around the mic baseline, not a full direction. Room
  reflections bias it.
- The colour is the raw phase, which scales with pitch, so one direction gives different hues
  at different pitches.
- The phase wraps above c/(2d): 4.90 kHz at 35 mm.
- The hue is uncalibrated. A fixed mismatch between the two mics shifts every colour. Any
  difference between the two preamp paths (four MCP6002 dual op-amps feed the codec) adds its
  own phase, which can change with pitch; equal gains cancel, unequal phase responses do not.
  The two paths' frequency responses have not been measured.
- The clipping count in `?` sees only the codec's full scale. A preamp stage that overloads
  first and is then attenuated into range is not flagged.
- A lost audio block becomes zeros, and frames that overlap it can still show a colour. In one
  simulation (N = 512, a 2 kHz tone at wand levels, one lost block) both affected frames kept
  their colour, up to 1.9° off; other windows, levels or longer gaps can give larger errors or
  lose the colour. The missing-block count in `?` is the check.
- When two sounds fall in one LED's band, the LED shows the stronger one.
- The current build has these gaps:
  - only short, quiet checks so far (Dec 7 and 9): pitch, sweep sign, per-channel levels and
    the L–R phase of a 2 kHz tone. L is the upper mic (at the foot of the LED strip), R the
    lower one (on the electronics plate);
  - the L mic's lead was intermittent and was resoldered on Dec 9. Since then L has not dropped
    out. Phone holds then read R about 4 dB above L, so the firmware raises L's codec line-in
    level by 3.0 dB; a quiet-room check confirmed the step. With a 2 kHz tone 15 cm away, the gap
    then read about −2 dB (placements vary by about ±1.5 dB). Three positions gave green, blue and
    cyan, as expected below, above and side-on; they were not timestamped, so this is not yet a
    bearing check;
  - the settings panel in live Chrome, EEPROM over a full power-off, the dimmer ruler and a real
    camera are untested.

## Next steps
- **Measure the current build:** phase against known angles with the 35 mm along-stick mics, as
  the earlier build's direction test did.
- **Hue as angle:** map the phase to direction with cos θ = −Δφ·c/(2πfd), so a source has one
  colour at every pitch.
- **More mics:** a third mic off the line gives direction up to a mirror ambiguity; a fourth, out of their plane, resolves it. Also
  estimate delay across a whole sweep (GCC-PHAT) to resist echoes.
- **Self-mixing laser mic:** a laser diode with a built-in monitor photodiode, plus a
  transimpedance amplifier into the wand's line-in. Small vibrations show up as the sound
  itself; larger motion shows up as a beat whose pitch is the speed, and the chirplet bank reads
  acceleration.
- **XR overlay:** feed the virtualSWIM stream to AR glasses, so each sound is drawn where it
  comes from.

## Quick start
Run every command from the repository root unless it says otherwise.

**virtualSWIM, no hardware needed.** Start the server:
```bash
python3 -m http.server 8765 --bind 127.0.0.1 --directory virtualswim
```
Open <http://localhost:8765/?replay=fixture_synthetic.jsonl> in Chrome or Edge. Live mode needs
the wand on USB: press **Connect wand**.

**Firmware.** Build it with Teensyduino 1.62 or arduino-cli and upload with the Teensy Loader:
```bash
arduino-cli compile --fqbn teensy:avr:teensy40 spectral_swim
```

**Tests.** Use a C++17 compiler, Node.js and Python 3 with NumPy. The optional plots also use Matplotlib.

The DSP, stream and theory tests use the real firmware headers:
```bash
g++ -O2 -std=c++17 -Ispectral_swim host/host_sim.cpp -o host/host_sim && host/host_sim test
```
The viewer decoder, fixture and exposure tests:
```bash
node virtualswim/test_viewer.js
```
The log reader and bench-script tests:
```bash
python3 host/test_logs.py
```

**Test sounds for a phone.** These are the chirps at 2–40 kHz/s, a 2 kHz tone and a slow sweep:
```bash
python3 host/make_test_wavs.py
```

## Using the wand
**Settings.** The presets and the D4 button are gone. Set the wand from virtualSWIM's
**Wand settings** panel. Choose chirplet bank, plain STFT or traditional SWIM from **Mode** to see that analysis’s controls. Press **Apply**: the wand uses them at once. Press **Save on
wand** to keep them in EEPROM, so they survive a power cycle and need no reflash; **Revert**
discards unsaved changes, so trial values (a reference trim) cost no EEPROM write. The panel
says when the wand runs unsaved settings. Type any value; the lists suggest 1-2-5 steps. The
wand refuses only what cannot work or is unsafe, and echoes what it applied.

| Setting | Values | Default |
|---|---|---|
| Centre / Hz, span / Hz | any span up to 22.05 kHz; LED 0 = centre − span/2. If the band would leave 0–22.05 kHz, the centre moves and the span stays | 2000, 3000 (0.5–3.5 kHz) |
| Window | N = 256, 512, 1024, 2048 | 1024 (23 ms) |
| Analysis | chirplet bank or plain STFT (the A/B control) | bank |
| Colour | L–R phase (direction) or sweep rate (red falling fast … blue rising fast; needs the bank) | phase |
| Ticks / Hz | 0 = off | 500 |
| Ruler / s | time ruler: every other dark LED in the low-frequency half (LEDs 0–17) glows faintly for ≥ 40 ms; 0 = off, else at least 0.35 s | 1 |
| Major every | every k-th ruler mark runs the whole strip (as faint as a tick); 0 = none | 5 |
| Mode | spectrum, or traditional SWIM (below) | spectrum |
| SWIM L ref / R ref / Hz | each mic's reference, to 1 mHz; 0 = that dot off | 2000, 0 |
| SWIM L scale, R scale / dB | in-phase level (dB re a full-scale sine) that reaches the end of the strip | −30, −30 |

The ruler marks time on the wand itself, so a long exposure carries a time scale and no
longer depends on how fast the wand was swept. Its 0.35 s floor keeps it under three flashes
per second (the WCAG 2.3.1 rule), a conservative limit for this marker, not a rating of the
wand. Colour, ticks and ruler changes keep the measurement running; band, window and bank
changes restart it on fresh audio. Values are kept to 0.1 Hz and 0.01 s.

**Traditional SWIM mode** (added Dec 9; host tests and the Teensy build pass; observed on the
wand with a quiet phone tone: both dots respond and swing on a slow pass). Each mic gets its own lock-in at its reference frequency, using the same window as
the spectrum (N = 512 suits a hand-swept wand). The in-phase part moves a dot along the strip:
zero sits between LEDs 17 and 18, and the full scale reaches either end. L is red, R is blue,
and where both fall the LED shows both. Sweep the wand toward or away from a steady tone (a
phone or laptop speaker) to draw the wave in a long exposure. The source's clock is not the
wand's, so a still dot may slowly turn. The wand powers up in the last mode saved. A dot's
position depends on level as well as phase, so two dots meeting is not a phase match. When
L and R share a reference they share one reference phase, whichever was switched on first,
so equal mic signals put both dots on the same LED. virtualSWIM sets this mode and plots its dots, height = in-phase part (observed on the wand,
Dec 9: with a quiet 2 kHz tone the live traces held a height while the wand was still and swung
when it moved; record and replay of SWIM not yet tried on the wand). There is no frame log in SWIM.

To restore the spectrum defaults from a terminal (close the viewer first):
```bash
printf 's2000 3000 1024 1 d 500 1 5\n' > /dev/ttyACM0
```
This saves at once and ends any unsaved trial; the SWIM references and scales stay as last
saved. `R` (`printf R > /dev/ttyACM0`) only discards unsaved changes.

**USB serial** (115200 baud) is optional; the wand runs stand-alone from a power bank.

| Command | Effect |
|---|---|
| `?` | status: levels, clipping, geometry, timing |
| `s<centre> <span> <N> <bank 0/1> <d\|r> <tick> <ruler s> <major every>` + newline | settings, stored in EEPROM (`spectral_config.h`) |
| Extended `s…` line (the viewer adds mode, L/R references and scales) | Apply temporary settings |
| `S` / `R` | Save the live settings / revert to the saved settings |
| `l` | Spectrum CSV frame log on or off, for the `host/` scripts |
| `v` / `x` | virtualSWIM stream on / off |
| `1`–`9` | analysis frames per streamed column |

To capture a log, close the Arduino Serial Monitor first, then run:
```bash
cat /dev/ttyACM0 > k20000.log
```
From a second terminal, send `l`:
```bash
echo l > /dev/ttyACM0
```

**Bench scripts.** Analyse a set of captured logs (`--plot` writes the figure):
```bash
python3 host/gain_vs_rate.py k*.log tone.log --plot gain.pdf
```
```bash
python3 host/stereo_angle.py a*.log --plot angle.pdf
```
Logs from the earlier build need `--d 0.05` for `stereo_angle.py`.

## Repository
| Path | What it is |
|---|---|
| `spectral_swim/` | Firmware (`spectral_swim.ino`) and its plain C++ headers, which the PC tests also compile. |
| | `spectral_dsp.h`: lock-ins and chirplets. |
| | `spectral_render.h`: LED colours. |
| | `spectral_stream.h`: the virtualSWIM stream. |
| | `geometry.h`: mic spacing. |
| `host/` | PC tests and tools: `host_sim.cpp` (tests and simulated logs), `make_fixture.cpp` (the viewer's synthetic recording), bench scripts, log reader, test sounds. |
| `virtualswim/` | The browser viewer: plain HTML/JS, an open font, works offline. |
| `index.html`, `swim.gif` | Landing page: what SWIM is (animated illustration), with links into virtualSWIM. |
| `AGENTS.md` | Conventions and context for anyone, human or AI, changing the code. |

The measured bench logs are not published. `host/make_test_wavs.py` regenerates the test sounds.
The slides are the team's Google Slides deck, not part of this repository.

## Licence
MIT; see [LICENSE](LICENSE). The bundled Noto Sans font in `virtualswim/fonts/` is under the
SIL Open Font License 1.1 ([OFL.txt](virtualswim/fonts/OFL.txt)).
