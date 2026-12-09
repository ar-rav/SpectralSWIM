"""Read the wand's CSV frame log (serial command "l"), for the bench scripts.

  P,fs,N,hop,sigma_s,kappa0,centre,span,bank     analysis settings (repeated after a settings change)
  G,d,baseline,build                             mic geometry (logs from Dec 7 on)
  F,frame,centre,stat_f,stat_amp,best_f,best_amp,atom,kappa,us,lr_deg,led

Lines may carry a recorder prefix, host seconds and a tab ("12.345<TAB>F,..."), as the Dec 9
session recorder writes them; plain serial captures have none. A recorder's "# USB dropped"
marks a reconnect: such a file must be split there before scoring.
"""
import re

import numpy as np

F_COLS = 11   # numbers after "F"; lr_deg is nan unless both mics hear the sound
_PREFIX = re.compile(r"^\d+(\.\d*)?\t")   # optional recorder prefix: host seconds, tab
_LOOKS_LIKE_F = re.compile(r"(^|[\s,])F,\d")


def _floats(fields):
    try:
        return [float(x) for x in fields]
    except ValueError:
        return None                     # a line cut off by the serial port


def read_log(path):
    """Return (P, G, F): the settings, the mic geometry (d_m, baseline, build) from the G
    lines (None in logs from before Dec 7), and an n x F_COLS array of frames (missing
    trailing fields are nan). Frames before the first P line are ignored. One log holds one
    setting and one geometry: a P or G line that differs raises, and so do frames with no
    P line at all (the log was already on when the capture began)."""
    P, G, F, unset, unread = None, None, [], 0, 0
    with open(path, errors="ignore") as stream:
        for line in stream:
            line = _PREFIX.sub("", line.strip(), count=1)
            if line.startswith("# USB dropped"):
                raise ValueError(f"{path}: the recorder reconnected during capture; split the file at '# USB dropped'")
            f = line.split(",")
            if f[0] == "P" and len(f) == 9 and (p := _floats(f[1:])):
                if P is not None and p != P:
                    raise ValueError("analysis settings changed during capture; supply one setting per log")
                P = p
            elif f[0] == "G" and len(f) >= 2 and (g := _floats(f[1:2])):
                geom = (g[0], f[2] if len(f) > 2 else "", f[3] if len(f) > 3 else "")
                if G is not None and geom != G:
                    raise ValueError(f"mic geometry changed during capture: {G} then {geom}")
                G = geom
            elif f[0] == "F" and len(f) >= 9 and (row := _floats(f[1:1 + F_COLS])):
                if P is None:
                    unset += 1
                else:
                    F.append(row + [np.nan] * (F_COLS - len(row)))
            elif _LOOKS_LIKE_F.search(line):
                unread += 1
    if not F and unread:
        raise ValueError(f"{path}: {unread} lines look like frames but none could be read (unknown line format)")
    if P is None and unset:
        raise ValueError(f"{unset} frames but no P line: press l twice during the capture so the settings are logged")
    return P, G, np.array(F).reshape(-1, F_COLS)
