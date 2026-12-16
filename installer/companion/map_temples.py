"""The temples' floor maps, from the player's RomFS.

UI/Map/LargeDungeon/LargeDungeon<name>_data.byml lists a temple's floors (FloorNumber and the picture of each) and its
outline. Every picture is a 3000-pixel square centred on the origin of the temple's own scene,
Banc/LargeDungeon/LargeDungeon<scene>_{Static,Dynamic}, at 6 pixels a unit: the Wind Temple's hatch and its six gears,
the Fire Temple's boss arena and the chests of the Water and Lightning Temples fall on their drawings. The interiors
exist only in those scenes, in their own coordinates; the MainField units hold none of their actors.

The scene's LargeDungeonFloorArea boxes (position, yaw, half extents in Scale, and FloorNumber, 0 when absent) are
how the game decides which floor to show, and so which floor a place is on."""
import math
import re

from . import map_formats as formats

# Scene units from the origin to a picture's edge.
EXTENT = 250.0
# The UI calls the Lightning Temple Electric and its scene Thunder; the other temples use one name for both.
SCENES = {'Electric': 'Thunder'}
DATA = re.compile(r'UI/Map/LargeDungeon/LargeDungeon(\w+)_data\.byml\.zs')
FLOOR_AREA = 'LargeDungeonFloorArea'


def units(scene):
    return [f'Banc/LargeDungeon/LargeDungeon{scene}_{kind}.bcett.byml.zs' for kind in ('Static', 'Dynamic')]


def temples(rf):
    """{scene: {'id', 'location', 'floors': [{'id': '1F', 'number': 0, 'picture': name}, ...] highest first,
    'outline': the picture of the whole temple's outline or None}} for every temple with a floor table, the floor
    pictures and its scene. The Spirit Temple has a table but no pictures."""
    out = {}
    for path in rf.find('UI/Map/LargeDungeon/', '_data.byml.zs'):
        m = DATA.fullmatch(path)
        if not m:
            continue
        scene = SCENES.get(m[1], m[1])
        if not all(p in rf.files for p in units(scene)):
            continue
        floors, outline = [], None
        for key, row in (formats.byml(rf.read(path)) or {}).items():
            if not isinstance(row, dict):
                continue
            picture = (row.get('Texture') or {}).get('Opened')
            if not picture or f'UI/Map/LargeDungeon/{picture}.bntx.zs' not in rf.files:
                continue
            if row.get('Type') == 1:
                outline = picture
            elif row.get('Type') == 0 and key.startswith('Floor_'):
                floors.append({'id': key[6:], 'number': int(row.get('FloorNumber', 0)), 'picture': picture})
        if floors:
            out[scene] = {'id': scene, 'location': f'LargeDungeon{scene}',
                          'floors': sorted(floors, key=lambda f: -f['number']), 'outline': outline}
    return out


def floor_box(actor):
    """(centre, yaw, half extents, floor number) of a LargeDungeonFloorArea actor, or None for any other actor."""
    if actor.get('Gyaml') != FLOOR_AREA or not actor.get('Translate'):
        return None
    rotate = actor.get('Rotate') or (0.0, 0.0, 0.0)
    return ([float(v) for v in actor['Translate']], float(rotate[1]),
            [abs(float(v)) for v in actor.get('Scale') or (1.0, 1.0, 1.0)],
            int((actor.get('Dynamic') or {}).get('FloorNumber', 0)))


def floor_of(boxes, pos):
    """The floor number of the box holding pos: the smallest box where boxes overlap, the nearest where none does."""
    def gap(box):
        (tx, ty, tz), yaw, half, _ = box
        dx, dy, dz = pos[0] - tx, pos[1] - ty, pos[2] - tz
        c, s = math.cos(yaw), math.sin(yaw)
        local = (dx * c - dz * s, dy, dx * s + dz * c)
        return math.hypot(*(max(0.0, abs(v) - h) for v, h in zip(local, half)))

    best = min(boxes, key=lambda b: (gap(b), b[2][0] * b[2][1] * b[2][2]), default=None)
    return best[3] if best else 0


def floor_id(temple, number):
    """The id of the temple's floor with this number, or of the nearest floor that has a picture."""
    return min(temple['floors'], key=lambda f: (abs(f['number'] - number), -f['number']))['id']
