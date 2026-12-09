# AGENTS.md

Context and rules for coding agents (and people) working in this repository. Read
`README.md` first for what the project is. This file covers how to change the project
without breaking it.

## Ground rules
- **Keep diffs small and readable.** Prefer robust, short code over polish. Don't reformat
  files you aren't changing. Don't add frameworks, package managers or build systems.
- **Check `git status` before you edit.** Other agents or people may have uncommitted work
  here. Don't overwrite, revert or "clean up" changes you didn't make.
- **Commit or push only when asked.** Never commit secrets (`.env`, credentials,
  `.claude/settings.local.json`).
- **Agent notes and logs stay local.** Plans, reviews, handovers and test checklists (`PLAN.md`,
  `REVIEW_RECOMMENDATIONS.md`, `HANDOVER.md`, `WAND_TEST.md`) and measured logs (`data/`, `*.log`,
  `*.csv`, recordings) are gitignored. Don't add them to commits, and don't point committed docs
  at them.
- **No new experiments are planned.** Don't make a bench run a prerequisite for a change, and
  don't describe anything as measured unless a log or the README says so.
- **Label what is not measured.**
  - Write **simulation** for simulated results.
  - Write **synthetic** for synthetic data (the viewer already labels its fixture).
  - Write "not yet tested on the wand" for code that has only been compiled.
- **Two hardware builds exist; never mix their numbers.**
  - Earlier (Dec 2): mics **across** the stick, 4.5–5 cm apart. The reported sweep-gain and five-angle results come from this build.
  - Current (Dec 7): mics **along** the stick, on the LED line, 35 mm apart. L is the upper mic
    (at the foot of the LED strip), R the lower one (on the electronics plate). It has only short
    quiet checks, and its mic leads were resoldered on Dec 9 (L was intermittent), and live SWIM traces were checked. Phase accuracy at known angles remains unmeasured.
- **The slides belong to the team.** They are a Google Slides deck, not in this repo. Don't
  edit them.
- **Use open sources only.** That means open fonts (Noto Sans, SIL OFL, bundled), no CDNs and
  nothing proprietary. The viewer must work offline.
- **Figures** are vector, with axis labels written as `quantity / unit` (`f / kHz`,
  `t / s`, `Δφ / °`).

## Layout and single sources of truth
| File | Owns | Rule |
|---|---|---|
| `spectral_swim/spectral_dsp.h` | Lock-in, chirplet bank, peak picking, `lrPhase`, the SWIM `LockIn` (fixed reference, 32-bit phase accumulator) | Plain C++ with **no Arduino headers**: the host tests compile it. |
| `spectral_swim/spectral_render.h` | LED colour rules and `kDefaultLook` (brightness, gamma, LED cap, ticks), SWIM dots (`renderSwim`) | The firmware, stream, fixture and viewer all derive colours from this. Don't duplicate its constants. |
| `spectral_swim/spectral_stream.h` | virtualSWIM stream format v1, `Hold` (per-LED peak hold), `Streamer`, the audio `Ring` (the tap's blocks in, frames out) and the frame scheduler | Shared by the firmware, `make_fixture.cpp` and `host_sim.cpp`. The stream never blocks: when there is no room for a whole line, the column is dropped and counted. |
| `spectral_swim/geometry.h` | Mic spacing, baseline and build date | **The only place** these are defined. They are read by the firmware (stream `cfg`, log `G` line), the host tests and `stereo_angle.py`. |
| `spectral_swim/spectral_config.h` | Wand settings (mode, band, window, bank, colour, ticks, time ruler, SWIM references and scales), the `s` line parser (quantize, clamp, refuse), the EEPROM record, `Ruler`, `LineReader` | Plain C++, tested on the host. Change a rule here and in `virtualswim/settings.js` together (tests in both pin the same numbers); bump `kVersion` if `Config` changes layout. Refuse only what cannot work or is unsafe. |
| `spectral_swim/spectral_swim.ino` | Hardware, audio graph, EEPROM load/save, serial commands, CSV log | No presets or button: settings come from virtualSWIM and persist in EEPROM. |
| `host/host_sim.cpp` | All C++ tests (`./host_sim test`); simulated logs (`./host_sim log N rate theta [offsetDeg]`) | Add a check here for any DSP, render or stream change. |
| `host/make_fixture.cpp` | `virtualswim/fixture_synthetic.jsonl` | Regenerate it after any stream or render change. |
| `host/swimlog.py` | CSV log reader (`P`, `G`, `F` lines) | One reader for both bench scripts. Accepts plain serial captures and the session recorder's `seconds<TAB>` prefix. Returns `(P, G, F)` with `G = (d, baseline, build)` or `None`. It raises on mixed settings, on a geometry change, on frames without a `P` line, on a recorder reconnect (`# USB dropped`: split the file) and on frame-like lines it cannot read. `stereo_angle.py` refuses logs from different builds (only scored logs count). |
| `host/gain_vs_rate.py`, `host/stereo_angle.py` | Experiment 1 (bank gain vs sweep rate) and experiment 2 (phase vs angle) | `--d` defaults to `geometry.h`. Logs from the earlier build need `--d 0.05`. |
| `virtualswim/decoder.js` | Stream decoder, shared by the page and the Node tests | Accepts only JSON lines and ignores everything else on the port. |
| `virtualswim/settings.js` | The viewer's copy of the settings rules (grid, clamp, refusals) and the panel's edit / send / confirm state | Pure, covered by Node tests; `index.html` only wires it to the inputs. |
| `virtualswim/exposure.js` | Long-exposure maths, as a pure function | Covered by Node tests. The camera code lives in `index.html`. |
| `index.html`, `swim.gif` | Landing page: SWIM explained, links to the viewer | Same look as the viewer, using its bundled font; no scripts. |
| `virtualswim/index.html`, `style.css` | Viewer UI: Web Serial, replay, record, camera | Pitch-black plot, large text, no dependencies. |
| `data/` (local, gitignored) | Measured logs, one folder per session, with a README | Never committed. Label every folder with its build and date; never mix builds. |

## Contracts that span files
- **Changing the stream format** (`spectral_stream.h`) means updating all of these together:
  - `decoder.js`
  - `index.html`, if it uses the new field
  - `test_viewer.js`
  - the fixture (regenerate it)
  - the "Stream format" section of `virtualswim/README.md`

  Bump `"v"` only for incompatible changes.
- **Changing the CSV log** (`F`/`P`/`G` lines in the `.ino`) means updating `swimlog.py`
  (`F_COLS`), `host_sim.cpp`'s `log` mode and `test_logs.py`.
- **Changing colours or brightness** belongs in `kDefaultLook` or in `spectral_render.h`, never
  in the viewer. Then regenerate the fixture.
- **Changing mic geometry** belongs only in `geometry.h`. Then update the numbers in
  `README.md`: ±73.5° at 2 kHz, wrap at 4.90 kHz for 35 mm.
- **Serial commands:**

  | Command | Effect |
  |---|---|
  | `?` | status |
  | `s<centre> <span> <N> <bank> <d\|r> <tick> <ruler s> <major>` optionally followed by ` <s\|w> <L ref Hz> <R ref Hz> <L scale dB> <R scale dB>`, then newline | apply and resend `cfg`. The extended form is not saved (`S` saves). The eight-field form (terminal recovery) means the spectrum, takes the *saved* SWIM fields, saves to EEPROM first and ends any unsaved trial. Restarts follow `sconfig::sameAnalysis`: the mode, the window and the active mode's own fields (band and bank in spectrum, references in SWIM; both references retune at one sample and share one phase when equal, `sdsp::retune`); the decoder's audio continuity uses the same rule. The inactive mode's fields and SWIM scales are display-only (in SWIM a band edit reconfigures the idle analyzer for `cfg`). Restarts happen on audio after any save; colour/ticks/ruler apply at the next column start without a restart (unless the save lost audio). A refused or overlong line changes nothing and sends a JSON `note`. |
  | `S` / `R` | save the live settings to EEPROM (writes only what changed) / go back to the saved ones; both resend `cfg` with `saved` |
  | `l` | CSV log on/off |
  | `v` / `x` | stream on / off |
  | `1`–`9` | frames per column; takes effect at the next column boundary, so no frame is lost |

  The viewer sends `v`, `x`, digits and `s` lines. Keep them single-character and idempotent where
  possible.
- **Timing budget:** the bank's *analysis* at N = 1024 uses about 12 % of each 11.61 ms hop on
  the Teensy 4.0. `?` also reports the whole-frame time (copy, analysis, LEDs, stream, log).
- **Scheduler and gaps:** `sstream::nextFrame` decides wait / process / jump. On a jump the
  firmware calls `Streamer::dropHold()`, so no column spans skipped audio. The viewer finds
  gaps from audio time (uncovered sample ranges), not from `q`; `q` only counts columns lost in
  transit. CSV `F`/`S` lines are dropped and counted when USB has no room; they never block. Don't add per-frame work that risks overruns. `?` reports max and mean µs per frame.

## Build and test
Run all of these from the repository root before you hand work back. All must pass.

The C++ tests:
```bash
cd host && g++ -O2 -std=c++17 -I../spectral_swim host_sim.cpp -o host_sim && ./host_sim test
```
The viewer tests:
```bash
node virtualswim/test_viewer.js
```
The Python tests:
```bash
python3 host/test_logs.py
```
The firmware build, which must have **zero warnings** (needs Teensyduino 1.62 or the teensy
arduino-cli core):
```bash
arduino-cli compile --fqbn teensy:avr:teensy40 spectral_swim
```

To regenerate the fixture after a stream or render change, build and run `make_fixture`:
```bash
cd host && g++ -O2 -std=c++17 -I../spectral_swim make_fixture.cpp -o make_fixture && ./make_fixture > ../virtualswim/fixture_synthetic.jsonl
```
Then check `git diff --stat virtualswim/fixture_synthetic.jsonl`. It should be unchanged
unless you meant to change the output.

To check the viewer in a browser, start the server:
```bash
python3 -m http.server 8765 --bind 127.0.0.1 --directory virtualswim
```
Then open `http://localhost:8765/?replay=fixture_synthetic.jsonl`. Live mode needs Chrome or
Edge (Web Serial) and the wand on USB.

## Theory you need (with the code's conventions)
- **Frames.** Frame N samples at Fs = 44 100 Hz (`AUDIO_SAMPLE_RATE_EXACT` on the
  Teensy 4.0, read from the device). The hop is N/2, and the window is Gaussian with
  σ = N/6. At N = 1024 that means 23 ms windows and 86 frames/s.
- **Lock-in.** Z = 2/Σw · Σ x[n] w[n] e^(−jΦ(τₙ)), with τ measured from the frame centre.
  - The STFT uses Φ = 2πfτ.
  - A chirplet uses Φ = 2πfτ + πκτ², which is κ = 2c in Mann–Haykin notation.
- **Mismatch loss.** ρ = (1+β²)^(−1/4), with β = Δκ/κ₀ and κ₀ = 1/(2πσ_s²).
  - κ₀ is 10.6 kHz/s at N = 1024 and 2.7 kHz/s at N = 2048.
  - The plain STFT loses 3.3 dB at 20 kHz/s.
- **Bank.** The atoms are κ ∈ {0, ±κ₀, ±2κ₀}, stored in the order {0, +κ₀, −κ₀, +2κ₀, −2κ₀}.
  - They take 3 FFTs per channel, because S₋κ[k] = (−1)^k·conj(F_κ[N−k]).
  - The best atom is picked **per peak, not per bin**; per bin would widen steady tones.
  - The logged peak uses log-parabola interpolation.
- **Stereo.** Δφ = arg(Z_L·conj Z_R) = −2πf·d·cosθ/c, with θ = 0 on the R-mic side.
  - The hue is (Δφ+π)/2π, so 0 rad shows as cyan.
  - The LED is white unless both channels clear the floor.

## Status (keep this list current)
**Done and tested on a PC:**
- every host C++ test, the Node viewer tests and the Python log tests;
- the firmware compiles with zero warnings.

**Done on the wand:**
- the old presets, timing and stream rates;
- the earlier build's bench experiments.
- On the current build (GPT, Dec 7, short runs): settings lines over serial, the band clamp,
  EEPROM kept across a firmware reload, save cost (under 0.7 ms), the whole-frame timer at all
  four windows (at most 3.5 ms at N = 2048 against a 23.2 ms hop), the CSV room guard (30 s unread, 0 overruns), the
  ruler's 1 s spacing in the stream, display edits with the stream off, pitch of quiet tones
  and the sign of the sweep colour.
- **The L channel on the current build** (Arnav at the wand): the mics are wired top = L,
  bottom = R. On Dec 7, L read about 9 dB below R, then dropped out for most of a flex test: an
  intermittent lead or joint, which explains GPT's `nan` phase. The leads were resoldered and
  rewired on Dec 9. Since then L has never fallen to the codec floor (three runs, 522 s), and
  at a steady 2 kHz tone 98–100 % of frames have a finite phase (the rest when the tone dipped or
  the phone moved). Phone holds 2 cm from each mic gave R above L by 3.4–4.2 dB, so the firmware
  raises L's line-in level, now by 2 steps (3.0 dB). A hands-off check, flashing each level in
  turn, showed L's quiet level rising 3.0 dB for 2 steps and 6.0 dB for 4. With the tone 15 cm away
  the gap read −2.0 dB at 3 steps and −2.2 at 2: placements vary by about ±1.5 dB between
  sessions. Level 2 is a compromise: it leaves the estimates at −2.2 to +0.8 dB, the smallest
  worst case of any whole step. Three tone positions gave green (−28 to −59°), blue (+58 to +72°)
  and cyan (+15 to +20°), as expected below, above and side-on; the positions were not
  timestamped, so they were sorted by their phase and this is not a bearing check. If the two
  extremes were equally end-on, the L–R phase offset is about +6.5°.
- **Traditional SWIM on the strip** (Dec 9, Arnav at the wand, quiet 2 kHz phone tone, N = 512,
  temporary settings): the red dot responded with L alone; with R on at the same reference both
  dots responded and returned to the middle when the tone paused; both swung on one slow pass
  toward or away from the phone. Whole frame at most 104 µs against the 5.8 ms hop, 0 overruns,
  no new missing blocks. `R` returned to the saved spectrum without an EEPROM write, and bands
  showed again. Repeated on the next image (audio ring moved into `sstream::Ring`): both dots
  and the counters as before, and a spectrum frame log with the phone at the top then bottom
  mic read +71 to +90° then −30 to −34°, so L and R keep their order. With SWIM columns in the
  stream (image `769267ff…`): 172.4 columns/s at N = 512, one hop apart, none lost in SWIM, whole
  frame at most 356 µs, 0 overruns; in live Chrome the traces held a height with the wand still
  and swung when it moved. Not checked: the viewer's
  panel live, Save across a power-off, a measured wavelength.

**Not yet tested on the wand** (added Dec 7, PC-tested only):
- SWIM record and replay from the wand (no frame log in SWIM yet), and the viewer's
  Apply / Save / Revert buttons on hardware (mode-menu visibility and commands were also checked with a simulated serial port; the serial `s`, `R` path was used on the wand, Dec 9);
- bearing at known angles on the current build (the Dec 9 direction check was three positions);
- EEPROM across a full power-off;
- the dimmer ruler pattern (Arnav found the first one too bright);
- the deferred rate change and the overrun jump with `dropHold` (no overrun happened);
- audio-time gap drawing and `cfg` validation in the viewer;
- a real camera in long-exposure mode;
- any stereo experiment on the current build (phase vs angle, like the earlier build's).

**Paper:** an IEEE-style pamphlet on XR audio is being written separately and is not in this
repository.
