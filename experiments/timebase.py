# SPDX-License-Identifier: GPL-3.0-only
"""Reference checks for a half-open timeline. No media or external packages."""

from bisect import bisect_right
from fractions import Fraction
import unittest


def sample_boundary(frame: int, fps: Fraction, hz: int) -> int:
    """Map a nonnegative frame boundary to its nearest sample, ties upward."""
    if frame < 0 or fps <= 0 or hz <= 0:
        raise ValueError("Invalid timeline coordinates")
    numerator = frame * hz * fps.denominator
    return (2 * numerator + fps.numerator) // (2 * fps.numerator)


def displayed_frame(pts: tuple[int, ...], end: int, tick: int) -> int | None:
    """Look up a tick in validated, strictly increasing presentation timestamps."""
    if not pts or tick < pts[0] or tick >= end:
        return None
    return bisect_right(pts, tick) - 1


class TimebaseChecks(unittest.TestCase):
    def test_four_hours(self):
        for rate in (Fraction(24000, 1001), Fraction(30000, 1001),
                     Fraction(60000, 1001), Fraction(25), Fraction(60)):
            for hz in (44100, 48000, 96000):
                with self.subTest(rate=rate, hz=hz):
                    last = int(rate * 4 * 3600)
                    end = sample_boundary(last, rate, hz)
                    self.assertLessEqual(abs(end - last * hz / rate), Fraction(1, 2))

    def test_adjacent_edits_partition_audio(self):
        rate = Fraction(30000, 1001)
        cuts = [sample_boundary(i, rate, 48000) for i in range(10001)]
        sizes = [b - a for a, b in zip(cuts, cuts[1:])]
        self.assertEqual(set(sizes), {1601, 1602})
        self.assertEqual(sum(sizes), 16016000)
        # Rounding one frame and repeating it adds 4,000 samples here.
        self.assertEqual(sizes[0] * len(sizes) - sum(sizes), 4000)

    def test_vfr_with_negative_origin(self):
        pts = (-15, 20, 45, 99)
        expected = [None, 0, 0, 1, 2, 3, None]
        actual = [displayed_frame(pts, 120, t) for t in (-16, -15, 19, 20, 98, 119, 120)]
        self.assertEqual(actual, expected)

    def test_half_sample_tie(self):
        self.assertEqual(sample_boundary(1, Fraction(2), 1), 1)

    def test_reject_invalid_coordinates(self):
        for frame, rate, hz in ((-1, 25, 48000), (1, 0, 48000), (1, 25, 0)):
            with self.assertRaises(ValueError):
                sample_boundary(frame, Fraction(rate), hz)


if __name__ == "__main__":
    unittest.main(verbosity=2)
