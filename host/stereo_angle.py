#!/usr/bin/env python3
"""Stereo direction test: measured L-R phase vs plane-wave theory.

Usage: python3 stereo_angle.py a0.log a45.log a90.log a135.log a180.log [--d 0.035] [--plot angle.pdf]

The default spacing --d comes from spectral_swim/geometry.h (the current build: 35 mm,
mics on the LED line, baseline along the stick). The Dec 2 logs (not published)
were taken with the EARLIER build (mics across the stick, 4.5-5 cm): analyse them with --d 0.05.

Each log: frame log on ("l") while the phone plays tone_2000.wav at angle theta.
The firmware is not calibrated, so the two mics' fixed phase mismatch is
removed here: the broadside (90 deg) measurement, where theory is 0, is used
as the zero reference (disable with --no-zero).
The angle comes from the file name (a<degrees>). theta is measured between the
L->R mic baseline and the direction TO the source: theta = 0 means the source
is on the R-mic side (R hears it first), 90 = broadside, 180 = L side. With the
current build the baseline runs along the stick: 0 = off the R-mic end of the
wand, 90 = perpendicular to the stick, 180 = off the L-mic end.

Theory (firmware convention: L-R phase = arg(Z_L conj(Z_R)), plane wave):
  dphi = -360 * f * d * cos(theta) / c   degrees   (R hears it first, so L lags)
Unambiguous for f < c / (2 d): 4.90 kHz at d = 35 mm (3.43 kHz at the old 5 cm).
"""
import argparse
import os
import re
import numpy as np
from swimlog import read_log


def default_spacing():
    """MIC_SPACING_M from spectral_swim/geometry.h, the single source of the geometry."""
    h = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "spectral_swim", "geometry.h")
    try:
        m = re.search(r"MIC_SPACING_M\s*=\s*([0-9.]+)f?", open(h).read())
        return float(m.group(1))
    except (OSError, AttributeError):
        return 0.035


def phase_stats(P, F, min_amp=0.003):
    """(median frequency Hz, circular mean deg, circular s.d. deg, frames) of the logged L-R
    phase. Scores only frames where both mics heard the sound (phase not nan) and the phase
    LED matches the logged peak frequency, so phase and frequency describe one component."""
    pitch = P[6] / 35
    led_hz = P[5] + (F[:, 10] - 17.5) * pitch            # LED whose phase was logged
    ok = (F[:, 3] > min_amp) & np.isfinite(F[:, 9]) & (np.abs(led_hz - F[:, 2]) <= pitch)
    R = np.mean(np.exp(1j * np.deg2rad(F[ok, 9]))) if ok.any() else np.nan
    return (np.median(F[ok, 2]) if ok.any() else np.nan, np.rad2deg(np.angle(R)),
            np.rad2deg(np.sqrt(-2 * np.log(abs(R)))), int(ok.sum()))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("logs", nargs="+")
    ap.add_argument("--d", type=float,
                    help="mic acoustic-centre spacing, m (default: the log's G line, else geometry.h)")
    ap.add_argument("--c", type=float, default=343.0, help="speed of sound, m/s")
    ap.add_argument("--min-amp", type=float, default=0.003)
    ap.add_argument("--plot")
    ap.add_argument("--no-zero", action="store_true", help="do not reference to the 90 deg log")
    a = ap.parse_args()
    rows, builds = [], {}                                   # geometry -> files using it
    for path in a.logs:
        m = re.search(r"a(\d+)", path.split("/")[-1])
        if not m:
            print(f"{path}: name must contain a<degrees>, skipped"); continue
        th = float(m.group(1))
        try:
            P, G, F = read_log(path)
        except ValueError as e:
            ap.error(f"{path}: {e}")
        if P is None or not len(F):
            print(f"{path}: no P/F lines (empty capture?), skipped"); continue
        f, mean, circ_std, n = phase_stats(P, F, a.min_amp)
        if n < 5:
            print(f"{path}: too few valid frames"); continue
        rows.append([th, f, mean, circ_std, 0.0, 0.0, n])
        builds.setdefault(G, []).append(path)              # only scored logs choose the geometry
    if not rows:
        print("no usable logs"); return
    if len(builds) > 1:                                    # one theory curve and one zero per build
        detail = "; ".join(f"{g[1] + ' ' + g[2] if g else 'no G line (before Dec 7)'}: "
                           + ", ".join(os.path.basename(p) for p in ps) for g, ps in builds.items())
        ap.error(f"logs come from different mic builds; analyse each build separately ({detail})")
    G = next(iter(builds))
    if a.d is not None:
        d = a.d
    elif G is not None:
        d = G[0]
    else:
        d = default_spacing()
        print(f"logs carry no mic geometry: using d = {d*1e3:.0f} mm from geometry.h "
              "(Dec 2 logs from the earlier build need --d 0.05)")
    a.d = d
    for r in rows:                                           # plane-wave theory and error
        r[4] = -360 * r[1] * d * np.cos(np.deg2rad(r[0])) / a.c
        r[5] = (r[2] - r[4] + 180) % 360 - 180
    rows.sort()
    ref = [r for r in rows if r[0] == 90]
    zeroed = bool(ref) and not a.no_zero
    if zeroed:
        off = ref[0][2]
        print(f"mic phase offset (broadside reading) {off:.1f} deg, subtracted from all angles")
        for r in rows:
            r[2] = (r[2] - off + 180) % 360 - 180
            r[5] = (r[2] - r[4] + 180) % 360 - 180
    print(f"{'theta':>6} {'f Hz':>8} {'meas deg':>9} {'std':>6} {'theory':>7} {'error':>7} {'frames':>7}")
    for r in rows:
        print(f"{r[0]:6.0f} {r[1]:8.1f} {r[2]:9.1f} {r[3]:6.1f} {r[4]:7.1f} {r[5]:7.1f} {r[6]:7d}")
    scored = [r for r in rows if not (zeroed and r[0] == 90)]   # the reference is 0 by construction
    if scored:
        e = np.array([r[5] for r in scored])
        note = " (90 deg excluded: it is the zero reference)" if zeroed else ""
        print(f"RMS error {np.sqrt(np.mean(e**2)):.1f} deg over {len(scored)} angles{note}")
    if a.plot and rows:
        import matplotlib
        matplotlib.use("Agg")
        # Vector output by file extension (.pdf/.svg recommended): embed fonts as
        # TrueType in PDF, keep text as text in SVG. Axis labels follow
        # "quantity / unit" (IEEE/ISO 80000).
        matplotlib.rcParams.update({"pdf.fonttype": 42, "svg.fonttype": "none"})
        import matplotlib.pyplot as plt
        f0 = np.median([r[1] for r in rows])
        tt = np.linspace(0, 180, 181)
        fig, ax = plt.subplots(figsize=(3.5, 2.4))
        ax.plot(tt, -360 * f0 * a.d * np.cos(np.deg2rad(tt)) / a.c, "k-", lw=1,
                label=f"plane wave, $d$ = {a.d*1000:.0f} mm, $f$ = {f0:.0f} Hz")
        ax.errorbar([r[0] for r in rows], [r[2] for r in rows], yerr=[r[3] for r in rows],
                    fmt="o", ms=4, capsize=2, label="measured")
        ax.set_xlabel("Source angle from R-side endfire / °"); ax.set_ylabel("L − R phase / °")
        ax.legend(fontsize=7); ax.grid(alpha=0.3)
        fig.tight_layout(); fig.savefig(a.plot, dpi=300)
        print("saved", a.plot)


if __name__ == "__main__":
    main()
