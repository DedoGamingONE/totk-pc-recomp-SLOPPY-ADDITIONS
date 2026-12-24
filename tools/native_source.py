"""Our own functions from a native repository, as an optional input of the lift (recomp/gen.py --native DIR@COMMIT).

The repository holds, at the named commit:
  replace/<any name>.txt   one patch table per game version (recomp/patches.py): a `buildid main <id>` line, then `set`
                           and `replace` lines. The table whose build id is that of the ExeFS main is taken.
  src/**/*.c               the functions, every file compiled into the game by tools/build_game.py
  include/                 their headers

Only what the commit holds is read (git archive), never the working tree, so a build names exactly what it was made from.
The commit is a hash, not a branch, for the same reason. gen.py writes the files to <gen>/native and the commit into
<gen>/replace.json, where build_game.py finds them: the lift and the build cannot disagree about the version.

Standard library only, but for recomp/nso.py.
"""
import io
import re
import shutil
import subprocess
import sys
import tarfile
from pathlib import Path, PurePosixPath

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / 'recomp'))
from nso import Nso  # noqa: E402

COMMIT = re.compile(r'[0-9a-f]{7,40}')
TOP = ('replace', 'src', 'include')
KINDS = {'set', 'replace', 'buildid'}   # what a native table may hold: it replaces functions and patches nothing


def git(repo, *args, wrong=None):
    r = subprocess.run(['git', '-C', str(repo), *args], capture_output=True)
    if r.returncode:
        if wrong:
            raise SystemExit(f'--native: {wrong}')
        raise SystemExit(f'--native: {repo}: {r.stderr.decode(errors="replace").strip()}')
    return r.stdout


class Native:
    def __init__(self, repo, commit, files, table):
        self.repo, self.commit, self.files, self.table = repo, commit, files, table

    def sources(self):
        return sorted(p for p in self.files if p.startswith('src/') and p.endswith('.c'))

    def record(self):
        return {'commit': self.commit, 'sources': self.sources()}

    def write(self, out):
        """The commit's src/ and include/ below out. Unchanged files keep their mtime, so they are not compiled again."""
        want = {p: d for p, d in self.files.items() if not p.startswith('replace/')}
        if out.is_dir():
            for old in [p for p in out.rglob('*') if p.is_file()]:
                if old.relative_to(out).as_posix() not in want:
                    old.unlink()
        for p, data in want.items():
            dst = out / p
            if not (dst.is_file() and dst.read_bytes() == data):
                dst.parent.mkdir(parents=True, exist_ok=True)
                dst.write_bytes(data)


def table_kinds(text):
    return [line.split('#', 1)[0].split() for line in text.splitlines() if line.split('#', 1)[0].split()]


def load(spec, main_nso):
    """The Native of DIR@COMMIT for the game version of main_nso; stops with the reason when there is none."""
    repo, at, commit = spec.rpartition('@')
    if not at or not repo or not COMMIT.fullmatch(commit):
        raise SystemExit(f'--native {spec}: expected <folder>@<commit hash>, at least 7 digits (a branch name can move)')
    if not Path(repo).is_dir():
        raise SystemExit(f'--native: {repo} is no folder')
    full = git(repo, 'rev-parse', '--verify', f'{commit}^{{commit}}', wrong=f'{repo} has no commit {commit}').decode().strip()
    present = [t for t in git(repo, 'ls-tree', '--name-only', full).decode().split() if t in TOP]
    files = {}
    if present:
        with tarfile.open(fileobj=io.BytesIO(git(repo, 'archive', '--format=tar', full, *present))) as tar:
            for m in tar:
                name = PurePosixPath(m.name)
                if m.isfile() and '..' not in name.parts and not name.is_absolute():
                    files[m.name] = tar.extractfile(m).read()
                elif not m.isdir() and not m.isfile():
                    raise SystemExit(f'--native: {m.name} in {full[:12]} is no plain file')
    have = Nso(str(main_nso)).build_id.lower().rstrip('0')
    found, others = [], []
    for name in sorted(p for p in files if p.startswith('replace/') and p.endswith('.txt')):
        text = files[name].decode('utf-8')
        lines = table_kinds(text)
        bad = sorted({f[0] for f in lines} - KINDS)
        if bad:
            raise SystemExit(f'--native: {name} in {full[:12]}: {", ".join(bad)} lines are not allowed in a native table')
        ids = [f[2].lower().rstrip('0') for f in lines if f[0] == 'buildid' and len(f) == 3 and f[1] == 'main']
        if len(ids) != 1:
            raise SystemExit(f'--native: {name} in {full[:12]}: needs one `buildid main <build id>` line')
        (found if ids[0] == have else others).append((name, text, ids[0]))
    if len(found) != 1:
        rest = ', '.join(f'{n} ({i})' for n, _, i in others) or 'none'
        many = f'{len(found)} tables ({", ".join(n for n, *_ in found)})' if found else 'no table'
        raise SystemExit(f'--native: commit {full[:12]} has {many} for this version of the game (main build id {have}); '
                         f'for others: {rest}')
    name, text, _ = found[0]
    if not any(f[0] == 'replace' for f in table_kinds(text)):
        raise SystemExit(f'--native: {name} in {full[:12]} replaces no function')
    return Native(repo, full, files, (f'{full[:12]}:{name}', text))


def main():
    """native_source.py DIR@COMMIT EXEFS: what the lift would take."""
    n = load(sys.argv[1], Path(sys.argv[2]) / 'main')
    print(f'{n.table[0]}: {sum(f[0] == "replace" for f in table_kinds(n.table[1]))} functions, {len(n.sources())} sources')


if __name__ == '__main__':
    shutil.which('git') or sys.exit('git not found on PATH')
    main()
