"""Build and run tests/menu_entry_test.cpp against runtime/ui/option_rows.cpp (typing a value in the F1 menu),
and tests/menu_pad_keyboard_test.cpp (a controller and the keyboard used in the same moment).

Usage: python tests/menu_entry_test.py [--cxx clang++] --out build/menu-entry-test
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]
IMGUI = ROOT / "runtime/third_party/imgui"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="clang++")
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    out = args.out.resolve()
    if not any(out.is_relative_to(ROOT / folder) for folder in ("build", "generated")):
        parser.error("--out must be under build/ or generated/")
    out.mkdir(parents=True, exist_ok=True)
    sources = [ROOT / "tests/menu_entry_test.cpp", ROOT / "runtime/ui/option_rows.cpp",
               ROOT / "tests/menu_pad_keyboard_test.cpp",
               *(IMGUI / f"{name}.cpp" for name in ("imgui", "imgui_draw", "imgui_tables", "imgui_widgets"))]

    def build(source):
        obj = out / (source.stem + ".o")
        subprocess.run([args.cxx, "-std=gnu++20", "-O1", "-Wall", "-I", str(ROOT / "runtime"), "-I", str(IMGUI),
                        "-c", str(source), "-o", str(obj)], check=True)
        return str(obj)

    with ThreadPoolExecutor() as pool:
        objects = list(pool.map(build, sources))
    entry, rows, pad, *imgui = objects
    for name, own in (("menu_entry_test", [entry, rows]), ("menu_pad_keyboard_test", [pad])):
        exe = out / f"{name}.exe"
        subprocess.run([args.cxx, *own, *imgui, "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
