"""Clean-room UI layout adaptation for non-16:9 display aspects in Tears of the Kingdom.

Edits decompressed ``UI/LayoutArchive/Common.Product.*.blarc`` archives in place
for ``tools/make_romfs_patches.py --aspect``.

TotK builds its menus and HUD on a 1920x1080 logical canvas (half-extents +/-960
and +/-540) that stretches to fill the render target. For a non-16:9 aspect:

- Wider than 16:9: scale layout roots horizontally by ``k = (16/9) / aspect`` so
  menus keep 16:9 proportions, counter-stretch full-canvas backdrops/captures by
  ``1 / k``, and translate edge-anchored HUD/chrome outward from each pane's own
  shipped BFLYT position by the canvas (or capped HUD) extension.
- Narrower than 16:9: scale layout roots vertically by ``k = aspect / (16/9)``,
  counter-stretch full-canvas backdrops vertically by ``1 / k``, and translate top
  and bottom HUD/chrome outward to the screen edges.

All pane edits derive their target values geometrically from the pane's actual
BFLYT fields, and all BFLAN animation edits resolve curves symbolically through
the ``pai1`` section tables rather than fixed byte offsets.
"""
from __future__ import annotations

import math
import struct

BASE_W = 1920.0
BASE_H = 1080.0
HALF_W = BASE_W / 2.0
HALF_H = BASE_H / 2.0
BASE_ASPECT = 16.0 / 9.0
OFFSCREEN_X = 10000.0

# BFLYT pane section tags and field byte offsets from each section header.
PANE_TAGS = (b'pan1', b'pic1', b'txt1', b'wnd1', b'bnd1', b'prt1', b'ali1', b'scr1')
FIELD_OFFSET = {'x': 44, 'y': 48, 'scale_x': 68, 'scale_y': 72, 'w': 76, 'h': 80}

# BFLAN pai1 curve targets (FLPA = pane SRT, FLTS = texture SRT).
FLPA_TRANS_X = 0
FLPA_TRANS_Y = 1
FLPA_SIZE_X = 8
FLPA_SIZE_Y = 9
FLTS_SCALE_X = 3
FLTS_SCALE_Y = 4

# Layouts whose RootPane intentionally spans the full viewport (backgrounds,
# screen fades, camera shutter, full-screen detail view, and Purah Pad frame).
FULLSCREEN_LAYOUTS = frozenset({
    'AppMenuBG_00',
    'AppMenuOverlay_00',
    'CameraShutter_00',
    'EventFadeWipe_00',
    'EventFade_00',
    'PaAppPictureBookDetail_00',
    'PauseMenuBG_00',
    'ShopMenuParasailBG_00',
    'ShortCutBG_00',
    'TitleMenuBG_00',
})

# World-projected overlay layouts: game code positions a child pane directly in
# full-canvas 1920x1080 projected coordinates. Scaling RootPane would pull those
# markers toward the centre, so RootPane keeps scale 1 and the aspect scale goes
# onto the non-projected visual children instead.
PROJECTED_MARKER_LAYOUTS = {
    'AttentionBalloon_00': ('C_Capture_00', 'N_InOut_00'),
    'AttentionLockOn_00': ('N_Offset_00',),
    'BalloonMessage_00': (),  # pooled clones use PaBalloonMessage_00 directly
    'EnemyInfo_00': ('Pa_EnemyLife_00', 'Pa_EnemyNotice_00'),
    'ModorecoGauge_00': (
        'P_Smoke_00', 'P_Sh_00',
        *(f'P_{part}{side}_00'
          for part in ('Base', 'Glow', 'Main', 'MainLight', 'BandLight')
          for side in ('L', 'R')),
    ),
    'Pointer_00': ('N_App_00', 'N_Arrow_00', 'N_WeaponThrow_00'),
}

# Pooled speech balloon top panes inside PaBalloonMessage_00 (cloned at runtime
# without inheriting scale from BalloonMessage_00's template part pane).
POOLED_BALLOON_PANES = ('C_CaptureBase_00', 'N_InOut_00')

# Map capture/cut/shadow panes in AppMap_00 that clip the full-screen map.
MAP_CLIP_WIDE_PANES = (
    'N_Cut_00', 'N_Capture_00', 'Black8_01', 'N_Cut_01',
    'P_MapCapture_00', 'N_Cut_02', 'N_IconArea_00', 'W_Shadow_00',
)
MAP_ANIM_WIDE_PANES = (
    'N_IconArea_00', 'N_Cut_00', 'N_Capture_00',
    'P_MapCapture_00', 'Black8_01', 'N_Cut_01', 'N_Cut_02',
)
MAP_ANIM_TALL_PANES = ('N_Cut_00', 'N_Capture_00', 'P_MapCapture_00', 'Black8_01')
MAP_MINIMAP_CUT_PANES = ('N_Cut_00', 'N_Cut_01', 'N_Cut_02', 'N_Cut_03')

# Purah Pad edge frame pieces in AppMenuOverlay_00 (kept unstretched at edges).
PURAH_FRAME_PARTS = (
    *(f'P_Frame{side}{part}'
      for side in ('L', 'R')
      for part in ('Core_00', 'AlbNrm_00', 'Light_00', 'EdgeFast_00',
                   'EdgeSlow_00', 'EdgeFastGlow_00', 'EdgeSlowGlow_00')),
    *(f'P_Frame{side}Dent_0{i}' for side in ('L', 'R') for i in (0, 1)),
)

# System screen layouts sharing header, full-screen backdrop, and side decos.
SYSTEM_SCREEN_LAYOUTS = ('SystemLoadList_00', 'SystemOption_00', 'SystemSaveLoad_00')

# The loading-screen map renders a 3x3 grid of 840-unit tiles around Link, so
# at most ~1660 logical units are guaranteed to have tile coverage without edges.
LOADING_MAP_MAX_W = 1660.0
LOADING_MAP_LEFT_OVERHANG = 23.0
LOADING_MAP_PANEL_OVERLAP = 237.0
LOADING_MAP_BASE_PANEL_MARGIN = 450.0


def hud_offsets(k: float, hud_aspect: float | None) -> tuple[float, float]:
    """Return ``(inner_ext, root_shift)`` for horizontal HUD placement.

    - ``inner_ext``: half-width gained in a 1920-wide child space (``960 * (1/kc - 1)``).
    - ``root_shift``: shift in parent coordinates when ``RootPane`` is scaled by ``k``.
    """
    screen_aspect = BASE_ASPECT / k
    if hud_aspect is None or hud_aspect >= screen_aspect * 0.99:
        return HALF_W * (1.0 / k - 1.0), HALF_W * (1.0 - k)
    kc = BASE_ASPECT / hud_aspect
    ext_ratio = 1.0 / kc - 1.0
    return HALF_W * ext_ratio, HALF_W * k * ext_ratio


def _loading_map_metrics(k: float, base_map_w: float, base_map_x: float) -> tuple[float, float, float]:
    """Compute ``(map_w, map_dx, side_panel_w)`` for the wide loading screen."""
    screen_w = BASE_W / k
    map_w = min(screen_w - LOADING_MAP_BASE_PANEL_MARGIN, max(base_map_w, LOADING_MAP_MAX_W))
    map_center = -HALF_W / k - LOADING_MAP_LEFT_OVERHANG + map_w / 2.0
    panel_w = HALF_W / k - (map_center + map_w / 2.0 - LOADING_MAP_PANEL_OVERLAP)
    return map_w, map_center - base_map_x, panel_w


def read_panes(blarc: bytearray | bytes, lo: int, hi: int) -> dict[str, int]:
    """Map each pane name in the BFLYT at ``blarc[lo:hi]`` to its section offset."""
    if blarc[lo:lo + 4] != b'FLYT':
        raise ValueError(f'offset {lo:#x} is not a BFLYT section')
    header_size = struct.unpack_from('<H', blarc, lo + 6)[0]
    section_count = struct.unpack_from('<H', blarc, lo + 0x10)[0]
    pos = lo + header_size
    found: dict[str, int] = {}
    for _ in range(section_count):
        tag = bytes(blarc[pos:pos + 4])
        size = struct.unpack_from('<I', blarc, pos + 4)[0]
        if tag in PANE_TAGS:
            name = bytes(blarc[pos + 12:pos + 36]).split(b'\0', 1)[0].decode('utf-8')
            found.setdefault(name, pos)
        pos += size
    if pos > hi:
        raise ValueError(f'BFLYT at {lo:#x} overruns member bounds')
    return found


def find_anim_curves(
    blarc: bytearray | bytes, lo: int, pane: str, tag: bytes, target: int
) -> list[list[int]]:
    """Return lists of absolute byte offsets for hermite keys matching ``(pane, tag, target)``."""
    if blarc[lo:lo + 4] != b'FLAN':
        raise SystemExit(f'{lo:#x}: not a BFLAN')
    header_size = struct.unpack_from('<H', blarc, lo + 6)[0]
    section_count = struct.unpack_from('<H', blarc, lo + 0x10)[0]
    pos = lo + header_size
    curves: list[list[int]] = []
    for _ in range(section_count):
        sec_tag = bytes(blarc[pos:pos + 4])
        sec_size = struct.unpack_from('<I', blarc, pos + 4)[0]
        if sec_tag == b'pai1':
            entry_count = struct.unpack_from('<H', blarc, pos + 14)[0]
            table_off = pos + struct.unpack_from('<I', blarc, pos + 16)[0]
            for i in range(entry_count):
                eo = pos + struct.unpack_from('<I', blarc, table_off + 4 * i)[0]
                pname = bytes(blarc[eo:eo + 28]).split(b'\0', 1)[0].decode('utf-8')
                if pname != pane:
                    continue
                tag_count = blarc[eo + 28]
                for ti in range(tag_count):
                    to = eo + struct.unpack_from('<I', blarc, eo + 32 + 4 * ti)[0]
                    if bytes(blarc[to:to + 4]) != tag:
                        continue
                    grp_count = blarc[to + 4]
                    for gi in range(grp_count):
                        go = to + struct.unpack_from('<I', blarc, to + 8 + 4 * gi)[0]
                        if blarc[go + 1] != target:
                            continue
                        if blarc[go + 2] != 2:
                            raise SystemExit(f'{pane}: non-hermite {tag.decode()} curve')
                        key_count = struct.unpack_from('<H', blarc, go + 4)[0]
                        key_off = go + struct.unpack_from('<I', blarc, go + 8)[0]
                        curves.append([key_off + 12 * ki for ki in range(key_count)])
        pos += sec_size
    return curves


def _get_f32(buf: bytearray | bytes, offset: int) -> float:
    return struct.unpack_from('<f', buf, offset)[0]


def _set_f32(buf: bytearray, offset: int, value: float) -> None:
    struct.pack_into('<f', buf, offset, value)


def _patch_wide_panes(
    k: float,
    hud_aspect: float | None,
    read_field,
    write_field,
) -> None:
    """Apply clean-room geometric transforms for aspects wider than 16:9."""
    stretch = 1.0 / k
    ext = HALF_W * (stretch - 1.0)
    hud_ext, hud_root = hud_offsets(k, hud_aspect)

    def set_scale(layout: str, pane: str, axis: str, factor: float) -> None:
        val = read_field(layout, pane, axis, expect=1.0)
        if val is not None:
            write_field(layout, pane, axis, val * factor)

    def shift(layout: str, pane: str, axis: str, delta: float, expect: float | None = None) -> None:
        val = read_field(layout, pane, axis, expect=expect)
        if val is not None:
            write_field(layout, pane, axis, val + delta)

    def scale_field(layout: str, pane: str, field: str, factor: float, expect: float | None = None) -> None:
        val = read_field(layout, pane, field, expect=expect)
        if val is not None:
            write_field(layout, pane, field, val * factor)

    # Album & Map overlays
    set_scale('AppAlbum_00', 'N_FadeInOut_00', 'scale_x', k)
    set_scale('AppAlbum_00', 'N_Open_01', 'scale_x', stretch)
    for i in range(4):
        set_scale('AppMap_00', f'N_BlurInOut_0{i}', 'scale_x', stretch)
    shift('AppMap_00', 'N_MiniMap_00', 'x', -ext, expect=0.0)
    shift('AppMap_00', 'N_AllMapTime_00', 'x', ext, expect=0.0)
    for pane in MAP_CLIP_WIDE_PANES:
        scale_field('AppMap_00', pane, 'w', stretch)

    # Purah Pad overlay (unscaled root -> keep icons/title/side-frame proportional)
    for pane in ('N_FadeInOut_00', 'N_FadeInOut_01', 'N_Icon_00', 'N_TitleOne_01'):
        set_scale('AppMenuOverlay_00', pane, 'scale_x', k)
    for pane in PURAH_FRAME_PARTS:
        set_scale('AppMenuOverlay_00', pane, 'scale_x', k)

    # Full-screen backdrops inside 16:9-scaled menus
    for layout in ('AppOpenDemoWindow_00', 'GameOver_00', 'PaLargeDungeonMap_00', 'PaRecipeCardList_00'):
        set_scale(layout, 'P_BG_00', 'scale_x', stretch)
    for layout in ('AutoBuilder_00', 'OwnedHorseList_00', 'ShopMenu_00', 'StaffRoll_00'):
        set_scale(layout, 'N_BG_00', 'scale_x', stretch)
    set_scale('MessageLog_01', 'P_Capture_00', 'scale_x', stretch)

    # Camera scope & album save confirmation
    set_scale('CameraPointer_00', 'N_InOutScope_00', 'scale_x', stretch)
    set_scale('CameraPointer_00', 'N_InOutScope_00', 'scale_y', stretch)
    set_scale('CameraPointer_00', 'N_Type_01', 'scale_x', k)
    for pane in ('Pa_CameraFocus_00', 'S_Scissor_00', 'W_Shadow_01'):
        set_scale('CameraPointer_00', pane, 'scale_x', stretch)
    set_scale('CameraSystemWindow_00', 'N_InOut_00', 'scale_x', stretch)
    for pane in ('N_AlbumCon_00', 'Pa_BtnL_00', 'Pa_BtnR_00', 'T_Text_00'):
        set_scale('CameraSystemWindow_00', pane, 'scale_x', k)

    # Park unused capture/hit panes offscreen so wide aspect never reveals clipped edges
    for layout, pane in (
        ('ChallengeLog_00', 'C_CaptureUp_00'),
        ('ChallengeLog_00', 'C_CaptureUp_01'),
        ('PaCommonBtnTitle_00', 'B_Hit_00'),
        ('PaCommonBtnTitle_00', 'N_Cursor_00'),
        ('PaMessageBtn_00', 'B_Hit_00'),
    ):
        if read_field(layout, pane, 'x') is not None:
            write_field(layout, pane, 'x', OFFSCREEN_X)

    # Loading screen: map anchored to left screen edge (capped at tile coverage),
    # right side panel filling the remainder to the right screen edge.
    shift('LoadingFade_00', 'N_Logo_00', 'x', ext, expect=0.0)
    shift('LoadingFade_00', 'N_Status_00', 'x', ext, expect=0.0)
    shift('LoadingFade_00', 'N_Tips_00', 'x', -ext, expect=0.0)
    for pane in ('P_BG_00', 'P_BG_01', 'P_Grid_00', 'P_Bar_00'):
        set_scale('LoadingFade_00', pane, 'scale_x', stretch)
    base_map_w = read_field('LoadingFade_00', 'C_CaptureMap_00', 'w')
    base_map_x = read_field('LoadingFade_00', 'N_Map_00', 'x')
    if base_map_w is not None and base_map_x is not None:
        map_w, map_dx, panel_w = _loading_map_metrics(k, base_map_w, base_map_x)
        for pane in ('C_CaptureMap_00', 'C_CaptureMap_01', 'P_CaptureMap_00', 'P_CaptureMap_01'):
            if read_field('LoadingFade_00', pane, 'w') is not None:
                write_field('LoadingFade_00', pane, 'w', map_w)
        write_field('LoadingFade_00', 'N_Map_00', 'x', base_map_x + map_dx)
        scale_field('LoadingFade_00', 'W_SideBGDeco_00', 'x', stretch)
        if read_field('LoadingFade_00', 'W_SideBGDeco_00', 'w') is not None:
            write_field('LoadingFade_00', 'W_SideBGDeco_00', 'w', panel_w)
        scale_field('LoadingFade_00', 'P_SideBGDeco_00', 'x', stretch)

    # Pooled speech balloon part layout
    for pane in POOLED_BALLOON_PANES:
        set_scale('PaBalloonMessage_00', pane, 'scale_x', k)
        scale_field('PaBalloonMessage_00', pane, 'x', k)

    # Pause & System menus with left/right decorative sidebars
    def anchor_side_deco(layout: str, left_pane: str, right_pane: str) -> None:
        set_scale(layout, left_pane, 'scale_x', k)
        lx = read_field(layout, left_pane, 'x')
        if lx is not None:
            write_field(layout, left_pane, 'x', (lx - ext) * k)
        set_scale(layout, right_pane, 'scale_x', k)
        rx = read_field(layout, right_pane, 'x')
        if rx is not None:
            write_field(layout, right_pane, 'x', (rx + ext) * k)

    anchor_side_deco('PauseMenuOverlay_00', 'P_DecoL_00', 'P_DecoR_00')
    set_scale('PauseMenuOverlay_00', 'P_FooterBase_00', 'scale_x', stretch)
    set_scale('PauseMenuOverlay_00', 'S_DecoScissor_00', 'scale_x', stretch)

    for layout in SYSTEM_SCREEN_LAYOUTS:
        anchor_side_deco(layout, 'P_DecoL_00', 'P_DecoR_00')
        set_scale(layout, 'A_Title_00', 'scale_x', k)
        set_scale(layout, 'N_Header_00', 'scale_x', stretch)
        set_scale(layout, 'N_SystemBG_00', 'scale_x', stretch)

    set_scale('SystemActionGuide_00', 'A_Title_00', 'scale_x', k)
    set_scale('SystemActionGuide_00', 'N_Header_00', 'scale_x', stretch)
    set_scale('SystemActionGuide_00', 'N_SystemBG_00', 'scale_x', stretch)
    anchor_side_deco('SystemActionGuide_00', 'P_DecoL_01', 'P_DecoL_02')

    # Save indicator always tracks the selected HUD extent
    shift('SaveLoadIcon_00', 'RootPane', 'x', -hud_root, expect=0.0)

    # Corner-anchored HUD layouts & gauges (skipped when HUD is capped at 16:9)
    if hud_aspect is None or hud_aspect > BASE_ASPECT:
        for layout in (
            'EnvironmentInfo_00', 'EventSkip_00', 'InstantTipsAppMenu_00',
            'InstantTipsWithPict_00', 'InstantTips_00', 'NumDisplaySecond_00',
            'NumDisplay_00', 'PickUpWin_00',
        ):
            shift(layout, 'RootPane', 'x', hud_root, expect=0.0)
        shift('Location_00', 'N_Small_00', 'x', -hud_ext)
        shift('PlayerStatus3D_00', 'N_ExtraStaminaTarget_01', 'x', -hud_ext)
        shift('PlayerStatus_00', 'N_HeartPos_00', 'x', -hud_ext, expect=0.0)
        for pane in (
            'N_DevilDemoTargetC_00', 'N_DevilDemoTargetLT_00',
            'N_HeartGaugeTargetLT_00', 'Pa_CompanionLife_00',
        ):
            shift('PlayerStatus_00', pane, 'x', -hud_ext)


def _patch_tall_panes(k: float, read_field, write_field) -> None:
    """Apply clean-room geometric transforms for aspects narrower than 16:9."""
    stretch = 1.0 / k
    ext = HALF_H * (stretch - 1.0)
    root_shift = HALF_H * (1.0 - k)

    def set_scale(layout: str, pane: str, axis: str, factor: float) -> None:
        val = read_field(layout, pane, axis, expect=1.0)
        if val is not None:
            write_field(layout, pane, axis, val * factor)

    def shift(layout: str, pane: str, axis: str, delta: float, expect: float | None = None) -> None:
        val = read_field(layout, pane, axis, expect=expect)
        if val is not None:
            write_field(layout, pane, axis, val + delta)

    def scale_field(layout: str, pane: str, field: str, factor: float) -> None:
        val = read_field(layout, pane, field)
        if val is not None:
            write_field(layout, pane, field, val * factor)

    # Album, Purah Pad overlay, Camera pointer & album confirmation
    set_scale('AppAlbum_00', 'N_FadeInOut_00', 'scale_y', k)
    set_scale('AppAlbum_00', 'N_Open_01', 'scale_y', stretch)
    for pane in ('N_FadeInOut_00', 'N_FadeInOut_01', 'N_Icon_00', 'N_TitleOne_01'):
        set_scale('AppMenuOverlay_00', pane, 'scale_y', k)
    set_scale('CameraPointer_00', 'N_Type_01', 'scale_y', k)
    for pane in ('N_PictureBook_00', 'N_AlbumCon_00'):
        set_scale('CameraSystemWindow_00', pane, 'scale_y', k)
    album_h = read_field('CameraSystemWindow_00', 'P_Album_00', 'h')
    if album_h is not None:
        photo_delta = (album_h / 2.0) * (stretch - 1.0)
        shift('CameraSystemWindow_00', 'T_TextAlbum_00', 'y', photo_delta)
        shift('CameraSystemWindow_00', 'Pa_BtnL_01', 'y', -photo_delta)
        shift('CameraSystemWindow_00', 'Pa_BtnR_01', 'y', -photo_delta)

    # Loading screen map icons & vertical fill
    for pane in ('Pa_IconPlayer_00', 'Pa_LargeDungeonMap_00', 'Pa_LargeDungeonMap_01', 'Pa_Map_00', 'Pa_Map_01'):
        set_scale('LoadingFade_00', pane, 'scale_y', k)
    set_scale('LoadingFade_00', 'N_Base_00', 'scale_y', stretch)

    # Full-height map & tab backing
    for i in range(4):
        set_scale('AppMap_00', f'N_BlurInOut_0{i}', 'scale_y', stretch)
    for pane in (*MAP_ANIM_TALL_PANES, 'W_Shadow_00', 'P_TabBaseSh_00', 'P_TabBase_00', 'P_TabBaseOverlay_00'):
        scale_field('AppMap_00', pane, 'h', stretch)

    # Vertical backdrop stretches inside 16:9-scaled menus
    for layout in ('AppOpenDemoWindow_00', 'GameOver_00', 'LoadingFade_00', 'PaLargeDungeonMap_00', 'PaRecipeCardList_00'):
        set_scale(layout, 'P_BG_00', 'scale_y', stretch)
    for layout in ('AutoBuilder_00', 'OwnedHorseList_00', 'ShopMenu_00', 'StaffRoll_00'):
        set_scale(layout, 'N_BG_00', 'scale_y', stretch)
    for pane in ('N_InOutScope_00', 'Pa_CameraFocus_00', 'S_Scissor_00', 'W_Shadow_01'):
        set_scale('CameraPointer_00', pane, 'scale_y', stretch)
    set_scale('CameraSystemWindow_00', 'N_InOut_00', 'scale_y', stretch)
    set_scale('MessageLog_01', 'P_Capture_00', 'scale_y', stretch)
    for layout in ('SystemActionGuide_00', *SYSTEM_SCREEN_LAYOUTS):
        set_scale(layout, 'N_SystemBG_00', 'scale_y', stretch)

    # Pooled speech balloon part layout
    for pane in POOLED_BALLOON_PANES:
        set_scale('PaBalloonMessage_00', pane, 'scale_y', k)
        scale_field('PaBalloonMessage_00', pane, 'y', k)

    # Top-edge anchored layouts
    for layout in (
        'AppAlbum_00', 'AppPictureBook_00', 'ChallengeLog_00', 'Challenge_00',
        'InstantTipsWithPict_00', 'InstantTips_00', 'MiniGameTimer_00',
        'NumDisplaySecond_00', 'NumDisplay_00', 'PickUpWin_00',
        'PlayerStatus_00', 'Pouch_00', 'ShopMenu_00',
        'SystemActionGuide_00', *SYSTEM_SCREEN_LAYOUTS,
    ):
        shift(layout, 'RootPane', 'y', root_shift, expect=0.0)

    # Bottom-edge anchored layouts (including inn clock Time_00 below MessageDialog_00)
    for layout in (
        'CtrlGuide_00', 'DoCommand_00', 'EnvironmentInfo_00', 'HorseGauge_00',
        'MessageDialog_00', 'MessageLog_01', 'PauseMenuOverlay_00',
        'SaveLoadIcon_00', 'TreasureFullShortCut_00', 'Time_00',
    ):
        shift(layout, 'RootPane', 'y', -root_shift, expect=0.0)

    # Individual edge-anchored panes inside full-height / top-anchored layouts
    shift('AppAlbum_00', 'N_PicLoad_01', 'y', -root_shift, expect=0.0)
    shift('AppMap_00', 'N_AllMapTime_00', 'y', -ext, expect=0.0)
    shift('AppMenuOverlay_00', 'A_Align_00', 'y', -ext)
    shift('AppMenuOverlay_00', 'Pa_GuideLeft_00', 'y', -ext)
    shift('AppMenuOverlay_00', 'N_TitleTab_00', 'y', ext)
    shift('LoadingFade_00', 'N_Logo_00', 'y', -ext, expect=0.0)
    shift('LoadingFade_00', 'N_Sage_00', 'y', -2.0 * ext)
    shift('LoadingFade_00', 'N_Status_00', 'y', ext, expect=0.0)
    shift('LoadingFade_00', 'N_Tips_00', 'y', -ext)
    shift('Location_00', 'N_Large_00', 'y', ext)
    shift('Location_00', 'N_Small_00', 'y', -ext)
    shift('MessageLog_01', 'P_Capture_00', 'y', ext, expect=0.0)
    shift('PaExtraStaminaGauge_00', 'N_BasePattern_00', 'y', ext, expect=0.0)
    shift('PaExtraStaminaGauge_00', 'N_GaugeMainPattern_00', 'y', ext, expect=0.0)
    shift('Pouch_00', 'N_Info_00', 'y', -ext, expect=0.0)
    shift('Pouch_00', 'Pa_ExtraStamina_00', 'y', -ext, expect=0.0)
    shift('ShopMenu_00', 'A_AlignGuide_00', 'y', -ext)
    for layout in ('SystemActionGuide_00', *SYSTEM_SCREEN_LAYOUTS):
        shift(layout, 'N_SystemBG_00', 'y', -ext, expect=0.0)
    shift('SystemLoadList_00', 'Pa_Guide_00', 'y', -ext)
    shift('SystemOption_00', 'A_Guide_00', 'y', -ext)


def _patch_wide_anims(
    blarc: bytearray,
    members: dict[str, tuple[int, int]],
    k: float,
    hud_aspect: float | None,
    map_dx: float | None,
    changed: set[str],
) -> None:
    """Update wide-aspect BFLAN animation keys symbolically via ``pai1`` tables."""
    hud_ext, _ = hud_offsets(k, hud_aspect)

    # Dragon's Tears geoglyph icon horizontal zoom
    tears = 'anim/PaMapIconDragonTears_00_Zoom.bflan'
    if tears not in members:
        raise SystemExit(f'PaMapIconDragonTears_00_Zoom: no animation {tears} in the archive')
    lo = members[tears][0]
    curves = find_anim_curves(blarc, lo, 'P_Geoglyph_00', b'FLTS', FLTS_SCALE_X)
    if len(curves) != 1 or len(curves[0]) != 2:
        raise SystemExit(f'PaMapIconDragonTears_00_Zoom P_Geoglyph_00: unexpected scale_x curves ({len(curves)})')
    for key in curves[0]:
        _set_f32(blarc, key + 4, _get_f32(blarc, key + 4) / k)
    changed.add(tears)

    # World map & minimap transitions
    minimap = 'anim/AppMap_00_MiniMap.bflan'
    if minimap not in members:
        raise SystemExit(f'AppMap_00_MiniMap: no animation {minimap} in the archive')
    lo = members[minimap][0]
    if hud_aspect is None or hud_aspect > BASE_ASPECT:
        for pane in MAP_MINIMAP_CUT_PANES:
            curves = find_anim_curves(blarc, lo, pane, b'FLPA', FLPA_TRANS_X)
            if len(curves) != 1 or len(curves[0]) != 2:
                raise SystemExit(f'AppMap_00_MiniMap {pane}: unexpected x curves ({len(curves)})')
            k0, k1 = curves[0]
            end_x = _get_f32(blarc, k1 + 4)
            if not (
                _get_f32(blarc, k0) == 0.0
                and _get_f32(blarc, k0 + 4) == 0.0
                and abs(_get_f32(blarc, k0 + 8) - end_x) < 1e-3
                and _get_f32(blarc, k1) == 1.0
                and _get_f32(blarc, k1 + 8) == 0.0
                and end_x > 0.0
            ):
                raise SystemExit(f'AppMap_00_MiniMap {pane}: unexpected x slide curve')
            _set_f32(blarc, k0 + 8, end_x + hud_ext)
            _set_f32(blarc, k1 + 4, end_x + hud_ext)
    sized = 0
    for pane in MAP_ANIM_WIDE_PANES:
        for keys in find_anim_curves(blarc, lo, pane, b'FLPA', FLPA_SIZE_X):
            for key in keys:
                val = _get_f32(blarc, key + 4)
                if val > BASE_W:
                    _set_f32(blarc, key + 4, val / k)
                    sized += 1
    if sized < len(MAP_ANIM_WIDE_PANES):
        raise SystemExit(f'AppMap_00_MiniMap: found {sized} full-map width keys, expected at least {len(MAP_ANIM_WIDE_PANES)}')
    changed.add(minimap)

    # Loading screen map slide animations follow the shifted map center
    if map_dx is not None:
        for anim_name in ('LoadingFade_00_BarIn', 'LoadingFade_00_BarOut'):
            member = f'anim/{anim_name}.bflan'
            if member not in members:
                raise SystemExit(f'{anim_name}: no animation {member} in the archive')
            curves = find_anim_curves(blarc, members[member][0], 'N_Map_00', b'FLPA', FLPA_TRANS_X)
            keys = [key for curve in curves for key in curve]
            if len(keys) != 2:
                raise SystemExit(f'{anim_name} N_Map_00 x: expected 2 keys, found {len(keys)}')
            for key in keys:
                _set_f32(blarc, key + 4, _get_f32(blarc, key + 4) + map_dx)
            changed.add(member)


def _patch_tall_anims(
    blarc: bytearray,
    members: dict[str, tuple[int, int]],
    k: float,
    changed: set[str],
) -> None:
    """Update narrow-aspect BFLAN animation keys symbolically via ``pai1`` tables."""
    ext = HALF_H * (1.0 / k - 1.0)

    def open_anim(name: str) -> int:
        member = f'anim/{name}.bflan'
        if member not in members:
            raise SystemExit(f'{name}: no animation {member} in the archive')
        changed.add(member)
        return members[member][0]

    # Minimap vertical slide & full-map height keys
    lo = open_anim('AppMap_00_MiniMap')
    for pane in MAP_MINIMAP_CUT_PANES:
        curves = find_anim_curves(blarc, lo, pane, b'FLPA', FLPA_TRANS_Y)
        if len(curves) != 1 or len(curves[0]) != 2:
            raise SystemExit(f'AppMap_00_MiniMap {pane}: unexpected y curves ({len(curves)})')
        k0, k1 = curves[0]
        end_y = _get_f32(blarc, k1 + 4)
        if not (
            _get_f32(blarc, k0) == 0.0
            and _get_f32(blarc, k0 + 4) == 0.0
            and abs(_get_f32(blarc, k0 + 8) - end_y) < 1e-3
            and _get_f32(blarc, k1) == 1.0
            and _get_f32(blarc, k1 + 8) == 0.0
            and end_y < 0.0
        ):
            raise SystemExit(f'AppMap_00_MiniMap {pane}: unexpected y slide curve')
        _set_f32(blarc, k0 + 8, end_y - ext)
        _set_f32(blarc, k1 + 4, end_y - ext)

    tall_keys = 0
    for pane in MAP_ANIM_TALL_PANES:
        for keys in find_anim_curves(blarc, lo, pane, b'FLPA', FLPA_SIZE_Y):
            for key in keys:
                val = _get_f32(blarc, key + 4)
                if abs(val - BASE_H) < 1e-3:
                    _set_f32(blarc, key + 4, val / k)
                    tall_keys += 1
    if tall_keys < len(MAP_ANIM_TALL_PANES):
        raise SystemExit(f'AppMap_00_MiniMap: found {tall_keys} height keys of 1080, expected at least {len(MAP_ANIM_TALL_PANES)}')

    # Discovery banner vertical position
    curves = find_anim_curves(blarc, open_anim('Location_00_IsDiscovery'), 'N_Large_00', b'FLPA', FLPA_TRANS_Y)
    if len(curves) != 1 or not curves[0]:
        raise SystemExit(f'Location_00_IsDiscovery N_Large_00: unexpected y curves ({len(curves)})')
    for key in curves[0]:
        _set_f32(blarc, key + 4, _get_f32(blarc, key + 4) + ext)

    # Dragon's Tears geoglyph icon vertical zoom
    curves = find_anim_curves(blarc, open_anim('PaMapIconDragonTears_00_Zoom'), 'P_Geoglyph_00', b'FLTS', FLTS_SCALE_Y)
    if len(curves) != 1 or len(curves[0]) != 2:
        raise SystemExit(f'PaMapIconDragonTears_00_Zoom P_Geoglyph_00: unexpected scale_y curves ({len(curves)})')
    for key in curves[0]:
        _set_f32(blarc, key + 4, _get_f32(blarc, key + 4) / k)


def apply(
    blarc: bytearray,
    members: dict[str, tuple[int, int]],
    width: float,
    height: float,
    hud_aspect: float | None = None,
    skipped: list[str] | None = None,
) -> list[str]:
    """Adapt ``blarc`` in place for a non-16:9 ``width x height`` viewport.

    Returns the sorted list of modified archive member names.
    When ``skipped`` is a list (mod archive mode), any layout, pane, or animation
    check that does not match vanilla expectations is recorded in ``skipped`` and
    left untouched instead of aborting.
    """
    if not all(isinstance(v, (int, float)) and math.isfinite(v) and v > 0 for v in (width, height)):
        raise ValueError('canvas dimensions must be positive and finite')
    aspect = width / height
    if hud_aspect is not None:
        if not math.isfinite(hud_aspect) or hud_aspect < BASE_ASPECT:
            raise ValueError('HUD aspect must be finite and at least 16:9')
        if hud_aspect >= aspect * 0.99:
            hud_aspect = None
    wide = aspect > BASE_ASPECT
    k = BASE_ASPECT / aspect if wide else aspect / BASE_ASPECT
    if not (k < 1.0):
        raise ValueError('aspect must differ from 16:9')

    root_scale = 'scale_x' if wide else 'scale_y'
    changed: set[str] = set()
    pane_cache: dict[str, dict[str, int]] = {}

    def reject(message: str) -> None:
        if skipped is None:
            raise SystemExit(message)
        skipped.append(message)

    unknown = sorted(
        name for name in (FULLSCREEN_LAYOUTS | PROJECTED_MARKER_LAYOUTS.keys())
        if f'blyt/{name}.bflyt' not in members
    )
    if unknown and skipped is None:
        raise SystemExit(f'FULLSCREEN_LAYOUTS or PROJECTED_MARKER_LAYOUTS missing from archive: {unknown}')

    def pane_offset(layout: str, pane: str) -> int | None:
        member = f'blyt/{layout}.bflyt'
        if member not in members:
            reject(f'{layout}: no layout {member} in the archive')
            return None
        if member not in pane_cache:
            pane_cache[member] = read_panes(blarc, *members[member])
        if pane not in pane_cache[member]:
            reject(f'{layout}: no pane {pane}')
            return None
        return pane_cache[member][pane]

    def mark_layout(layout: str) -> None:
        changed.add(f'blyt/{layout}.bflyt')

    # Step 1: root scaling across all BFLYT members.
    for member in sorted(m for m in members if m.startswith('blyt/') and m.endswith('.bflyt')):
        layout = member[5:-6]
        if layout in FULLSCREEN_LAYOUTS:
            continue
        if layout in PROJECTED_MARKER_LAYOUTS:
            pending: list[tuple[str, int, float]] = []
            for pane in ('RootPane', *PROJECTED_MARKER_LAYOUTS[layout]):
                off = pane_offset(layout, pane)
                if off is None:
                    break
                at = off + FIELD_OFFSET[root_scale]
                have = _get_f32(blarc, at)
                if abs(abs(have) - 1.0) > 1e-3:
                    reject(f'{layout} {pane} {root_scale}: {have}, expected +/-1.0')
                    break
                pending.append((pane, at, have))
            else:
                for pane, at, have in pending:
                    if pane != 'RootPane':
                        _set_f32(blarc, at, have * k)
                mark_layout(layout)
            continue
        off = pane_offset(layout, 'RootPane')
        if off is None:
            continue
        at = off + FIELD_OFFSET[root_scale]
        have = _get_f32(blarc, at)
        if abs(have - 1.0) > 1e-3:
            reject(f'{layout} RootPane {root_scale}: {have}, expected 1.0')
            continue
        _set_f32(blarc, at, k)
        mark_layout(layout)

    # Capture loading-screen map center delta before pane edits modify N_Map_00.x.
    loading_dx: float | None = None
    if wide and 'blyt/LoadingFade_00.bflyt' in members:
        map_off = pane_offset('LoadingFade_00', 'C_CaptureMap_00')
        pos_off = pane_offset('LoadingFade_00', 'N_Map_00')
        if map_off is not None and pos_off is not None:
            _, loading_dx, _ = _loading_map_metrics(
                k,
                _get_f32(blarc, map_off + FIELD_OFFSET['w']),
                _get_f32(blarc, pos_off + FIELD_OFFSET['x']),
            )

    def read_field(layout: str, pane: str, field: str, expect: float | None = None) -> float | None:
        off = pane_offset(layout, pane)
        if off is None:
            return None
        have = _get_f32(blarc, off + FIELD_OFFSET[field])
        if expect is not None and abs(have - expect) > 1e-3:
            reject(f'{layout} {pane} {field}: {have}, expected {expect}')
            return None
        return have

    def write_field(layout: str, pane: str, field: str, value: float) -> None:
        off = pane_offset(layout, pane)
        if off is None:
            return
        _set_f32(blarc, off + FIELD_OFFSET[field], value)
        mark_layout(layout)

    # Step 2: per-layout pane adjustments.
    if wide:
        _patch_wide_panes(k, hud_aspect, read_field, write_field)
    else:
        _patch_tall_panes(k, read_field, write_field)

    # Step 3: symbolic BFLAN animation adjustments (transactional in mod mode).
    def run_anims(target_buf: bytearray, target_changed: set[str]) -> None:
        if wide:
            _patch_wide_anims(target_buf, members, k, hud_aspect, loading_dx, target_changed)
        else:
            _patch_tall_anims(target_buf, members, k, target_changed)

    if skipped is None:
        run_anims(blarc, changed)
    else:
        trial, trial_changed = bytearray(blarc), set()
        try:
            run_anims(trial, trial_changed)
        except SystemExit as exc:
            skipped.append(f'animations: {exc}')
        else:
            blarc[:] = trial
            changed |= trial_changed

    return sorted(changed)
