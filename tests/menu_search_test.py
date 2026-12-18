"""Build and run tests/menu_search_test.cpp against runtime/ui/menu_search.cpp (the F1 menu's fuzzy search).

Usage: python tests/menu_search_test.py [--cxx clang++] --out build/menu-search-test
"""
import argparse
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="clang++")
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    out = args.out.resolve()
    if not any(out.is_relative_to(ROOT / folder) for folder in ("build", "generated")):
        parser.error("--out must be under build/ or generated/")
    out.mkdir(parents=True, exist_ok=True)
    exe = out / "menu_search_test.exe"
    subprocess.run([args.cxx, "-std=gnu++17", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT / "runtime"),
                    str(ROOT / "tests/menu_search_test.cpp"), str(ROOT / "runtime/ui/menu_search.cpp"), "-o", str(exe)],
                   check=True)
    subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
