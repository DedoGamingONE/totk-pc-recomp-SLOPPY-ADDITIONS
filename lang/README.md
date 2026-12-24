# Community translations

Menu translations written by players, one `<language code>.txt` per language. `tools/build_game.py` builds each
file in this folder into the game, and the menu credits its `@translators` under General → Community translations.
How to write one, the rules and how a file gets here: [docs/translating.md](../docs/translating.md).

A file with only the header lines (`@language`, `@name`, `@translators`) credits people whose texts were merged into the
built-in translation in `runtime/ui_text_langs*.c`, as `zh-Hans.txt` does.

Check a file before adding it: `python tools/lang_file.py check lang/<code>.txt`.
