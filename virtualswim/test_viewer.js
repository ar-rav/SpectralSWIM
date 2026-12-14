// Node acceptance checks on the synthetic fixture, through the same decoder the viewer uses.
// Run: node virtualswim/test_viewer.js
const fs = require('fs'), path = require('path');
const {VSDecoder, parseRgb} = require('./decoder.js');
const lines = fs.readFileSync(path.join(__dirname, 'fixture_synthetic.jsonl'), 'utf8').split('\n');
let fails = 0;
const check = (ok, msg) => { console.log((ok ? 'ok:   ' : 'FAIL: ') + msg); if (!ok) fails++; };

const d = new VSDecoder(), frames = [], cfgs = [], gaps = [];
for (const l of lines) for (const ev of d.feed(l)) {
  if (ev.type === 'frame') frames.push(ev.frame);
  if (ev.type === 'cfg') cfgs.push(ev.cfg);
  if (ev.type === 'gap') gaps.push(ev);
}
d.feed('F,1,2,3'); d.feed('preset 1/4: N=1024'); d.feed('{bad json');
check(d.bad === 1, `non-JSON log lines ignored, broken JSON counted (${d.bad})`);
check(cfgs.length === 2 && cfgs[0].hue === 'direction' && cfgs[1].hue === 'rate',
      `two configurations: ${cfgs.map(c => `preset ${c.preset} ${c.hue}`).join(', ')}`);
check(cfgs.every(c => c.src === 'synthetic'), 'fixture is labelled synthetic');
check(cfgs[0].d === 0.035 && cfgs[0].baseline === 'along-stick', `geometry carried: d = ${cfgs[0].d} m, ${cfgs[0].baseline}`);
check(gaps.length === 1 && gaps[0].missing === 10, `one gap of ${gaps[0] && gaps[0].missing} lost frames`);
const mono = frames.every((f, i) => i === 0 || f.s > frames[i - 1].s);
check(mono, 'device timestamps strictly increase');
const sameCfg = (f, i) => i > 0 && f.cfg === frames[i - 1].cfg && f.q === frames[i - 1].q + 1;
const hopOk = frames.every((f, i) => !sameCfg(f, i) || f.s - frames[i - 1].s === f.cfg.hop);
check(hopOk, 'consecutive frames under one configuration are exactly one hop apart in device time');
const cut = frames.findIndex((f, i) => i > 0 && f.cfg !== frames[i - 1].cfg);
check(cut > 0 && frames[cut].s - frames[cut - 1].s === frames[cut].cfg.hop && frames[cut].cfg.preset === 0,
      `a colour change from virtualSWIM keeps the measurement running (next column ${frames[cut].s - frames[cut - 1].s} samples on)`);
// raw hex round-trip: decoded colours equal the emitted payload
let same = true;
for (const l of lines) if (l.startsWith('{"t":"f"')) {
  const o = JSON.parse(l), a = parseRgb(o.rgb);
  for (let m = 0; m < 36 && same; m++) {
    const v = parseInt(o.rgb.substr(6 * m, 6), 16);
    same = a[3 * m] === (v >> 16) && a[3 * m + 1] === ((v >> 8) & 255) && a[3 * m + 2] === (v & 255);
  }
}
check(same, 'decoded colours, order and values equal the emitted payload');

const peak = f => { let m = 0; for (let i = 1; i < 36; i++) if ((f.db[i] ?? -999) > (f.db[m] ?? -999)) m = i; return m; };
const within = (a, b) => frames.filter(f => f.cfg.hue === 'direction' && f.t >= a && f.t <= b);
const tone = within(0.3, 1.9).map(peak);
check(tone.every(m => m === tone[0]), `steady tone: brightest LED constant (LED ${tone[0]}) -> horizontal band`);
const glide = within(2.2, 4.9).map(peak);
const rises = glide.every((m, i) => i === 0 || m >= glide[i - 1]);
check(rises && glide[glide.length - 1] > glide[0] + 20, `rising glide: brightest LED climbs ${glide[0]} -> ${glide[glide.length - 1]}`);
const move = within(5.3, 8.3);
const mm = move.map(peak), ph = move.map((f, i) => f.ph[mm[i]]);
check(mm.every(m => Math.abs(m - mm[0]) <= 1), `moving source: band stays at LED ${mm[0]}±1`);
check(ph[0] > 55 && ph[ph.length - 1] < -55 && ph.every((p, i) => i === 0 || p <= ph[i - 1] + 3),
      `moving source: phase falls ${ph[0]}° -> ${ph[ph.length - 1]}° (hue changes at fixed height)`);
const rate = frames.filter(f => f.cfg.hue === 'rate');
const ks = new Set(rate.map(f => f.k[peak(f)]).filter((k, i) => rate[i].db[peak(rate[i])] !== null));
check([-2, -1, 0, 1, 2].every(k => ks.has(k)), `sweep-rate colour shows all five atoms: ${[...ks].sort().join(', ')}`);
// Time ruler: one mark per second of audio, each at its tick, every 5th major; nothing else marked.
const marks = frames.filter(f => f.tm), fs0 = cfgs[0].fs;
check(marks.length >= 10 && marks.every((f, i) => f.tm.s === (i + 1) * fs0 && Math.abs(f.s - f.tm.s) <= f.cfg.hop),
      `ruler marks at every second of audio, inside their column (${marks.length})`);
check(marks.every(f => f.tm.major === ((f.tm.s / fs0) % 5 === 0)) && marks.some(f => f.tm.major),
      'every 5th ruler mark is major');
check(cfgs.every(c => c.flash === 1 && c.flashMajor === 5) && !frames.some(f => f.ind), 'cfg carries the ruler; no preset indicator');
// Decode the bundled demo through the same stream path as the spectrum fixture.
{
  const fixture = fs.readFileSync(path.join(__dirname, 'fixture_swim.js'), 'utf8');
  const replay = require('node:vm').runInNewContext(fixture + '\nVSSwimFixture');
  const decoder = new VSDecoder(), dots = [];
  let hasGap = false;
  for (const line of replay.split('\n')) for (const event of decoder.feed(line)) {
    if (event.type === 'frame') dots.push(event.frame);
    if (event.type === 'gap') hasGap = true;
  }
  const c = dots[0]?.cfg;
  check(c?.mode === 'swim' && c.src === 'synthetic' && c.ref.every(f => f === 2000),
        'traditional demo uses two matched 2 kHz references and is labelled synthetic');
  check(dots.length > 570 && !hasGap && !decoder.bad && dots.every((f, i) =>
        f.sw?.every(Boolean) && (i === 0 || f.s - dots[i - 1].s === c.hop)),
        'traditional demo has both dots and consecutive stream columns');
  const traceError = Math.max(...dots.map(({s, sw}) => {
    const cycles = 0.125 + 0.6 * Math.max(0, Math.min(5.5, s / c.fs - 0.75));
    const offset = c.ref[0] * c.d / c.c;
    return Math.max(...sw.map(([inPhase], ch) =>
      Math.abs(inPhase - 0.8 * Math.cos(2 * Math.PI * (cycles + ch * offset)))));
  }));
  check(traceError < 0.01, 'holding and moving the simulated wand produce the expected in-phase traces');
  check(dots.some(({rgb}) => rgb.some((v, i) => v > 0 && i % 3 === 0)) &&
        dots.some(({rgb}) => rgb.some((v, i) => v > 0 && i % 3 === 2)),
        'traditional demo carries red and blue dots from the firmware renderer');
}

// Old recordings (preset firmware) still replay: ind marks the preset indicator, no ruler.
{
  const old = JSON.parse(lines.find(l => l.startsWith('{"t":"cfg"')));
  delete old.flash; delete old.flashMajor; old.preset = 3;
  const d4 = new VSDecoder(), fr = [];
  for (const l of [JSON.stringify(old), `{"t":"f","q":1,"s":512,"p":3,"ind":1,"rgb":"${'1'.repeat(216)}","db":[],"ph":[],"k":[]}`])
    for (const e of d4.feed(l)) if (e.type === 'frame') fr.push(e.frame);
  check(fr.length === 1 && fr[0].ind && fr[0].tm === null && fr[0].cfg.preset === 3, 'old preset recording: indicator kept, no ruler');
}
// Reset only on a reboot (frame counter goes back), not on a column time that steps back.
{
  const d2 = new VSDecoder(), cfgLine = lines.find(l => l.startsWith('{"t":"cfg"'));
  const col = (q, s) => `{"t":"f","q":${q},"s":${s},"p":1,"rgb":"${'0'.repeat(216)}","db":[],"ph":[],"k":[]}`;
  const types = [cfgLine, col(10, 5000), cfgLine, col(11, 4800), col(3, 900)].flatMap(l => d2.feed(l).map(e => e.type));
  check(types.join() === 'cfg,frame,cfg,frame,reset,frame', `decoder resets on a reboot only (${types.join()})`);
}
// Gaps come from audio time, so an acquisition jump with no lost column still shows, a
// rate change keeps continuity, and a preset change (fresh audio by design) does not.
{
  const base = JSON.parse(lines.find(l => l.startsWith('{"t":"cfg"')));
  const cfgL = o => JSON.stringify(Object.assign({}, base, o));
  const col = (q, s) => `{"t":"f","q":${q},"s":${s},"p":1,"rgb":"${'0'.repeat(216)}","db":[],"ph":[],"k":[]}`;
  const run = ls => { const d3 = new VSDecoder(), g = []; for (const l of ls) for (const e of d3.feed(l)) if (e.type === 'gap') g.push(e); return {d3, g}; };
  const H = base.hop;                                              // every = 4: columns 4 hops apart
  // GPT's case: last column ends at frame 3, one hop skipped, next four good frames end at 8
  let r = run([cfgL({every: 4}), col(3, 1.5 * H + 512), col(8, 1.5 * H + 512 + 5 * H)]);
  check(r.g.length === 1 && r.g[0].missing === 0 && Math.abs(r.g[0].toS - r.g[0].fromS - H) < 1e-9,
        `skipped hop inside a 4-frame column shows as ${r.g[0] && (r.g[0].toS - r.g[0].fromS)} samples of no data, 0 columns lost`);
  r = run([cfgL({every: 1}), col(10, 5000), cfgL({every: 4}), col(15, 5000 + H / 2 + 2 * H + 4 * H)]);
  check(r.g.length === 1 && r.d3.missingS > 0, 'first column after a rate change dropped: still a gap');
  r = run([cfgL({every: 1}), col(10, 5000), cfgL({every: 2}), col(12, 5000 + H / 2 + H)]);
  check(r.g.length === 0, 'rate change with nothing lost: no gap');
  r = run([cfgL({every: 1}), col(10, 5000), cfgL({preset: 3, hue: 'rate'}), col(11, 9000)]);
  check(r.g.length === 0, 'preset change: the jump to fresh audio is not reported missing');
  r = run([cfgL({preset: 0, every: 1}), col(10, 5000), cfgL({preset: 0, f0: 1000, span: 1000}), col(11, 9000)]);
  check(r.g.length === 0, 'new band from virtualSWIM: fresh audio, not reported missing');
  r = run([cfgL({preset: 0, every: 1, flash: 0}), col(10, 5000), cfgL({preset: 0, flash: 1}), col(11, 5000 + 3 * H)]);
  check(r.g.length === 1, 'time-flash change keeps continuity: a real hole after it is still a gap');
  r = run([cfgL({preset: 0, every: 1}), col(10, 5000), cfgL({preset: 0, hue: 'rate'}), col(11, 5000 + 3 * H)]);
  check(r.g.length === 1, 'colour change keeps continuity: a real hole after it is still a gap');
  r = run([cfgL({ledHz: [1, 2]}), col(1, 100), cfgL({}), col(2, 612)]);
  check(r.d3.frames === 1 && r.d3.cfg && r.d3.cfg.ledHz.length === 36, 'invalid cfg ignored until a valid one; its frames dropped');
}
// Long exposure: the brighter light wins as a whole pixel (no colour mixing), dim room
// pixels never enter, and a mark fades to 5 % after one window.
const {accumulate, decayFor} = require('./exposure.js');
const acc = new Float32Array(8);
accumulate(acc, [10, 10, 10, 255, 30, 220, 250, 255], 1, 120);        // cyan LED at pixel 1
accumulate(acc, [10, 10, 10, 255, 200, 40, 40, 255], 1, 120);         // dimmer red there later
check(acc[0] === 0 && acc[4] === 30 && acc[5] === 220 && acc[6] === 250,
      `exposure keeps the brighter cyan pixel unmixed (${[...acc.slice(4, 7)]}) and ignores the dim room`);
check(Math.abs(decayFor(0.04, 10) ** (10 / 0.04) - 0.05) < 1e-6, 'exposure fades to 5 % after one window');
// The page's own exposure clock (it once never advanced, so nothing faded): one bright pixel,
// then darkness for one window at irregular frame times, through the same calls index.html makes.
{
  const {makeClock} = require('./exposure.js');
  const clock = makeClock(), a = new Float32Array(4);
  const dts = [100, 1100, 2100].map(t => clock.tick(t));
  check(dts.join() === '0,1,1', `exposure clock reports real elapsed time (${dts.join(', ')} s)`);
  clock.reset(); clock.tick(0);
  accumulate(a, [200, 200, 200, 255], decayFor(0, 2), 120);
  for (const t of [300, 700, 1500, 2000]) accumulate(a, [0, 0, 0, 255], decayFor(clock.tick(t), 2), 120);
  check(Math.abs(a[0] / 200 - 0.05) < 1e-6, `a mark fades to 5 % after one 2 s window (${(100 * a[0] / 200).toFixed(2)} %)`);
}
// Wand settings (settings.js, the panel's rules and state). The same band cases are pinned in
// host_sim.cpp for spectral_config.h, so the viewer and the wand agree on every number.
{
  const S = require('./settings.js');
  const raw = o => Object.assign({}, S.DEFAULTS, o);
  let c = S.canonical(raw({f0: '0', span: '1000.5'}));
  check(c.why.length === 0 && c.v.f0 === 500.3, `odd-tenth span at 0 Hz: centre ${c.v.f0} (500.3, as on the wand)`);
  check(S.canonical(raw({f0: '2000.05'})).v.f0 === 2000.1, 'a typed half tenth rounds up (2000.05 -> 2000.1), as on the wand');
  c = S.canonical(raw({f0: 22050, span: 999.9}));
  check(c.v.f0 === 21550, `odd-tenth span at the top: centre ${c.v.f0} (21550, as on the wand)`);
  // Every sendable value is a fixed point of send -> echo -> send.
  let stable = true;
  for (const span of [0.1, 0.3, 999.9, 1000.5, 3000, 22049.9, 22050]) for (const f0 of [0, 1, 2000.04, 2000.05, 21000, 22050]) {
    const a = S.canonical(raw({f0, span})).v, parts = S.line(a).trim().slice(1).split(' ');
    const b = S.canonical(raw({f0: parts[0], span: parts[1], n: parts[2], bank: parts[3], hue: parts[4], mark: parts[5], ruler: parts[6], major: parts[7]})).v;
    stable = stable && S.same(a, b) && a.f0 - a.span / 2 >= -1e-9 && a.f0 + a.span / 2 <= S.MAX_HZ + 1e-9;
  }
  check(stable, 'clamped bands survive send -> echo -> send unchanged and stay inside 0..22.05 kHz');
  check(S.canonical(raw({ruler: 0.34})).why.length === 1 && S.canonical(raw({ruler: 0.35})).why.length === 0 &&
        S.canonical(raw({ruler: 0})).why.length === 0, 'ruler: 0 or at least 0.35 s');
  check(S.canonical(raw({span: ''})).why.length > 0 && S.canonical(raw({major: 2.5})).why.length > 0 &&
        S.canonical(raw({span: 'NaN'})).why.length > 0, 'empty, fractional "major every" and NaN refused');
  check(S.line(S.canonical(raw({})).v) === 's2000.00 3000.00 1024 1 d 500.0 1.00 5 s 2000.000 0.000 -30.0 -30.0\n', 'spectrum uses the trial command too');
  // GPT's case: Send defaults, type span 1200 before the echo arrives; the echo must not erase it.
  const echoOf = v => S.fromCfg({f0: v.f0, span: v.span, n: v.n, bank: v.bank, hue: v.hue === 'r' ? 'rate' : 'direction',
                                 markHz: v.mark, flash: v.ruler, flashMajor: v.major, mode: 'spectrum', saved: true,
                                 ref: [v.refL, v.refR], scaleDb: [v.scaleL, v.scaleR]});
  const p = S.makePanel(), def = S.canonical(raw({})).v, edit = S.canonical(raw({span: 1200})).v;
  p.echo(echoOf(def));                                // the wand reports first
  p.edit(); p.send(def); p.edit();                    // Defaults, Send, then type 1200
  check(p.status(true).startsWith('Sent, then edited'), `waiting, with a newer draft: "${p.status(true)}"`);
  check(p.echo(echoOf(def)) === false && p.status(true) === 'Edited, not applied.', 'late echo keeps the newer draft (no refill), "Edited, not applied."');
  p.send(edit);
  check(p.echo(echoOf(def)) === false && p.status(true).startsWith('Sent'), 'an echo of other settings does not confirm the send');
  check(p.echo(echoOf(edit)) === true && p.status(true) === 'Matches the wand, and saved.', 'the matching echo confirms and refills');
  const q = S.makePanel(); q.echo(echoOf(def)); q.edit(); q.send(edit); q.refused();
  check(q.status(true) === 'Edited, not applied.' && q.echo(echoOf(def)) === false, 'a refusal keeps the draft; the next cfg does not overwrite it');
  check(S.makePanel().echo(echoOf(def)) === true, 'with no edits, every cfg from the wand fills the panel');
  // Wait for this port to report a complete configuration.
  const r = S.makePanel(); r.connected();
  check(!r.canSend(true) && r.status(true).startsWith('Connected: waiting'), 'a new port: waiting for the first cfg, Send off');
  r.echo(S.fromCfg({mode: 'swim', ref: [2000], saved: true}));
  check(!r.canSend(true) && !r.canSave(true) && !r.canRevert(true), 'incomplete cfg keeps programming controls disabled');
  r.echo(echoOf(def));
  check(r.canSend(true) && !r.canSend(false) && r.status(true) === 'Matches the wand, and saved.', 'current firmware: Send on, matches');
  r.disconnected(); r.connected();
  check(!r.canSend(true), 'reconnect: waits for the new wand again');
  r.echo(echoOf(def)); r.edit(); r.send(edit); r.refused();
  check(r.status(true) === 'Edited, not applied.' && r.canSend(true), 'a failed write clears the pending send and keeps the draft');
}
// SWIM settings (the same cases are pinned in host_sim.cpp's testSwim).
{
  const S = require('./settings.js');
  const raw = o => Object.assign({}, S.DEFAULTS, o);
  const c = S.canonical(raw({mode: 'w', n: 512, refR: '1500.0005', scaleR: '-42.06'})).v;
  check(c.refR === 1500.001 && c.scaleR === -42.1 && c.mode === 'w', 'SWIM refs on a 1 mHz grid (halves up), scales on 0.1 dB, as on the wand');
  check(S.line(c) === 's2000.00 3000.00 512 1 d 500.0 1.00 5 w 2000.000 1500.001 -30.0 -42.1\n', 'the extended line');
  check(S.line(raw({f0: 22050, span: 22050, n: 2048, mark: 22050, ruler: 3600, major: 1000, mode: 'w', refL: 22049.999,
                    refR: 22049.999, scaleL: -120, scaleR: -120})).length <= 127, 'the longest line fits the wand\'s reader');
  for (const [o, what] of [[{refL: -1}, 'negative ref'], [{refR: 22050}, 'ref at Nyquist'], [{scaleL: 0.1}, 'scale above 0 dB'],
                           [{scaleR: -120.1}, 'scale below -120 dB'], [{mode: 'x'}, 'unknown mode'], [{refL: ''}, 'empty ref']])
    check(S.canonical(raw(o)).why.length > 0, `refused: ${what}`);
  check(S.canonical(raw({refL: 22049.999, scaleL: 0, scaleR: -120})).why.length === 0, 'top ref and scale limits accepted');
  const cfg = {f0: 2000, span: 3000, n: 512, bank: 1, hue: 'direction', markHz: 500, flash: 1, flashMajor: 5,
               mode: 'swim', ref: [2000, 1500.001], scaleDb: [-30, -42.1], saved: false};
  const w = S.fromCfg(cfg);
  check(w.mode === 'w' && w.refR === 1500.001 && S.same(c, w), 'a SWIM echo fills the panel and confirms the send');
  check(!S.same(c, S.fromCfg(Object.assign({}, cfg, {mode: 'spectrum'}))), 'an echo in the other mode does not confirm');
  // A mode switch restarts audio continuity in the decoder.
  const dec = new VSDecoder();
  const base = {t: 'cfg', v: 1, fs: 44100, n: 512, hop: 256, every: 1, ledHz: Array(36).fill(0).map((_, i) => 500 + 100 * i),
                preset: 0, bank: 1, f0: 2000, span: 3500};
  dec.feed(JSON.stringify(Object.assign({}, base, {mode: 'spectrum', ref: [2000, 0]})));
  dec.lastEnd = 1000;
  dec.feed(JSON.stringify(Object.assign({}, base, {mode: 'swim', ref: [2000, 0], scaleDb: [-30, -30]})));
  check(dec.lastEnd === null, 'switching to SWIM starts fresh audio (no false gap)');
  // Apply / Save / Revert: the wand's cfg says whether its live settings are saved.
  const ev = dec.feed(JSON.stringify(Object.assign({}, base, cfg, {mode: 'swim', ref: [2000.002, 0], scaleDb: [-30, -30], saved: false})));
  const echoed = S.fromCfg(ev.find(e => e.type === 'cfg').cfg);
  check(echoed.saved === false, 'the decoder passes "saved" through to the panel');
  const p = S.makePanel();
  p.echo(echoed);
  check(p.canSave(true) && /not saved/.test(p.status(true)), 'unsaved settings: Save and Revert enabled, status says not saved');
  p.echo(Object.assign({}, echoed, {saved: true}));
  check(!p.canSave(true) && /saved\.$/.test(p.status(true)), 'saved settings: Save and Revert disabled');
  // Save stores what the wand runs: it waits while an Apply is unconfirmed or a draft differs.
  {
    const q = S.makePanel(), unsaved = S.fromCfg(cfg);
    q.echo(unsaved);
    const A = Object.assign({}, unsaved, {refL: 2000.123}), B = Object.assign({}, unsaved, {refL: 2000.456});
    q.edit(); q.send(A);
    check(!q.canSave(true), 'Apply A sent, not yet confirmed: Save disabled');
    q.echo(A);
    check(q.canSave(true), 'A confirmed and unsaved: Save enabled');
    q.edit();                                         // B typed, not applied
    check(!q.canSave(true) && q.canRevert(true), 'draft B typed: Save disabled (it would store A), Revert still allowed');
    // Revert -> failed write -> an ordinary cfg: the draft survives.
    q.revertSent();
    check(!q.canSave(true) && !q.canRevert(true) && /Revert sent/.test(q.status(true)), 'Revert pending: both disabled');
    q.revertFailed();
    check(q.echo(A) === false && q.status(true) === 'Edited, not applied.' && q.canSend(true),
          'Revert write failed: the next cfg keeps draft B, and Apply is available again');
    // Revert -> confirmed (saved: true): the draft goes, unless typed after the click.
    q.revertSent();
    check(q.echo(Object.assign({}, unsaved, {saved: true})) === true, 'Revert confirmed: the panel refills from the saved settings');
    q.echo(A); q.edit(); q.revertSent(); q.edit();
    check(!q.canSend(true), 'B typed while Revert is pending: Apply disabled until the wand confirms');
    check(q.echo(Object.assign({}, unsaved, {saved: true})) === false && q.canSend(true) &&
          q.status(true) === 'Edited, not applied.', 'Revert confirmed: B survives and can be applied');
    void B;
  }
}
// Restart table, shared with host_sim.cpp: a dropped stretch after a cfg is a gap only if the
// cfg kept the measurement running (the wand restarts exactly when the row says so).
{
  const base = JSON.parse(lines.find(l => l.startsWith('{"t":"cfg"')));
  const cfgL = o => JSON.stringify(Object.assign({}, base, {preset: 0, every: 1, mode: 'spectrum', ref: [2000, 0],
                                                          scaleDb: [-30, -30]}, o));
  const col = (q, s) => `{"t":"f","q":${q},"s":${s},"p":0,"rgb":"${'0'.repeat(216)}","db":[],"ph":[],"k":[]}`;
  const H = base.hop, n = base.n;
  const rows = [
    ['spectrum: L reference', 'spectrum', {ref: [2001, 0]}, false],
    ['spectrum: centre', 'spectrum', {f0: base.f0 + 500}, true],
    ['spectrum: bank', 'spectrum', {bank: 1 - base.bank}, true],
    ['spectrum: window', 'spectrum', {n: n / 2, hop: H / 2}, true],
    ['spectrum: colour', 'spectrum', {hue: 'rate'}, false],
    ['SWIM: L reference', 'swim', {ref: [2001, 0]}, true],
    ['SWIM: centre', 'swim', {f0: base.f0 + 500}, false],
    ['SWIM: bank', 'swim', {bank: 1 - base.bank}, false],
    ['SWIM: window', 'swim', {n: n / 2, hop: H / 2}, true],
    ['SWIM: L scale', 'swim', {scaleDb: [-20, -30]}, false],
    ['spectrum -> SWIM', 'spectrum', {mode: 'swim'}, true],
    ['SWIM -> spectrum', 'swim', {mode: 'spectrum'}, true],
  ];
  const wrong = rows.filter(([, mode, edit, restart]) => {
    const dec = new VSDecoder(), ev = [];
    for (const l of [cfgL({mode}), col(10, 5000), cfgL(Object.assign({mode}, edit)), col(14, 5000 + 4 * H)])
      ev.push(...dec.feed(l));
    return ev.some(e => e.type === 'gap') === restart;
  }).map(r => r[0]);
  check(wrong.length === 0, `restart table: decoder continuity matches the wand in all 12 rows${wrong.length ? ' (wrong: ' + wrong.join(', ') + ')' : ''}`);
}
// SWIM columns (spectral_stream.h formatSwimColumn): accepted without spectrum fields, sw kept
// per mic (null = reference off), and audio continuity across columns as in spectrum mode.
{
  const S = require('./settings.js');
  const dec = new VSDecoder(), H = 256, rgb = '0'.repeat(6 * 21) + 'ff0000' + '0'.repeat(6 * 14);
  const cfgL = JSON.stringify({t: 'cfg', v: 1, src: 'wand', preset: 0, hue: 'direction', fs: 44100, n: 512, hop: H,
    every: 1, bank: 1, kappa0: 42506.8, f0: 2000, span: 3000, ledHz: Array.from({length: 36}, (_, i) => 500 + i * 3000 / 35),
    mode: 'swim', ref: [2000, 0], scaleDb: [-30, -30], saved: false, ledMax: 64, gamma: 2.2, refDb: -12, rangeDb: 42,
    floorDb: -54, markHz: 500, mark: '000800', flash: 1, flashMajor: 5, d: 0.035, c: 343, baseline: 'along-stick', build: '2026-12-07'});
  const col = (q, s, sw) => JSON.stringify({t: 'f', q, s, p: 0, rgb, sw});
  const incomplete = {...JSON.parse(cfgL), scaleDb: [-30]};
  check(dec.feed(JSON.stringify(incomplete))[0].type === 'note' && dec.cfg === null,
        'an incomplete SWIM configuration is rejected before the legend or panel reads it');
  const ev = [cfgL, col(1, 5000, [[0.4, 0.06], null]), col(2, 5000 + H, [[-0.6, -0.1], null]), col(3, 5000 + 2 * H, 'bad')]
    .flatMap(l => dec.feed(l));
  const fr = ev.filter(e => e.type === 'frame').map(e => e.frame);
  check(fr.length === 3 && fr[0].sw[0][0] === 0.4 && fr[0].sw[1] === null && fr[1].sw[0][1] === -0.1 && fr[2].sw === null &&
        fr[0].rgb[3 * 21] === 255 && fr[0].db.length === 0 && !ev.some(e => e.type === 'gap') && dec.bad === 0,
        'SWIM columns decode: dots in rgb, sw per mic (R off = null, malformed = none), no gap between columns');
  const shown = m => S.FIELDS[m].join(' ');
  check(shown('bank') === 'kind f0 span n hue mark ruler major' && shown('stft') === shown('bank') &&
        shown('swim') === 'kind n refL refR scaleL scaleR',
        `panel fields: spectrum ${shown('bank')}; SWIM ${shown('swim')} (the window serves all three)`);
  // One Mode menu for three kinds; the line still carries mode and bank, and SWIM keeps the bank.
  const kinds = [{mode: 's', bank: 1}, {mode: 's', bank: 0}, {mode: 'w', bank: 1}, {mode: 'w', bank: 0}].map(S.kindOf);
  const back = ['bank', 'stft'].map(k => S.fromKind(k, 0)).concat([S.fromKind('swim', 0), S.fromKind('swim', 1)]);
  check(kinds.join() === 'bank,stft,swim,swim' &&
        JSON.stringify(back) === '[{"mode":"s","bank":1},{"mode":"s","bank":0},{"mode":"w","bank":0},{"mode":"w","bank":1}]',
        'Mode menu: chirplet bank, plain STFT or SWIM; SWIM sends the kept bank, so switching back restores it');
  check(S.disabledOptions('stft').hue.join() === 'r' && S.disabledOptions('bank').hue.length === 0,
        'only plain STFT disables sweep colour');
  const wand = {...S.DEFAULTS, span: 3800, refR: 1450};
  const draft = {...wand, kind: 'swim', mode: 'w', span: '', mark: 250, refR: 1700};
  const swim = S.panelValues(draft, wand);
  check(!swim.why.length && swim.hidden.join() === 'span' && swim.v.span === 3800 && swim.v.mark === 250 &&
        swim.v.refR === 1700 && draft.span === '', 'SWIM Apply uses the live span for a hidden blank and retains valid edits');
  const bank = S.panelValues({...draft, kind: 'bank', mode: 's', span: 3000, refR: -1}, wand);
  check(!bank.why.length && bank.hidden.join() === 'refR' && bank.v.refR === 1450 &&
        S.panelValues({...draft, kind: 'bank', mode: 's'}, wand).why.length > 0,
        'spectrum Apply keeps the wand reference for an invalid hidden edit and rejects a visible blank');
  const all = new Set(['bank', ...S.FIELDS.bank, ...S.FIELDS.swim].map(k => k === 'kind' ? 'mode' : k));
  check(Object.keys(S.DEFAULTS).every(k => all.has(k)), 'every setting is shown in one mode or the other');
}
console.log(fails ? `\n${fails} FAILED` : '\nall passed');
process.exit(fails ? 1 : 0);
