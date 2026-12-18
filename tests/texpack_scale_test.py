"""Exercise runtime/texpack_scale.c, the TexToGo shrinking behind the Texture packs tab's "Make a 1440p copy".

Compiles the production module with tests/texpack_scale_test.c and runs its built-in cases, which need no game files:

    python tests/texpack_scale_test.py --cc <clang> --out build/texpack_scale_test

With --pack <a pack's RomFS/TexToGo folder> it also shrinks every texture there in memory, checks each result against
its source frame by frame and prints the copy's size. Nothing is written outside --out.
"""
import argparse
import subprocess
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default="clang")
    parser.add_argument("--source", type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--pack", type=Path)
    args = parser.parse_args()
    source = args.source.resolve()
    out = args.out.resolve()
    if not any(out.is_relative_to(source / folder) for folder in ("build", "generated")):
        parser.error("--out must be under the selected source's build/ or generated/")
    out.mkdir(parents=True, exist_ok=True)
    executable = out / "texpack_scale_test.exe"
    subprocess.run([
        args.cc, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror",
        "-I", str(source / "runtime"),
        str(Path(__file__).with_suffix(".c")), str(source / "runtime/texpack_scale.c"),
        "-o", str(executable),
    ], check=True)
    subprocess.run([str(executable)] + ([str(args.pack)] if args.pack else []), cwd=out, check=True)


if __name__ == "__main__":
    main()
