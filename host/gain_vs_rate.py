#!/usr/bin/env python3
"""Headline experiment: chirplet-bank peak gain over the STFT versus chirp rate.

Usage: python3 gain_vs_rate.py run_k5000.log run_k10000.log ... [--plot gain.pdf]

Each log is one run with the chirplet bank on with the frame log on ("l"),
while the phone plays chirp_k<rate>.wav. Name the log k<rate>.log
(e.g. k20000.log); a log without k<rate> in its name (e.g. tone.log) is the
steady-tone control. Each F line holds the stationary (kappa=0) and best-atom
amplitude from the SAME frame, so the per-frame ratio needs no delay fit and
is insensitive to the absolute level.

Frames near the triangle turnarounds (1 kHz and 3 kHz) are dropped: there the
sweep reverses inside the window, so it is not a linear chirp and the theory
does not apply. A frame is kept if its peak frequency lies more than
rate * 2 sigma (the IF change over +-2 sigma) inside 1..3 kHz.

Theory (ideal Gaussian, linear chirp of rate k, atoms at 0, +-k0, +-2k0):
  loss(b) = (1 + b^2)^(-1/4),  b = (k - k_atom)/k0
  gain_dB = 20 log10( max_atom loss((k - k_atom)/k0) / loss(k/k0) )
"""
import argparse
import re
import numpy as np
from swimlog import read_log


def load(path):
    """Settings and frames of one gain log (swimlog.read_log), which must have the bank on."""
    P, _, F = read_log(path)
    if P is not None and P[7] != 1:
        raise ValueError("chirplet bank disabled; capture the gain experiment with the bank on")
    return P, F


def gain_stats(P, F, k, lo=1000.0, hi=3000.0, min_amp=0.003):
    """Bank gain over the STFT (dB) on frames on a linear part of a sweep at k Hz/s:
    mean, within-run standard error (frames overlap, so it understates run-to-run
    spread), frame count. Frames within k * 2 sigma of a turnaround are dropped."""
    margin = k * 2 * P[3]                              # Hz; 0 for the steady-tone control
    ok = (F[:, 3] > min_amp) & (F[:, 5] > min_amp) & (F[:, 4] > lo + margin) & (F[:, 4] < hi - margin)
    g = 20 * np.log10(F[ok, 5] / F[ok, 3])
    return (g.mean(), g.std(ddof=1) / np.sqrt(len(g)), len(g)) if len(g) > 1 else (np.nan, np.nan, len(g))


def theory_db(k, k0, atoms=(0, 1, -1, 2, -2)):
    loss = lambda b: (1 + b * b) ** -0.25
    return 20 * np.log10(max(loss((k - a * k0) / k0) for a in atoms) / loss(k / k0))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("logs", nargs="+")
    ap.add_argument("--min-amp", type=float, default=0.003)
    ap.add_argument("--plot")
    ap.add_argument("--lo", type=float, default=1000.0, help="chirp low turnaround, Hz")
    ap.add_argument("--hi", type=float, default=3000.0, help="chirp high turnaround, Hz")
    a = ap.parse_args()
    rows = []
    for path in a.logs:
        try:
            P, F = load(path)
        except ValueError as e:
            ap.error(f"{path}: {e}")
        if P is None or len(F) == 0:
            print(f"{path}: no P/F lines, skipped"); continue
        m = re.search(r"k(\d+)", path.split("/")[-1])
        k = float(m.group(1)) if m else 0.0          # no k<rate> in name = steady-tone control
        g, se, n = gain_stats(P, F, k, a.lo, a.hi, a.min_amp)
        if n < 2:
            print(f"{path}: too few linear-sweep frames, skipped"); continue
        rows.append((k, P[4], int(P[1]), g, se, n, theory_db(k, P[4]), path))
    rows.sort()
    print(f"{'rate Hz/s':>10} {'k/k0':>6} {'N':>5} {'gain dB':>8} {'+-SE':>6} {'frames':>7} {'theory':>7}  log")
    for k, k0, N, m, se, n, th, path in rows:
        print(f"{k:10.0f} {k/k0:6.2f} {N:5d} {m:8.2f} {se:6.2f} {n:7d} {th:7.2f}  {path}")
    if a.plot and rows:
        if len({(r[1], r[2]) for r in rows}) > 1:
            ap.error("a single theory curve requires matching N and kappa0; plot each setting separately")
        import matplotlib
        matplotlib.use("Agg")
        # Vector output by file extension (.pdf/.svg recommended): embed fonts as
        # TrueType in PDF, keep text as text in SVG. Axis labels follow
        # "quantity / unit" (IEEE/ISO 80000).
        matplotlib.rcParams.update({"pdf.fonttype": 42, "svg.fonttype": "none"})
        import matplotlib.pyplot as plt
        k0 = rows[0][1]
        kk = np.linspace(0, max(r[0] for r in rows) * 1.1 + 1, 300)
        fig, ax = plt.subplots(figsize=(3.5, 2.4))
        ax.plot(kk / 1e3, [theory_db(x, k0) for x in kk], "k-", lw=1, label="theory (ideal Gaussian)")
        ax.errorbar([r[0] / 1e3 for r in rows], [r[3] for r in rows], yerr=[r[4] for r in rows],
                    fmt="o", ms=4, capsize=2, label="measured")
        ax.set_xlabel("Chirp rate / (kHz/s)"); ax.set_ylabel("Bank gain over STFT / dB")
        ax.set_title(f"$N$ = {rows[0][2]}, $\\kappa_0$ = {k0/1e3:.1f} kHz/s", fontsize=8)
        ax.legend(fontsize=7); ax.grid(alpha=0.3)
        fig.tight_layout(); fig.savefig(a.plot, dpi=300)
        print("saved", a.plot)


if __name__ == "__main__":
    main()
