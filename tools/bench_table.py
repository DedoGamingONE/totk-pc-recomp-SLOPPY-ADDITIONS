"""Generate the README Community performance table from reviewed totk-bench-*.txt reports.

Usage:
    python tools/bench_table.py <report_or_dir>... [--readme README.md] [--write] [--check]

Each input may be a raw `totk-bench-*.txt` file or a GitHub issue export containing the
`report_format: 1` key-value block. The script validates required fields, flags malformed
or duplicate runs, escapes Markdown table cells, groups standard runs by GPU and output
resolution, keeps nonstandard or shader-warmup runs in a separate table, and replaces only
the `<!-- BENCH_TABLE_START -->` .. `<!-- BENCH_TABLE_END -->` block in README.md.
"""
from __future__ import annotations

import argparse
import re
import sys
from dataclasses import dataclass
from pathlib import Path

START_MARKER = "<!-- BENCH_TABLE_START -->"
END_MARKER = "<!-- BENCH_TABLE_END -->"

REQUIRED_KEYS = (
    "report_format",
    "build",
    "game_version",
    "gpu",
    "cpu",
    "output_resolution",
    "render_scale",
    "preset",
    "frame_gen",
    "zgw",
    "mods",
    "duration_s",
    "avg_fps",
    "low_1_fps",
    "low_01_fps",
    "spikes",
    "shader_warmup",
)

FLOAT_KEYS = ("duration_s", "avg_fps", "shown_fps", "low_1_fps", "low_01_fps", "avg_frame_ms", "max_frame_ms")
INT_KEYS = ("report_format", "game_frames", "generated_frames", "spikes")

# Detect accidental Windows/Unix paths or email-like identifiers that should never appear in published reports.
_PRIVATE_RE = re.compile(
    r"(?:[A-Za-z]:\\Users\\|/home/[^/\s]+|/Users/[^/\s]+|C:\\Documents and Settings\\)",
    re.IGNORECASE,
)


@dataclass(frozen=True)
class BenchReport:
    source: str
    fields: dict[str, str]
    standard: bool
    nonstandard_reasons: tuple[str, ...]

    @property
    def dedup_key(self) -> tuple[str, ...]:
        f = self.fields
        return (
            f.get("timestamp_utc", ""),
            f.get("build", ""),
            f.get("game_version", ""),
            f.get("gpu", ""),
            f.get("cpu", ""),
            f.get("output_resolution", ""),
            f.get("render_scale", ""),
            f.get("frame_gen", ""),
            f.get("avg_fps", ""),
            f.get("low_1_fps", ""),
            f.get("low_01_fps", ""),
        )


def escape_cell(value: str) -> str:
    """Escape a value for safe inclusion in a single Markdown table cell."""
    text = str(value or "").replace("\r", " ").replace("\n", " ").strip()
    text = text.replace("\\", "\\\\").replace("|", "\\|").replace("<", "&lt;").replace(">", "&gt;")
    return re.sub(r"\s+", " ", text)


def parse_report_text(text: str, source: str = "<input>") -> tuple[BenchReport | None, list[str]]:
    """Parse one benchmark report (raw file or pasted inside a GitHub issue body)."""
    errors: list[str] = []
    fields: dict[str, str] = {}
    in_block = False

    for raw_line in text.splitlines():
        line = raw_line.strip()
        if not line or line.startswith("```") or line.startswith("#"):
            continue
        if ":" not in line:
            continue
        key, val = line.split(":", 1)
        key = key.strip().lower()
        val = val.strip()
        if key == "report_format":
            in_block = True
        if in_block or key in REQUIRED_KEYS or key in (
            "timestamp_utc", "os", "driver", "ram_gb", "upscaler", "fps_cap", "vsync",
            "game_frames", "generated_frames", "shown_fps", "avg_frame_ms", "max_frame_ms",
            "spike_threshold_ms", "peak_vram_mb", "vram_total_mb", "vram_source",
            "shaders_translated", "shader_wait_ms", "scene",
        ):
            if _PRIVATE_RE.search(val):
                errors.append(f"{source}: field '{key}' contains a local user path")
            fields[key] = val

    if not fields:
        return None, [f"{source}: no benchmark report fields found"]

    missing = [k for k in REQUIRED_KEYS if not fields.get(k)]
    if missing:
        errors.append(f"{source}: missing required fields: {', '.join(missing)}")

    if fields.get("report_format") not in ("1",):
        errors.append(f"{source}: unsupported report_format '{fields.get('report_format', '')}'")

    for k in FLOAT_KEYS:
        v = fields.get(k)
        if v and v != "unavailable":
            try:
                num = float(v)
                if num < 0:
                    errors.append(f"{source}: negative numeric field '{k}': {v}")
            except ValueError:
                errors.append(f"{source}: invalid float for '{k}': {v}")

    for k in INT_KEYS:
        v = fields.get(k)
        if v and v != "unavailable":
            try:
                num = int(v)
                if num < 0:
                    errors.append(f"{source}: negative integer field '{k}': {v}")
            except ValueError:
                errors.append(f"{source}: invalid integer for '{k}': {v}")

    if errors:
        return None, errors

    reasons: list[str] = []
    dur = float(fields["duration_s"])
    if dur < 55.0 or dur > 65.0:
        reasons.append(f"duration {dur:.1f}s != 60s")
    if fields.get("shader_warmup", "").lower() == "yes":
        reasons.append("shader warm-up")
    if fields.get("frame_gen", "off").lower() != "off":
        reasons.append(f"frame gen ({fields['frame_gen']})")
    if fields.get("scene", "").lower() not in ("", "lookout landing", "lookout landing (standard 60 s standing spot)"):
        reasons.append(f"scene: {fields['scene']}")

    return BenchReport(
        source=source,
        fields=fields,
        standard=(len(reasons) == 0),
        nonstandard_reasons=tuple(reasons),
    ), []


def _res_sort_key(res: str) -> tuple[int, int, str]:
    m = re.match(r"^(\d+)\s*[xX×]\s*(\d+)$", res.strip())
    if m:
        w, h = int(m.group(1)), int(m.group(2))
        return (-(w * h), -w, res)
    return (0, 0, res)


def _format_mods(fields: dict[str, str]) -> str:
    zgw = fields.get("zgw", "no").lower() == "yes"
    mods = fields.get("mods", "none")
    if zgw and "zgw" not in mods.lower():
        return f"ZGW ({mods})" if mods != "none" else "ZGW"
    return mods


def _format_fps(fields: dict[str, str]) -> str:
    avg = fields.get("avg_fps", "unavailable")
    fg = fields.get("frame_gen", "off").lower() != "off"
    shown = fields.get("shown_fps")
    if fg and shown and shown != "unavailable":
        return f"{avg} ({shown} shown)"
    return avg


def _render_rows(reports: list[BenchReport], include_notes: bool) -> list[str]:
    ordered = sorted(
        reports,
        key=lambda r: (
            r.fields["gpu"].lower(),
            _res_sort_key(r.fields["output_resolution"]),
            r.fields["game_version"],
            r.fields["build"],
            r.fields["cpu"].lower(),
            -float(r.fields["avg_fps"]) if r.fields["avg_fps"] != "unavailable" else 0.0,
        ),
    )
    if include_notes:
        lines = [
            "| GPU | Resolution | CPU | Build / Game | Preset & scale | FG | Mods | Avg FPS | 1% / 0.1% low | Note |",
            "|---|---|---|---|---|---|---|---:|---:|---|",
        ]
    else:
        lines = [
            "| GPU | Resolution | CPU | Build / Game | Preset & scale | FG | Mods | Avg FPS | 1% / 0.1% low |",
            "|---|---|---|---|---|---|---|---:|---:|",
        ]
    for r in ordered:
        f = r.fields
        build_game = f"{f['build']} / {f['game_version']}"
        preset_scale = f"{f['preset']} ({f['render_scale']})"
        lows = f"{f['low_1_fps']} / {f['low_01_fps']}"
        cells = [
            escape_cell(f["gpu"]),
            escape_cell(f["output_resolution"]),
            escape_cell(f["cpu"]),
            escape_cell(build_game),
            escape_cell(preset_scale),
            escape_cell(f["frame_gen"]),
            escape_cell(_format_mods(f)),
            escape_cell(_format_fps(f)),
            escape_cell(lows),
        ]
        if include_notes:
            cells.append(escape_cell(", ".join(r.nonstandard_reasons)))
        lines.append("| " + " | ".join(cells) + " |")
    return lines


def render_markdown(reports: list[BenchReport]) -> str:
    """Render the Markdown block that replaces START_MARKER..END_MARKER in README.md."""
    if not reports:
        return (
            "_No reviewed community benchmark runs published yet. "
            "Record a 60-second run at Lookout Landing with **Ctrl+F11** "
            "(or **F1 → Screen → Community benchmark**) and submit it via the "
            "**Performance report** issue form._"
        )

    standard = [r for r in reports if r.standard]
    nonstandard = [r for r in reports if not r.standard]

    parts: list[str] = []
    if standard:
        parts.extend(_render_rows(standard, include_notes=False))
    else:
        parts.append("_No standard 60-second runs published yet._")

    if nonstandard:
        parts.append("")
        parts.append("<details>")
        parts.append("<summary>Nonstandard, frame-generation, or shader-warmup runs</summary>")
        parts.append("")
        parts.extend(_render_rows(nonstandard, include_notes=True))
        parts.append("")
        parts.append("</details>")

    return "\n".join(parts)


def collect_reports(inputs: list[Path]) -> tuple[list[BenchReport], list[str], list[str]]:
    """Load, validate, and deduplicate reports from files or directories."""
    files: list[Path] = []
    for p in inputs:
        if p.is_dir():
            files.extend(sorted(p.glob("*.txt")))
            files.extend(sorted(p.glob("*.md")))
        elif p.is_file():
            files.append(p)
        else:
            return [], [f"Input path not found: {p}"], []

    accepted: list[BenchReport] = []
    errors: list[str] = []
    duplicates: list[str] = []
    seen: dict[tuple[str, ...], str] = {}

    for fp in files:
        text = fp.read_text(encoding="utf-8", errors="replace")
        rep, errs = parse_report_text(text, source=str(fp))
        if errs:
            errors.extend(errs)
            continue
        assert rep is not None
        if rep.dedup_key in seen:
            duplicates.append(f"{fp}: duplicate of {seen[rep.dedup_key]}")
            continue
        seen[rep.dedup_key] = str(fp)
        accepted.append(rep)

    return accepted, errors, duplicates


def update_readme_text(readme_text: str, table_md: str) -> str:
    """Replace only the text between START_MARKER and END_MARKER."""
    s_idx = readme_text.find(START_MARKER)
    e_idx = readme_text.find(END_MARKER)
    if s_idx < 0 or e_idx < 0 or e_idx < s_idx:
        raise ValueError(f"README is missing {START_MARKER} ... {END_MARKER} markers")
    before = readme_text[: s_idx + len(START_MARKER)]
    after = readme_text[e_idx:]
    return f"{before}\n{table_md}\n{after}"


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Generate the README Community performance table.")
    ap.add_argument("inputs", nargs="*", type=Path, help="Benchmark .txt/.md files or folders")
    ap.add_argument("--readme", type=Path, default=Path("README.md"), help="Target README.md")
    ap.add_argument("--write", action="store_true", help="Write the updated table into README.md")
    ap.add_argument("--check", action="store_true", help="Exit non-zero if README.md differs")
    args = ap.parse_args(argv)

    reports, errors, duplicates = collect_reports(args.inputs)
    for err in errors:
        print(f"ERROR: {err}", file=sys.stderr)
    for dup in duplicates:
        print(f"WARNING (duplicate): {dup}", file=sys.stderr)

    table_md = render_markdown(reports)

    if args.write or args.check:
        old_text = args.readme.read_text(encoding="utf-8")
        new_text = update_readme_text(old_text, table_md)
        if args.check:
            if old_text != new_text:
                print(f"{args.readme} Community performance block is out of date.", file=sys.stderr)
                return 1
            return 1 if errors else 0
        args.readme.write_text(new_text, encoding="utf-8")
        print(f"Updated {args.readme} with {len(reports)} report(s).")
    else:
        print(table_md)

    return 1 if errors else 0


if __name__ == "__main__":
    raise SystemExit(main())
