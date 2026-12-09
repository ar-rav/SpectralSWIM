// geometry.h -- microphone geometry of the current build (single source).
//
// Read by the firmware (sent with the virtualSWIM stream), the host tests, and
// host/stereo_angle.py (default --d). The DSP itself never needs it: the LED
// hue is the measured L-R phase, arg(Z_L conj(Z_R)).
//
// Build of Dec 7, 2026: both microphone centres lie on the line through the
// LEDs, so the L->R baseline runs ALONG the stick. Acoustic-centre spacing 35 mm.
//   broadside (perpendicular to the stick, all round it): zero phase, cyan
//   endfire (off either end of the stick): +-360 f d / c degrees
//     = +-73.5 deg at 2 kHz; unambiguous below c/(2d) = 4.90 kHz.
// theta is measured from the stick axis: 0 = toward the R-mic end, 180 = toward
// the L-mic end. L is the upper mic, at the foot of the LED strip; R is the lower one,
// on the electronics plate (wiring per Arnav, Dec 7; a fingertip rub on each agreed).
// So theta = 0 points down past the plate, 180 up along the LEDs.
//
// Earlier build (every bench result and the slides; Dec 2 logs, not published):
// mics across the stick's width, 4.5-5 cm apart (d = 0.05 m nominal, 4.0 cm fitted).
#pragma once

namespace geom {
constexpr float MIC_SPACING_M = 0.035f;   // acoustic-centre spacing, current build
constexpr float SPEED_OF_SOUND = 343.0f;  // m/s, about 20 C
constexpr const char* BASELINE = "along-stick";
constexpr const char* BUILD = "2026-12-07";
}  // namespace geom
