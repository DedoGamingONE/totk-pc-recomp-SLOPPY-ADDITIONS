# Companion map audit

Inspected [the fork](https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS) at
`89231f5a9e21ac3a9abd08d7f5b762b7ec2452ab`. The legacy entry point in the README runs
`tools/compendium-patcher/Compendium-Patcher.cmd`. Its PowerShell script unpacks the player's
ZGW 1.0.8 portable executable, checks and patches the files listed by the payload, rebuilds
`resources/app.asar` and installs the patched Electron app. Its parent page, entry links, stock
terrain WebP files and chest data depend on that app. The separate map pack builder
`lib/build_markers.py` opens that archive even with a complete vanilla RomFS.
Neither path is a suitable startup probe for the companion.

The editable code below is in `tools/compendium-patcher/payload/files/dist/map-app/assets/complete-map.js`.
The companion keeps Leaflet 1.9.4 (BSD), the world axes and the stock coordinate transform.
It supplies its own controls in the browser window. Only the player's local files supply map art,
placement records and English labels. No third-party tiles, marker lists or game icons ship.
The companion uses vector circles. The patcher remains separate for existing users.

| Interaction | Existing code and input | Vanilla behavior and verification |
| --- | --- | --- |
| Open, pan and zoom | Shared. init, STOCK_CRS, toLatLng and Leaflet. Stock tiles are coupled to Electron. | Open with no running game, pan across a seam, zoom around a selected position. |
| Change layer | Shared. setLayer and hasTile use the selected tile pack. | Check MainField backgrounds against independent placement records before claiming alignment. |
| Filter | Shared. renderFiltersTab reads categories from the marker pack. | Select a category and compare the markers and results. |
| Search and select | Shared. renderSearchResultsOnly, flyToMarker and renderDetailCard depend on external data. | Use the local LocationArea instance ID and MSBT label. Test equal labels with different IDs. |
| Entry links in both directions | Coupled. renderDetailCard and pushParentState call the Electron parent. | Keep selection by ID. External wiki and reverse entry links remain unresolved. |
| Manual completion and migration | Shared. persistUserState and applyLoadedState use browser storage and parent messages. | Legacy state import and stable cross-source ID mapping remain unverified. Never probe old installs. |
| Saved progress | Coupled. applySaveSnapshot and isMarkerSaveDone expect the parent's save index. | Read a consistent save or backup. Leave unverified flags unknown. |
| Live | Shared. handleLivePosMessage receives a parent message. The port writes live-position.json in runtime/ui/menu.cpp. | Opt in separately. Missing and stale data must leave browsing usable. |
| Hero Path | Coupled. applyHeroPathData and startHeroPlayback use parent history. | Blocked on verified history and floor mapping. |
| Chests | markersFromChests uses the ZGW-only chest list. | Vanilla chest placement and opened flags still need separate verification. |
| Interiors | Unresolved. Exterior tiles do not specify floor transforms. | Exclude LargeDungeon floors until validated. |
| Optional source | ZGW-only additions and armour renames use the app and mod files. | Blocked on an explicit source contract and ID mapping. No automatic discovery. |

## Vanilla tile inventory

The clean 1.2.1 dump contains these files under UI/Map/MainField. The two numbers in
the grid address cover 12 columns by 10 rows. Suffixes select alternate images of the same
cell. For example, at column 4 and row 3, FFF is obscured by a grid and TTT shows terrain.

| Prefix | Files including variants | Distinct cells at level 02 |
| --- | ---: | ---: |
| G | 2770 | 120 |
| S | 3080 | 120 |
| U | 600 | 120 |

The four Grid files are separate. A sampled G tile has widths 3000, 840, 300, 135 and 27
at levels 00 through 04. Coverage counts alone do not prove registration or version compatibility.

## First vanilla checkpoint

On Windows the private setup-kit test ran the bundled Python 3.14 and Clang against both the 1.2.1
and 1.4.3 RomFS. Each yielded 360 validated level 02 images and 1,585 named positions. The English
message packs identify themselves as 121 and 142 respectively. The label reports the pack revision.
Two variant decodes agreed with independently rendered references to one byte level per color channel.

The position in a 300-pixel cell is 0.3 times the remainder of (x + 6000, z + 5000) modulo 1000.
On 1.2.1, the visual check accepts a town label within 25 pixels of its settlement center because
the label and the center of the buildings are different inputs.

| Surface landmark | Expected from placement, pixels in cell | Approximate visual center |
| --- | --- | --- |
| Lookout Landing | 224, 270 | 223, 270 |
| Rito Village | 114, 60 | 116, 52 |
| Goron City | 197, 168 | 197, 161 |

The Helium browser check started without a map folder, retried with the private vanilla folder via
the picker response, searched Lookout Landing and selected the city. The copied save changed its
detail from unknown to visited. Great Sky Island and Stakijat Lightroot opened on separate layers.
A Python audit hook observed zero legacy app or third-party map probes. The native picker was simulated.
The file and import checks do not replace a clean-machine OS trace.

The browser left the live request absent until **Follow live position** was selected, renewed it
while selected and removed it on deselection or navigation. In a separate Windows 1.2.1 gameplay
check with ZGW active and a copied profile, the game ignored malformed, expired and future requests.
With the permanent feed disabled, renewing for 7.5 seconds produced four position updates. Writes
stopped after expiry, resumed on reattachment and stopped again on explicit release. With the
permanent feed enabled, writes continued after release. Another game ran during part of the check,
so these runs verify behavior only.

## Sky and Depths

The three layers share one transform: the pixel in a 300-pixel cell is 0.3 times the remainder of
(x + 6000, z + 5000) modulo 1000, with z pointing south. The Sky and Depths art is checked against
LocationArea positions the same way as the Surface. Three or more widely separated places per layer,
not on one line, land on their structure in the level 02 art of 1.2.1 and of 1.4.3 (identical positions
and tiles in both). Tolerance: 5 pixels (17 units), measured on 3x crops with the expected point marked.

| Sky landmark | Position (x, z) | Cell | Expected pixel | Observed |
| --- | --- | --- | --- | --- |
| Ganos Shrine | -3370, -467 | 2, 4 | 189, 159 | on the shrine at the east tip of its island, within 2 px |
| Gikaku Shrine | 4506, -2166 | 10, 2 | 151, 250 | on the island west of the Sky Mine, within 2 px |
| Joku-usin Shrine | 1075, 3348 | 7, 8 | 22, 104 | centre of the round shrine shape in the Thunderhead Isles, within 1 px |

| Depths landmark | Position (x, z) | Cell | Expected pixel | Observed |
| --- | --- | --- | --- | --- |
| Corvash Canyon Mine | -3337, -2329 | 2, 2 | 198, 201 | on the mine's dark disc, within 2 px |
| Desert Coliseum | -4313, 3850 | 1, 8 | 205, 254 | centre of the ring of pillars, within 3 px |
| Lone Island Coliseum | 4563, 3604 | 10, 8 | 168, 181 | centre of the coliseum disc, within 1 px |

`tests/companion_map_test.py` (real input) decodes the art under seven points (the Sky three, Corvash, Gerudo and Daval Canyon Mines and Lone Island Coliseum) and requires
island or structure colour; with z flipped all seven land on cloud or bare floor. Some labels are anchors
beside their structure rather than its centre: Lomei Depths Labyrinth sits about 18 pixels south of the
building. Such labels were not used as alignment points.

Sky membership comes from the game's ground heights (UI/Map/HeightMap, 100 by 100 heights per cell).
A place is on the Sky when its category is SkyArchipelago or it is at least 200 units above the highest
ground within 80 units. On both versions the highest Surface place is 151 above the ground (Tabantha
Great Bridge) and the lowest Sky place 280 (Ukoojisi Shrine). The earlier rule, height 800 or more,
put Taunhiy, Ukoojisi and Joku-u Shrines on the Surface and Sitsum Shrine (on Death Mountain) on the Sky;
the Sky art confirms the new result for all four. Where no height data exists the old rule remains.

## Map art variants

Each level 02 file is named `<layer>_<col>-<row>_02[_<T/F letters>][_<A/B letters>]`. The T/F letters
are one per Skyview tower region crossing the cell: F draws the unrevealed grid for that region, T the
terrain. RSDB/Location gives each place a parent tower region, so a later step can reveal by the save.
The companion always uses the fully revealed files.

The A/B letters mark a story state. B is the region before its quest and A after it: G_08-04 B has the
Zora sludge in the river, S_02-01 B the Rito blizzard, G_01-08 B no Lightning Temple. 26 cells have both
(the same 26 on 1.2.1 and 1.4.3). S_05-06 and S_09-04 also hold single-letter files that are transparent
overlays beside full two-letter images; the companion uses the deepest set of letters and applies the
player's choice to every letter. **Map after the regional quests** (A) is the default. The choice is
stored in `map-prefs.json` in the companion state folder, not in the game profile. The game chooses per
save, from flags not yet verified, so the map does not follow the save's story state.

## Open

Manual progress migration, the optional source, Hero Path, chest flags, interior floors, external entry
links, Linux desktop, packaged upgrade and frame-time measurements remain open. The map reads visit
flags only, separately from quest or shrine completion.
