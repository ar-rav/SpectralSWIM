#!/usr/bin/env python3
"""Generate test sounds to play from a phone/laptop (the wand has no speaker).

  chirp_k<rate>.wav  triangle sweep 1000->3000->1000 Hz at |rate| Hz/s, 15 s
  tone_2000.wav      2 kHz tone: steady-tone control and stereo direction test, 30 s
  cal_sweep.wav      slow 0.5->3.5 kHz sweeps (whole-axis visual check), 10 s

Play at a moderate volume with any "sound enhancement"/EQ turned off.
"""
import sys
import wave
import numpy as np

FS_OUT = 48000
AMP = 0.5


def write(name, x):
    fade = int(0.02 * FS_OUT)
    env = np.ones_like(x)
    env[:fade] = np.linspace(0, 1, fade)
    env[-fade:] = np.linspace(1, 0, fade)
    y = np.round(32767 * AMP * x * env).astype(np.int16)
    with wave.open(name, "wb") as w:
        w.setnchannels(1); w.setsampwidth(2); w.setframerate(FS_OUT)
        w.writeframes(y.tobytes())
    print("wrote", name)


def from_freq(f):
    return np.sin(2 * np.pi * np.cumsum(f) / FS_OUT)


def main(outdir="."):
    for rate in (2000, 5000, 10000, 15000, 20000, 30000, 40000):
        t = np.arange(int(15 * FS_OUT)) / FS_OUT
        T = 2 * (3000 - 1000) / rate
        u = np.mod(t, T)
        f = np.where(u < T / 2, 1000 + rate * u, 3000 - rate * (u - T / 2))
        write(f"{outdir}/chirp_k{rate}.wav", from_freq(f))
    t = np.arange(int(30 * FS_OUT)) / FS_OUT
    write(f"{outdir}/tone_2000.wav", np.sin(2 * np.pi * 2000 * t))
    t = np.arange(int(10 * FS_OUT)) / FS_OUT
    f = 500 + 1500 * np.mod(t, 2.0)          # 0.5 -> 3.5 kHz every 2 s
    write(f"{outdir}/cal_sweep.wav", from_freq(f))


if __name__ == "__main__":
    main(*sys.argv[1:])
