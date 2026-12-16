"""The temples' floor maps, from the player's RomFS.

UI/Map/LargeDungeon/LargeDungeon<name>_data.byml lists a temple's floors (FloorNumber and the picture of each) and its
outline. Every picture is a 3000-pixel square centred on the origin of the temple's own scene,
Banc/LargeDungeon/LargeDungeon<scene>_{Static,Dynamic}, at 6 pixels a unit: the Wind Temple's hatch and its six gears,
the Fire Temple's boss arena and the chests of the Water and Lightning Temples fall on their drawings. The interiors
exist only in those scenes, in their own coordinates; the MainField units hold none of their actors.

The scene's LargeDungeonFloorArea boxes (position, yaw, half extents in Scale, and FloorNumber, 0 when absent) are
how the game decides which floor to show, and so which floor a place is on.

In the game a temple's scene is loaded into the world around its exterior (MainField or MinusField, LargeDungeon/),
turned and moved, and the player's position stays in world coordinates. placement() finds that turn and move from
the temple's location markers, which both the scene's LocationArea and the world's list under the temple's name
(LargeDungeon<scene>), and from its travel gate, which both place with its rotation."""
import itertools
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


def turn(yaw, x, z):
    """(x, z) turned by yaw: positive turns +x towards +z, clockwise on the map."""
    c, s = math.cos(yaw), math.sin(yaw)
    return x * c - z * s, x * s + z * c


def placement(local, world, gate=None, reach=2.0):
    """{'yaw', 'x', 'y', 'z'}: world = turn(yaw, scene point) + (x, y, z), or None. local and world are the temple's
    marker positions in the scene and in the world, in any order; gate is ((scene position, scene yaw), (world
    position, world yaw)) of its travel gate, the game's yaws turning the other way. Every pair of markers matched to
    a pair of world markers as far apart, and the gate, proposes a placement; the one that puts the most markers on a
    world marker wins, the gate on a tie (the Wind Temple's markers stand on one vertical line and fix no turn). At
    least two markers must agree."""
    tries = []
    if gate:
        (lp, lyaw), (wp, wyaw) = gate
        yaw = lyaw - wyaw
        x, z = turn(yaw, lp[0], lp[2])
        tries.append((yaw, wp[0] - x, wp[1] - lp[1], wp[2] - z))
    for a, b in itertools.permutations(local, 2):
        apart = math.hypot(b[0] - a[0], b[2] - a[2])
        if apart < 5:
            continue
        for wa, wb in itertools.permutations(world, 2):
            if abs(math.hypot(wb[0] - wa[0], wb[2] - wa[2]) - apart) > 0.5 or abs((wb[1] - wa[1]) - (b[1] - a[1])) > reach:
                continue
            yaw = math.atan2(wb[2] - wa[2], wb[0] - wa[0]) - math.atan2(b[2] - a[2], b[0] - a[0])
            x, z = turn(yaw, a[0], a[2])
            tries.append((yaw, wa[0] - x, wa[1] - a[1], wa[2] - z))
    best, most = None, 1
    for yaw, ox, oy, oz in tries:
        hits = 0
        for p in local:
            x, z = turn(yaw, p[0], p[2])
            hits += any(math.dist((x + ox, p[1] + oy, z + oz), w) <= reach for w in world)
        if hits > most:
            best, most = (yaw, ox, oy, oz), hits
    if not best:
        return None
    yaw, ox, oy, oz = best
    yaw = math.atan2(math.sin(yaw), math.cos(yaw))
    return {'yaw': round(yaw, 6), 'x': round(ox, 3), 'y': round(oy, 3), 'z': round(oz, 3)}


def floor_id(temple, number):
    """The id of the temple's floor with this number, or of the nearest floor that has a picture."""
    return min(temple['floors'], key=lambda f: (abs(f['number'] - number), -f['number']))['id']
