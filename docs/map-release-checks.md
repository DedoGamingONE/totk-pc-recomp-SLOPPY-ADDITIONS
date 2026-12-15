# Compendium map release checks

The release checks of the companion's Compendium map, as the map plan asks (PLAN-companion "Packaged release
checks"). Each scenario lists what proved it, split into fixture tests, real-input checks and the packaged layout.
The feature audit is [map-feature-audit.md](map-feature-audit.md); the player's page is [companion.md](companion.md).

## Runs

| | Development | Packaged layout |
|---|---|---|
| Revision | `map-release-checks` on main after #151 (1d0d8b76) | the same revision |
| Platform | Windows 11, Python 3.13 | Windows 11, the setup kit's Python 3.14 and Clang |
| Layout | the repository | a v1.4.9 setup kit with this revision's `installer/` and `runtime/` copied in, as `tools/make_release.py` ships them (`installer/` without `launcher/` and `__pycache__`) |
| Inputs | fixtures only | vanilla 1.2.1 and 1.4.3 RomFS; ZGW romfs for 1.2.1 and 1.4.3 (copies, read only); a 1.2.1 save copy with its Hero Path; a copy of a real old map's `map-progress.json` |
| Command | `python tests/companion_map_test.py` | `COMPANION_TEST_ROMFS=<romfs> COMPANION_TEST_ZGW=<zgw romfs> COMPANION_TEST_FOOTPRINT=<footprint.sav> python/python.exe tests/companion_map_test.py` from the kit, with the test file copied under `tests/` |
| Result | 22 passed, 3 skipped (they need real inputs) | 1.2.1: 22 passed. 1.4.3: 21 passed, 1 skipped (the 1.2.1 ZGW is refused on 1.4.3, as it should be) |

The page was checked in headless Helium, a Chromium build, against the packaged layout. Microsoft Edge is not
installed on the test machine, so the page has not been checked in Edge.

## Scenarios

| Scenario | Result | Evidence |
|---|---|---|
| Clean vanilla | Pass | test_clean_start_touches_no_mod_files traces file access with Python audit hooks. It covers a fresh state folder, starting with no input, the map page's calls, then a real RomFS opened and its chests read. 224 events, all in the kit, the RomFS, the state folder, Python and the temp folder. None names ZGW, the old map, `app.asar` or Zelda Dungeon. Passed on 1.2.1 and 1.4.3. test_isolation_recovery_and_same_version_replacement makes every such probe fail during a vanilla start. Real landmarks open on both versions (test_real_vanilla). |
| Missing input | Pass | The same isolation test: no input answers 422 with "Choose the vanilla romfs folder…" and stores nothing. A damaged input keeps the working map; a valid folder recovers it. |
| Full map | Pass | Alignment of Surface, Sky and Depths is in the audit's tables. test_real_vanilla checks the layer and the map art under seven landmarks on both versions. |
| ZGW → vanilla → ZGW | Pass | test_real_zgw_overlay_round_trip on both versions: ZGW-only chests disappear in vanilla and return with the same fingerprint. Marks on ZGW-only chests stay stored by their `ZGW/` IDs while vanilla is shown. A browser run checked the link card in both modes (#148). |
| Rapid or failed switches | Pass | test_rapid_switches_keep_the_newest_or_the_working_map: a slow ZGW load answered after a newer vanilla choice is dropped. A newer choice that fails keeps the map shown before both. In the browser, vanilla, ZGW and vanilla picked in quick succession end on vanilla. The stored choice is vanilla, the ZGW folder stays offered and **Open vanilla map** stays hidden. |
| Upgrade | Pass | test_old_map_import: the old map's progress and settings import once; a restart keeps marks, choices and the import record; a second import adds nothing. A copy of a real `map-progress.json` imported and resolved its marks (#151). |
| No feed | Pass | With no feed published (the position file a day old), **Follow live position** says "Waiting for a position…". All 1181 Surface places stay listed and the map's status is unchanged. test_old_missing_and_stale_feed covers missing and stale feeds. |
| Package contents | Pass | test_package_has_no_developer_paths_or_data: the shipped companion holds only code, page files and the Leaflet licence. No file is over 300 KB, and none holds an absolute developer path. `tools/check_content.py` guards game content. |
| Frame time | Not run | See below. |
| Native file dialogs | Not run | The RomFS, ZGW and old-map pickers are Tk dialogs in a process of their own. The checks called the routes behind them directly. Clicking each dialog once needs a person. |

## Frame time

The map adds no work to the game unless the player follows the live position. Each present calls
`coords_feed_tick` (runtime/ui/menu.cpp). With the feed off, that call reads one setting and one atomic flag.
With the companion following, it also samples Link's position five times a second and hands the text to a
worker thread without waiting (a try-lock). The file is written on that worker. A worker checks the request
file twice a second, off the present thread.

The plan's target is under 0.5 ms per frame. A measured A/B (`--quiet`, feed requested and not) has not been
run: another thread's game was running on the test machine, and timings come only from quiet runs.

## Not covered

- Edge and the native dialogs, above.
- Linux desktop: the companion's Linux path has its own checks (companion_test); the map was not opened on Linux.
- A full release build (`tools/make_release.py --zip`) was not made for these checks; the packaged layout above
  is the kit a release ships, with this revision's files.
