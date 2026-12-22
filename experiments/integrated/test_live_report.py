# SPDX-License-Identifier: GPL-3.0-only
"""Verdict tests for live_report on small synthetic device logs."""
import contextlib
import io
from pathlib import Path
import tempfile
import unittest

import live_report


class Verdicts(unittest.TestCase):
    frames = 1800

    def run_case(self, name="short", frames=None, offset=lambda n: 48, skip=(), empty=0,
                 state=True, edit_rows=None, edit_state=None):
        frames = frames or self.frames
        rows, flashes = [], 0
        for n in range(frames):
            if n in skip:
                continue
            flash = int(n % 899 == 7 or n == 107999)
            flashes += flash
            sample = live_report.target(n)
            at = max(0, sample + offset(n))
            rows.append([n, sample, at, round(at / 48 * 1000), flash, at + 48000])
        text = ""
        if state:
            pulses = sum(n % 899 == 7 or n == 107999 for n in range(frames))
            end = live_report.target(frames)
            text = (f"frames={frames} issued={len(rows)} swaps={len(rows)} pulses={pulses} flashes={flashes} "
                    f"samples={end} elapsed_ms={end/48:.3f} min_queue=100 empty={empty} backend=2\n")
        if edit_rows:
            rows = edit_rows(rows)
        if edit_state:
            text = edit_state(text)
        with tempfile.TemporaryDirectory() as folder:
            folder = Path(folder)
            lines = ["frame,target_sample,sample,elapsed_us,flash,queued_until"]
            lines += [",".join(map(str, row)) for row in rows]
            (folder / f"{name}.csv").write_text("\n".join(lines) + "\n", encoding="ascii")
            (folder / f"{name}.txt").write_text(text, encoding="ascii")
            output = io.StringIO()
            with contextlib.redirect_stdout(output):
                status = live_report.check(name, folder)
        return status, output.getvalue()

    def test_success(self):
        self.assertEqual(self.run_case()[0], 0)

    def test_complete_hour_and_short_hour(self):
        self.assertEqual(self.run_case("hour", 108000)[0], 0)
        self.assertEqual(self.run_case("hour", 180)[0], 2)

    def test_missing_marker(self):
        status, text = self.run_case(skip={7})
        self.assertEqual(status, 1)
        self.assertIn("missing_marker", text)

    def test_missing_ordinary_frame_is_reported_without_failing_markers(self):
        status, text = self.run_case(skip={20, 21})
        self.assertEqual(status, 0)
        self.assertIn("missing 2", text)

    def test_absolute_offset(self):
        status, text = self.run_case(offset=lambda n: 21 * 48)
        self.assertEqual(status, 1)
        self.assertIn("absolute_offset", text)
        self.assertNotIn("marker_range", text)

    def test_excessive_range_with_small_endpoint_change(self):
        status, text = self.run_case(offset=lambda n: 6 * 48 if n == 906 else 0)
        self.assertEqual(status, 1)
        self.assertIn("marker_range", text)
        self.assertNotIn("absolute_offset", text)

    def test_empty_queue(self):
        status, text = self.run_case(empty=1)
        self.assertEqual(status, 1)
        self.assertIn("empty_queue", text)

    def test_incomplete_record(self):
        self.assertEqual(self.run_case(state=False)[0], 2)
        self.assertEqual(self.run_case(edit_state=lambda t: t[:40])[0], 2)

    def test_malformed_rows(self):
        self.assertEqual(self.run_case(edit_rows=lambda r: r[:500] + [["x"] * 6] + r[501:])[0], 2)
        self.assertEqual(self.run_case(edit_rows=lambda r: r[:10] + r[9:])[0], 2)
        self.assertEqual(self.run_case(edit_rows=lambda r: r[:100])[0], 2)
        self.assertEqual(self.run_case(edit_rows=lambda r: [])[0], 2)


if __name__ == "__main__":
    unittest.main()
