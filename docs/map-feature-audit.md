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

Sky and Depths are previews. Three-point alignment on each, manual progress migration, the optional
source, Hero Path, chest flags, interior floors, external entry links, Linux desktop, packaged upgrade
and frame-time measurements remain open. Height-based Sky classification can misclassify a low island
or high terrain. The first matching revealed variant is used when a cell has multiple story states.
The map reads visit flags only, separately from quest or shrine completion.
