"""The names of the menu text ids, for community translation files.

A translation file (docs/translating.md) names each string by its id in runtime/ui_text.h (UI_MENU_TITLE = ...). The
runtime maps those names to the enum through ui_text_ids.inc, one X(name) line per id, which this script writes from
the UiTextId enum. tools/build_game.py writes it into the build folder before the runtime compiles, so a new id needs
no second edit; tools/lang_file.py reads the same list. ui_text_shipped.inc carries the repository's lang/*.txt.

    python tools/ui_text_ids.py <out.inc>     write the include
    python tools/ui_text_ids.py --shipped <out.inc>   write the shipped translation files as C strings
    python tools/ui_text_ids.py --list        print the names
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
HEADER = ROOT / 'runtime' / 'ui_text.h'


def id_names(header=HEADER):
    """Every UiTextId enumerator in declaration order, without the range markers (UI_MENU_FIRST, UI_MENU_LAST_ID,
    UI_TEXT_COUNT): each id has one name, the one a translation file uses."""
    text = Path(header).read_text(encoding='utf-8')
    m = re.search(r'typedef\s+enum\s*\{(.*?)\}\s*UiTextId\s*;', text, re.S)
    if not m:
        raise SystemExit(f'ui_text_ids: no UiTextId enum in {header}')
    body = re.sub(r'/\*.*?\*/', '', m.group(1), flags=re.S)
    body = re.sub(r'//[^\n]*', '', body)
    names = []
    for item in body.split(','):
        name = item.split('=')[0].strip()
        if not name:
            continue
        if not re.fullmatch(r'[A-Z][A-Z0-9_]*', name):
            raise SystemExit(f'ui_text_ids: cannot read enumerator {item.strip()!r}')
        if name not in ('UI_TEXT_COUNT', 'UI_MENU_FIRST', 'UI_MENU_LAST_ID'):
            names.append(name)
    return names


def include_text(names):
    return ('/* Written by tools/ui_text_ids.py from runtime/ui_text.h; read by runtime/ui_text_user.c. */\n' +
            ''.join(f'X({n})\n' for n in names))


LANG_DIR = ROOT / 'lang'


def c_literal(text):
    """text as adjacent C string literals, one per line of the file."""
    out = []
    for line in text.splitlines(keepends=True):
        esc = line.replace('\\', '\\\\').replace('"', '\\"').replace('\r', '').replace('\n', '\\n')
        out.append(f'"{esc}"')
    return '\n    '.join(out) or '""'


def shipped_text(lang_dir=LANG_DIR):
    """The translation files the repository ships (lang/*.txt), as {"name", "text"} rows for runtime/ui_text_user.c:
    community translations reach every install inside the runtime, with no Setup step."""
    rows = []
    for f in sorted(Path(lang_dir).glob('*.txt')) if Path(lang_dir).is_dir() else ():
        rows.append(f'{{"{f.name}",\n    {c_literal(f.read_text(encoding="utf-8-sig"))}}},\n')
    return ('// Written by tools/ui_text_ids.py from the lang folder; read by runtime/ui_text_user.c.\n' + ''.join(rows))


def main(argv):
    if argv[1:] == ['--list']:
        print('\n'.join(id_names()))
        return 0
    shipped = argv[1:2] == ['--shipped']
    if shipped:
        argv = argv[1:]
    if len(argv) != 2:
        print(__doc__)
        return 2
    out = Path(argv[1])
    text = shipped_text() if shipped else include_text(id_names())
    if not out.exists() or out.read_text(encoding='utf-8') != text:
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_text(text, encoding='utf-8', newline='\n')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
