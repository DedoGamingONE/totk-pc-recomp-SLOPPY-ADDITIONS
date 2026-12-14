"""Exercise runtime/menu_palette.c: the ten-slot TOTK_MENU_COLORS string and the menu-presets/ files.

Compiles the production module with tests/menu_palette_test.c and runs it in a fresh directory, so the
preset calls make their menu-presets/ folder there and nothing is written into the checkout:

    python tests/menu_palette_test.py --cc <clang> --out build/menu_palette_test

--out must be a new directory under the checkout's build/ or generated/.
"""
import argparse
import subprocess
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default="clang")
    parser.add_argument("--source", type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    source = args.source.resolve()
    out = args.out.resolve()
    if not any(out.is_relative_to(source / folder) for folder in ("build", "generated")):
        parser.error("--out must be under the selected source's build/ or generated/")
    if out.exists():
        parser.error("--out must be a new directory")
    out.mkdir(parents=True)
    executable = out / "menu_palette_test.exe"
    subprocess.run([
        args.cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror",
        "-I", str(source / "runtime"),
        str(Path(__file__).with_suffix(".c")), str(source / "runtime/menu_palette.c"),
        "-o", str(executable),
    ], check=True)
    subprocess.run([str(executable)], cwd=out, check=True)


if __name__ == "__main__":
    main()
