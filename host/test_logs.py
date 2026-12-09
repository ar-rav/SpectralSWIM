"""Tests for the CSV log reader and the bench scripts. Run: python3 host/test_logs.py"""
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

import numpy as np

from gain_vs_rate import load
from stereo_angle import phase_stats
from swimlog import read_log


class GainCaptureTest(unittest.TestCase):
    header = "P,44100,1024,512,0.003870,10626.7,2000,3000,1\n"
    frames = "F,0,512,2000,.1,2000,.14,1,10627\nF,1,1024,2010,.1,2010,.14,1,10627\n"

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.path = Path(tmp.name) / "k20000.log"

    def test_repeated_header_preserves_frames(self):
        self.path.write_text((self.header + self.frames) * 2)
        self.assertEqual(len(load(self.path)[1]), 4)

    def test_settings_switch_is_reported_in_either_order(self):
        off = self.header[:-2] + "0\n"
        for first, second in [(off, self.header), (self.header, off)]:
            self.path.write_text(first + self.frames + second + self.frames)
            with self.assertRaisesRegex(ValueError, "settings changed"):
                load(self.path)

    def test_bank_off_cannot_be_reported_as_a_gain_measurement(self):
        self.path.write_text(self.header[:-2] + "0\n" + self.frames)
        result = subprocess.run([sys.executable, Path(__file__).with_name("gain_vs_rate.py"), self.path],
                                capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("chirplet bank disabled", result.stderr)

    def test_mixed_windows_cannot_share_a_theory_curve(self):
        self.path.write_text(self.header + self.frames)
        other = self.path.with_name("k10000.log")
        other.write_text("P,44100,2048,1024,0.007740,2656.7,2000,3000,1\n" + self.frames)
        plot = self.path.with_suffix(".pdf")
        result = subprocess.run([sys.executable, Path(__file__).with_name("gain_vs_rate.py"),
                                 self.path, other, "--plot", plot], capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("plot each setting separately", result.stderr)
        self.assertFalse(plot.exists())


class LogReaderTest(unittest.TestCase):
    """swimlog.read_log, shared by gain_vs_rate.py and stereo_angle.py."""
    P = "P,44100,1024,512,0.003870,10626.7,2000,3000,1\n"

    def read(self, text):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        path = Path(tmp.name) / "a90.log"
        path.write_text(text)
        return read_log(path)

    def test_geometry_padding_and_cut_lines(self):
        P, d, F = self.read("F,9,9,9,9,9,9,9,9\n" + self.P + "G,0.0350,along-stick,2026-12-07\n"
                            "F,0,512,2000,.1,2000,.14,0,0\nF,1,1024,20\n")   # before P; short; cut off
        self.assertEqual(d, (0.035, "along-stick", "2026-12-07"))
        self.assertEqual(F.shape, (1, 11))
        self.assertTrue(np.isnan(F[0, 9]))

    def test_one_mic_and_mismatched_frames_are_not_scored(self):
        good = "F,{q},0,2000,.1,2000,.1,0,0,0,{ph},17\n"            # LED 17 = 1957 Hz, peak 2000 Hz
        lines = [good.format(q=q, ph=30) for q in range(5)]
        lines += [good.format(q=5, ph="nan"), "F,6,0,1000,.1,1000,.1,0,0,0,-90,17\n"]
        P, _, F = self.read(self.P + "".join(lines))
        f, mean, sd, n = phase_stats(P, F)
        self.assertEqual((n, round(mean, 6), round(f)), (5, 30.0, 2000))

    def test_bands_a_tenth_apart_are_different_settings(self):
        # Settings are in tenths of a hertz, so the firmware logs the band to 0.01 Hz (%.2f);
        # rounded to whole hertz these two headers were identical and their frames merged.
        fmt = "P,44100.00000,1024,512,0.003870,10626.7,{c},3000.00,1\n"
        frames = "F,0,512,2000,.1,2000,.14,0,0\n"
        with self.assertRaisesRegex(ValueError, "settings changed"):
            self.read(fmt.format(c="2000.10") + frames + fmt.format(c="2000.20") + frames)
        P, _, F = self.read(fmt.format(c="2000.10") + frames + fmt.format(c="2000.10") + frames)
        self.assertEqual((P[5], len(F)), (2000.1, 2))

    def test_geometry_change_within_a_capture_is_an_error(self):
        with self.assertRaisesRegex(ValueError, "geometry changed"):
            self.read(self.P + "G,0.0350,along-stick,2026-12-07\nG,0.0500,across-stick,x\n")

    def test_frames_without_settings_are_an_error_not_an_empty_log(self):
        with self.assertRaisesRegex(ValueError, "no P line"):
            self.read("F,0,512,2000,.1,2000,.14,0,0\n")             # log was already on: no P printed
        self.assertEqual(self.read("")[2].shape, (0, 11))         # a truly empty capture is not an error

    # Hand-written in the Dec 9 session recorder's format (host seconds, tab, serial line), with
    # its status chatter; the numbers are illustrative, not measured.
    RECORDED = ("1.053\tsettings unchanged; save 0 us, audio short 0 samples\n"
                "1.054\tP,44100.00000,1024,512,0.003870,10626.7,2000.00,3000.00,1\n"
                "1.054\tG,0.0350,along-stick,2026-12-07\n"
                "1.054\tinput: L -49.6 dBFS rms, peak 555 | R -43.9 dBFS rms, peak 872\n"
                "1.060\tF,100,51200,2001.2,0.01200,2001.0,0.01300,0,0,1398,61.5,17\n"
                "1.072\tF,101,51712,2000.8,0.01100,2000.9,0.01200,0,0,1398,nan,17\n"
                "1.083\ttiming: analysis max 1399 us, mean 1398 us\n")

    def test_recorder_prefix_is_read_and_chatter_ignored(self):
        P, G, F = self.read(self.RECORDED)
        self.assertEqual(P[1], 1024)
        self.assertEqual(G, (0.035, "along-stick", "2026-12-07"))
        self.assertEqual(F.shape, (2, 11))
        self.assertEqual(F[0, 9], 61.5)
        self.assertTrue(np.isnan(F[1, 9]))                     # gated phase stays nan, the frame stays
        plain = "".join(l.split("\t", 1)[1] + "\n" for l in self.RECORDED.splitlines())   # a plain serial capture
        self.assertEqual(self.read(plain)[2].shape, (2, 11))

    def test_recorder_reconnect_must_be_split(self):
        with self.assertRaisesRegex(ValueError, "split the file"):
            self.read(self.RECORDED + "5.000\t# USB dropped\n7.000\t# USB back\n" + self.RECORDED)

    def test_unknown_line_format_is_an_error_not_zero_frames(self):
        with self.assertRaisesRegex(ValueError, "unknown line format"):
            self.read(self.RECORDED.replace("\t", " | "))           # some other prefix: nothing parses


class AngleSpacingTest(unittest.TestCase):
    """stereo_angle.py scores one mic build at a time: never one theory curve across builds."""

    def run_angle(self, logs):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        paths = []
        for name, text in logs.items():
            p = Path(tmp.name) / name; p.write_text(text); paths.append(p)
        return subprocess.run([sys.executable, Path(__file__).with_name("stereo_angle.py"), *paths],
                              capture_output=True, text=True)

    frames = "".join(f"F,{q},0,2000,.1,2000,.1,0,0,0,10,17\n" for q in range(6))
    G35 = "G,0.0350,along-stick,2026-12-07\n"

    def test_old_and_new_logs_together_are_refused(self):
        r = self.run_angle({"a90.log": LogReaderTest.P + self.G35 + self.frames,
                            "a0.log": LogReaderTest.P + self.frames})
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("different mic builds", r.stderr)
        self.assertIn("a0.log", r.stderr)
        self.assertNotIn("RMS", r.stdout)

    def test_empty_capture_does_not_choose_the_geometry(self):
        r = self.run_angle({"a90.log": LogReaderTest.P + self.frames, "a0.log": LogReaderTest.P,
                            "a180.log": LogReaderTest.P + self.G35})      # empty: skipped, not mixed
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("no mic geometry", r.stdout)


if __name__ == "__main__":
    unittest.main()
