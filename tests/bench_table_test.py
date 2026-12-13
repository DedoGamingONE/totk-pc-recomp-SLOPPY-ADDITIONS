"""Unit tests for tools/bench_table.py (R08.1 community performance table generator)."""
from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))

import bench_table as bt  # noqa: E402


SAMPLE_STD = """# TotK Recomp Community Performance Report
report_format: 1
timestamp_utc: 2026-12-13T18:00:00Z
build: 1.4.4+abc1234
game_version: 1.2.1
os: Windows 11 24H2
gpu: NVIDIA GeForce RTX 4090
driver: NVIDIA 572.16 (Vulkan 1.4.303)
cpu: AMD Ryzen 9 9950X3D (32 threads)
ram_gb: 64.0
output_resolution: 3840x2160
render_scale: 100%
preset: Desktop High / 4K
upscaler: dlss (quality)
frame_gen: off
fps_cap: 60
vsync: mailbox
zgw: yes
mods: 1 active (includes ZGW)
duration_s: 60.0
game_frames: 3600
generated_frames: 0
avg_fps: 60.0
shown_fps: 60.0
low_1_fps: 58.8
low_01_fps: 55.6
avg_frame_ms: 16.67
max_frame_ms: 21.40
spike_threshold_ms: 50.0
spikes: 0
peak_vram_mb: 8420
vram_total_mb: 24564
vram_source: vk_memory_budget
shader_warmup: no
shaders_translated: 0
shader_wait_ms: 0.0
"""

SAMPLE_WARMUP = SAMPLE_STD.replace("2026-12-13T18:00:00Z", "2026-12-13T18:05:00Z").replace(
    "shader_warmup: no", "shader_warmup: yes"
).replace("avg_fps: 60.0", "avg_fps: 54.2")


class BenchTableTest(unittest.TestCase):
    def test_pasted_issue_body_matches_attached_file(self) -> None:
        pasted = (
            "### Benchmark location\n\nLookout Landing (standard 60 s standing spot)\n\n"
            "### Benchmark report (totk-bench-*.txt)\n\n```text\n"
            + SAMPLE_STD
            + "```\n"
        )
        r_file, err1 = bt.parse_report_text(SAMPLE_STD, "file.txt")
        r_paste, err2 = bt.parse_report_text(pasted, "issue.md")
        self.assertEqual(err1, [])
        self.assertEqual(err2, [])
        assert r_file is not None and r_paste is not None
        self.assertEqual(bt.render_markdown([r_file]), bt.render_markdown([r_paste]))

    def test_separates_nonstandard_and_warmup_runs(self) -> None:
        r_std, e1 = bt.parse_report_text(SAMPLE_STD, "std.txt")
        r_warm, e2 = bt.parse_report_text(SAMPLE_WARMUP, "warm.txt")
        self.assertEqual(e1, [])
        self.assertEqual(e2, [])
        assert r_std is not None and r_warm is not None
        self.assertTrue(r_std.standard)
        self.assertFalse(r_warm.standard)
        md = bt.render_markdown([r_std, r_warm])
        self.assertIn("shader warm-up", md)
        self.assertIn("<details>", md)
        self.assertIn("60.0", md.split("<details>")[0])
        self.assertIn("54.2", md.split("<details>")[1])

    def test_flags_malformed_and_duplicates_and_private_paths(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            td = Path(tmp)
            (td / "a.txt").write_text(SAMPLE_STD, encoding="utf-8")
            (td / "b.txt").write_text(SAMPLE_STD, encoding="utf-8")
            (td / "bad.txt").write_text("report_format: 1\ngpu: Test\n", encoding="utf-8")
            (td / "priv.txt").write_text(
                SAMPLE_STD.replace("NVIDIA GeForce RTX 4090", r"C:\Users\alice\gpu"),
                encoding="utf-8",
            )
            accepted, errors, dups = bt.collect_reports([td])
            self.assertEqual(len(accepted), 1)
            self.assertEqual(len(dups), 1)
            self.assertEqual(len(errors), 2)
            self.assertTrue(any("missing required fields" in e for e in errors))
            self.assertTrue(any("local user path" in e for e in errors))

    def test_escapes_markdown_cells(self) -> None:
        tricky = SAMPLE_STD.replace("NVIDIA GeForce RTX 4090", "GPU | <Test> \\ 1")
        rep, errs = bt.parse_report_text(tricky, "tricky.txt")
        self.assertEqual(errs, [])
        assert rep is not None
        md = bt.render_markdown([rep])
        self.assertIn(r"GPU \| &lt;Test&gt; \\ 1", md)

    def test_readme_update_idempotent_and_preserves_surrounding_text(self) -> None:
        readme = (
            "# Title\n\nUnrelated intro.\n\n"
            f"{bt.START_MARKER}\nold stuff\n{bt.END_MARKER}\n\n"
            "## Footer\nKeep this untouched.\n"
        )
        rep, _ = bt.parse_report_text(SAMPLE_STD, "std.txt")
        assert rep is not None
        table = bt.render_markdown([rep])
        once = bt.update_readme_text(readme, table)
        twice = bt.update_readme_text(once, table)
        self.assertEqual(once, twice)
        self.assertIn("Unrelated intro.", once)
        self.assertIn("## Footer\nKeep this untouched.", once)
        self.assertNotIn("old stuff", once)


if __name__ == "__main__":
    unittest.main()
