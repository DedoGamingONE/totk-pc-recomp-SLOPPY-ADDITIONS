"""Places from the map units of the player's RomFS: chests by their contents, koroks with their puzzle paths, overworld
bosses, Lynels, Hudson signs, Great Fairies, dragon's tears, bubbulfrogs, schema stones, device dispensers, Goddess
statues, Gloom spawn, Koltin, temple bosses, travel gates, Zonai elevators, minigames and Zonaite deposits, and the
chests and locks inside the temples (layer 'T', with their temple and floor; map_temples). Ported
from our own builder for the old ZGW map (tools/compendium-patcher/lib/build_markers.py, extract_map_data), without
its Zelda Dungeon matching: every place here comes from the game files alone.

Each place carries track = [rule, key], how a save says it is done (api_map.save_state):
  nz      the flag named key is not 0 (a bool, int or enum)
  open    the enum flag key is Open (lightroots)
  shrine  the enum flag key is Clear (done) or Open/Enter (found but not cleared)
  clear   the enum flag key is Clear (Korok friends)
  complete the quest enum Step_<quest> is Complete (a temple boss: its temple's main quest ends with the fight)
  guid    the actor hash key is in the save's list of 64-bit keys (opened chests, Hudson signs)
  armor   guid, or the flag IsGet.<armor> once that piece was ever obtained: [rule, hash, flag]
"""
import math
import struct
import re

import collections

from . import map_formats as formats, map_temples

# Overworld bosses by the species part of their actor name.
BOSSES = {'Giant': 'Hinox', 'Golem': 'Stone Talus', 'Sandworm': 'Molduga', 'Zonau': 'Flux Construct',
          'Mogurudo': 'Frox', 'Drake': 'Gleeok'}
KOROK_PUZZLES = {
    None: 'Lift the rock', 1: 'Glowing light', 2: 'Dive through the light', 3: 'Flower trail',
    4: 'Race to the goal', 5: 'Moving light', 6: 'Complete the rock pattern', 7: 'Offering plate',
    8: 'Pinwheel balloons', 9: 'Shoot the balloon', 10: 'Hanging acorn', 11: 'Land on the target',
    12: 'Provide shelter', 13: 'Repair the roof', 15: 'Block puzzle', 17: 'Catch the light',
    18: 'Touch the target', 19: 'Catch the seed', 20: 'Pull the plug', 23: 'Through the roof',
    24: 'Boulder stand', 25: 'Ring the bell',
}
# Schema stones stand at a Steward Construct forge or a Depths camp; the draft names the LocationArea place.
SCHEMA_STONES = {
    'Obj_AutoBuilderDraft_00': 'SmeltShopGolem_10', 'Obj_AutoBuilderDraft_01': 'MinusField_Rito',
    'Obj_AutoBuilderDraft_02': 'SmeltShopGolem_01', 'Obj_AutoBuilderDraft_03': 'SmeltShopGolem_03',
    'Obj_AutoBuilderDraft_04': 'MinusField_Hateno', 'Obj_AutoBuilderDraft_05': 'SmeltShopGolem_09',
    'Obj_AutoBuilderDraft_06': 'SmeltShopGolem_06', 'Obj_AutoBuilderDraft_07': 'SmeltShopGolem_02',
    'Obj_AutoBuilderDraft_08': 'SmeltShopGolem_07', 'Obj_AutoBuilderDraft_09': 'MinusField_Goron',
    'Obj_AutoBuilderDraft_10': 'MinusField_StartPoint', 'Obj_AutoBuilderDraft_11': 'MinusField_StartPoint',
}
# Actors placed once per place, by map category; the place is named after the nearest LocationArea place.
GODDESS_STATUES = re.compile(r'TwnObj_(GoddesStatue_A_02|SuperGoddesStatue_A_01|GoddesStatue_(Courage|Power|Wisdom)_A_10)')
TRAVEL_GATES = ('DgnObj_WarpPoint_Zonau_A_02', 'DgnObj_WarpPoint_Zonau_A_03', 'DgnObj_WarpPoint_Zonau_A_05',
                'DgnObj_WarpPoint_Zonau_A_06', 'FieldObj_WarpPoint_A_01', 'Obj_ZonauContainer_WarpPoint')
TEMPLE_BOSSES = re.compile(r'Enemy_DungeonBoss_(Gerudo|Rito|Zora|Goron|Zonau)(_Underground)?')
# The main quest whose end follows each temple boss's fight (the boss names the quest's events, e.g. SageOfWind_BossBattle).
TEMPLE_QUESTS = {'Rito': 'SageOfWind', 'Goron': 'SageOfFire', 'Zora': 'SageOfZora', 'Gerudo': 'SageOfGerudo', 'Zonau': 'SageOfSoul'}
# The switch each temple's sage opens: the five (four in the Water Temple) locks of the Rito, Goron, Zora and Gerudo
# temples.
TEMPLE_LOCKS = re.compile(r'DgnObj_(Rito|Goron|Zora|Gerudo)SwitchBlock_A_01')
MINIGAMES = re.compile(r'Npc_(MiniGame|Minigame)_.*|Npc_.*_Minigame|.*_MiniGame')
# Zonaite deposits are grouped into square cells of this many units: the Depths alone hold over 5,000.
ZONAITE_CELL = 300.0
# The tables the scan and the compendium (map_catalog) read besides the map units; their index entries key the
# companion's cache of places, quests and outfits.
TABLES = ('GameData/GameDataList.Product.', 'RSDB/PouchActorInfo.', 'Banc/MainField/LocationArea/',
          'Banc/MinusField/LocationArea/', 'Banc/MainField/RecycleBox/', 'Banc/MinusField/RecycleBox/',
          'Banc/MainField/HiddenKorok/', 'RSDB/Challenge.', 'Pack/Actor/Armor_', 'Pack/Actor/Npc_',
          'Pack/Actor/TwnObj_DemonStatue', 'Pack/Actor/FldObj_AmosStatue', 'Banc/LargeDungeon/LargeDungeon',
          'Banc/LargeDungeon/LocationArea/', 'UI/Map/LargeDungeon/')
SHOP_ACTORS = ('Npc_', 'TwnObj_DemonStatue', 'FldObj_AmosStatue')
UNITS = re.compile(r'Banc/(MainField|MinusField)/(?:[A-J]-\d_(?:Static|Dynamic)|(Sky|Cave|DeepHole|LargeDungeon|Castle)/.*)'
                   r'\.bcett\.byml\.zs')


def _near(points, target, limit=None):
    best = min(points, key=lambda p: math.dist(p, target), default=None)
    return best if best is not None and (limit is None or math.dist(best, target) <= limit) else None


def _flower_trails(flowers, radius=60.0):
    """Korok chase flowers grouped by distance, each group ordered from its first flower (type 1) onwards."""
    seen, trails = [False] * len(flowers), []
    for start in range(len(flowers)):
        if seen[start]:
            continue
        group, queue = [], [start]
        seen[start] = True
        while queue:
            u = queue.pop()
            group.append(u)
            for v in range(len(flowers)):
                if not seen[v] and math.dist(flowers[u][0], flowers[v][0]) < radius:
                    seen[v] = True
                    queue.append(v)
        cur = next((i for i in group if flowers[i][1] == 1), group[0])
        order, rest = [cur], set(group) - {cur}
        while rest:
            cur = min(rest, key=lambda i: math.dist(flowers[cur][0], flowers[i][0]))
            order.append(cur)
            rest.remove(cur)
        trails.append([flowers[i][0] for i in order])
    return trails


def place_temples(out, temples, temple_of, boxes, names):
    """Give each temple place its temple and floor, and drop the temple copies of world chests: a few Hyrule Castle
    chests are placed both in its scene and in MainField, at the one offset the copies share. Returns {scene: that
    offset}: the castle scene is not turned, so the offset places the whole scene in the world."""
    world, shifted = {}, {}
    for p in out.values():
        if p['layer'] != 'T' and p['kind'] == 'Chest':
            world.setdefault(p.get('reward'), []).append(p)
    for scene, temple in temples.items():
        mine = [p for p in out.values() if p['layer'] == 'T' and temple_of.get(p['id'].rsplit('/', 1)[1]) == scene]
        title = names.get(temple['location']) or scene
        for p in mine:
            p['temple'] = scene
            p['floor'] = map_temples.floor_id(temple, map_temples.floor_of(boxes[scene], (p['x'], p['y'], p['z'])))
            p['sub'] = f"{title} {p['floor']}"
        chests = [p for p in mine if p['kind'] == 'Chest']
        shifts = collections.Counter((round(w['x'] - p['x']), round(w['y'] - p['y']), round(w['z'] - p['z']))
                                     for p in chests for w in world.get(p.get('reward'), ()))
        shift, count = shifts.most_common(1)[0] if shifts else (None, 0)
        if count >= 3:
            pairs = [(p, w) for p in chests for w in world.get(p.get('reward'), ())
                     if math.dist((w['x'], w['y'], w['z']), (p['x'] + shift[0], p['y'] + shift[1], p['z'] + shift[2])) < 3]
            shifted[scene] = tuple(sum(w[k] - p[k] for p, w in pairs) / len(pairs) for k in 'xyz')
            for p, _ in pairs:
                out.pop(p['id'], None)
    return shifted


def scan(rf, messages, layer_of, shops=None, objects=None, temples_out=None):
    """All places of the map units. layer_of(field, kind, x, y, z) -> 'S', 'G' or 'U'. shops, when given, receives the
    first positions of every actor that may sell something (SHOP_ACTORS), for the outfits. objects, when given,
    receives every placement of an actor with a Hyrule Compendium entry: {actor: [[x, z, layer], ...]} (layer_of is
    asked with kind 'Object' and may answer from a cheaper test). temples_out, when given, receives each temple's
    world placement and floor boxes: {scene: {'place': map_temples.placement or None, 'boxes': [[x, y, z, yaw,
    half x, half y, half z, floor id], ...]}}."""
    def names(path):
        blob = messages.get(path)
        return formats.msbt(blob) if blob is not None else {}

    pouch_names = names('ActorMsg/PouchContent.msbt')
    places_msg = {**names('LocationMsg/Location.msbt'), **names('LocationMsg/Dungeon.msbt')}
    npc_names = names('ActorMsg/Npc.msbt')
    draft_names = names('ActorMsg/AutoBuilderDraft.msbt')
    book_names = names('ActorMsg/PictureBook.msbt')
    def table(prefix, suffix='.byml.zs'):
        hits = rf.find(prefix, suffix)
        return formats.byml(rf.read(hits[-1])) if hits else None

    gd = (table('GameData/GameDataList.Product.') or {}).get('Data') or {}
    flags = {e['Hash'] for e in gd.get('Bool') or []} | {e['Hash'] for e in gd.get('Enum') or []}
    from .saves import murmur3

    def has(flag):
        return murmur3(flag) in flags

    pouch = table('RSDB/PouchActorInfo.') or []
    old_maps = {r['__RowId']: r['TreasureMapContent'].rsplit('/', 1)[-1].split('.')[0]
                for r in pouch if r.get('TreasureMapContent')}

    def label(actor):
        tokens = actor.split('_')
        while tokens:
            hit = pouch_names.get('_'.join(tokens) + '_Name')
            if hit:
                return hit
            tokens.pop()
        return ''

    out = {}
    named_places = []

    def nearest(field, pos, kind='', reach=math.inf):
        """The name of the closest LocationArea place whose category starts with kind, within reach. Shops are left
        out: their names are the generic "Inn" or "General Store"."""
        hit = min((p for p in named_places if p[0] == field and p[3].startswith(kind) and not p[3].startswith('Shop')),
                  key=lambda p: math.dist(p[2], pos), default=None)
        return hit[1] if hit and math.dist(hit[2], pos) <= reach else None

    def add_near(key, field, cat, name, pos, layer=None, min_gap=0.0, **extra):
        """A place named after where it stands; min_gap drops a second actor of the same category that close by."""
        if min_gap and any(o['cat'] == cat and math.dist((o['x'], o['y'], o['z']), [float(v) for v in pos]) < min_gap
                           for o in out.values()):
            return
        add(key, field, cat, name, pos, layer=layer, **{'sub': nearest(field, pos), **extra})

    def add(key, field, cat, name, pos, track=None, kind=None, layer=None, **extra):
        x, y, z = (float(v) for v in pos)
        if not all(math.isfinite(v) for v in (x, y, z)) or key in out:
            return
        out[key] = dict(id=key, name=name, cat=cat, kind=kind or cat, layer=layer or layer_of(field, cat, x, y, z),
                        x=round(x, 2), y=round(y, 2), z=round(z, 2), track=track, **extra)

    # LocationArea: bubbulfrog caves, dragon's tear regions and the places schema stones name; the temples' markers.
    place_at, tear_regions, markers = {}, {}, {'scene': {}, 'world': {}}
    for row in (table('Banc/LargeDungeon/LocationArea/LargeDungeon.locationarea') or {}).get('Dungeon') or []:
        loc = row['LocationName'].rsplit('/', 1)[-1].split('.')[0]
        markers['scene'].setdefault(loc, []).extend(row.get('Trans') or [])
    for field in ('MainField', 'MinusField'):
        areas = table(f'Banc/{field}/LocationArea/{field}.locationarea') or {}
        for category, rows in areas.items():
            for row in rows or []:
                loc = row['LocationName'].rsplit('/', 1)[-1].split('.')[0]
                coords = row.get('Trans') or []
                if not coords:
                    continue
                place_at.setdefault(loc, (field, coords[0]))
                if loc.startswith('LargeDungeon'):
                    markers['world'].setdefault(loc, []).extend(coords)
                if places_msg.get(loc):
                    named_places.append((field, places_msg[loc], coords[0], category))
                frogs = row.get('CaveMarkerInfo') or []
                if frogs and category.startswith('CaveEntrance'):
                    add(f'{field}/Bubbulfrog/{loc}', field, 'Bubbulfrog', places_msg.get(loc) or loc, frogs[0]['Trans'],
                        ['nz', f'IsGetCaveMasterMedal.{loc}'], sub='Bubbulfrog')
                if category == 'DragonTears':
                    fallback = f"Dragon's Tear {int(loc[-2:])}" if loc[-2:].isdigit() else loc
                    tear_regions[loc] = (places_msg.get(loc) or fallback, coords[0])
        boxes = table(f'Banc/{field}/RecycleBox/{field}.recyclebox') or {}
        for box, entry in boxes.items():
            add(f'{field}/Dispenser/{box}', field, 'Device Dispenser', 'Device Dispenser', entry['Trans'],
                ['nz', f'RecycleBoxData.{box}.IsVisit'])

    # The map units, once each actor hash. A unit the mod replaces may add actors: those are mod-only.
    modded = getattr(rf, 'modded', {})
    seen, korok_types, flowers, starts, goals, pots, carry, tears, fairies, frogs = (set(), {}, [], [], [], [], {}, [], {}, {})
    weapon_chests, loose_weapons, zonaite = {}, set(), []
    # The temple interiors: their own scenes, in their own coordinates. Only their chests and locks are taken; the
    # bosses and travel gates are on the world map already.
    temples = map_temples.temples(rf)
    temple_units = {path: scene for scene in temples for path in map_temples.units(scene)}
    temple_of, boxes, gates = {}, {scene: [] for scene in temples}, {}
    for path in rf.find('Banc/', '.bcett.byml.zs'):
        m = UNITS.fullmatch(path)
        scene = temple_units.get(path)
        if not m and not scene:
            continue
        field, sky = (m.group(1), m.group(2) == 'Sky') if m else ('LargeDungeon', False)
        vanilla = None
        if path in modded:
            original = rf.read_vanilla(path)
            vanilla = {a.get('Hash') for a in ((formats.byml(original) or {}).get('Actors') or [])} if original else set()
        for actor in (formats.byml(rf.read(path)) or {}).get('Actors') or []:
            gyaml, uid, trans = actor.get('Gyaml') or '', actor.get('Hash'), actor.get('Translate')
            if not uid or not trans or uid in seen:
                continue
            seen.add(uid)
            dyn = actor.get('Dynamic') or {}
            if gyaml.startswith('DgnObj_WarpPoint_') and str(actor.get('Name') or '').startswith('LargeDungeon'):
                gates.setdefault(actor['Name'], {})['scene' if scene else 'world'] = (
                    [float(v) for v in trans], float((actor.get('Rotate') or (0, 0, 0))[1]))
            if scene:
                box = map_temples.floor_box(actor)
                if box:
                    boxes[scene].append(box)
                if not (gyaml.startswith('TBox_') or TEMPLE_LOCKS.fullmatch(gyaml)):
                    continue
                temple_of[str(uid)] = scene
            if shops is not None and not scene and gyaml.startswith(SHOP_ACTORS) and len(shops.setdefault(gyaml, [])) < 4:
                shops[gyaml].append([float(v) for v in trans])
            if objects is not None and not scene and gyaml + '_Name' in book_names and all(math.isfinite(float(v)) for v in trans):
                x, y, z = (float(v) for v in trans)
                objects.setdefault(gyaml, []).append([round(x), round(z), 'S' if sky else layer_of(field, 'Object', x, y, z)])
            only_mod = vanilla is not None and uid not in vanilla
            prefix = 'ZGW/' if only_mod else ''
            source = 'ZGW' if only_mod else 'vanilla'
            layer = 'S' if sky else 'T' if scene else None
            if not gyaml.startswith('TBox_'):
                if gyaml.startswith('Weapon_'):
                    loose_weapons.add(gyaml)
                loose_weapons.update(v for v in dyn.values() if isinstance(v, str) and v.startswith('Weapon_'))
            if gyaml.startswith('TBox_'):
                drop = str(dyn.get('Drop__DropActor') or '')
                track, extra = ['guid', str(uid)], {}
                if only_mod:
                    cat = 'ZGW Custom Chest'
                elif drop == 'Obj_SageWill':
                    cat = "Sage's Will"
                elif drop in old_maps:
                    cat, track = 'Old Map', ['nz', f'IsFindTreasureMap.{old_maps[drop]}']
                elif drop.startswith('Obj_AutoBuilderDraftAssassin_'):
                    cat, track = 'Yiga Schematic', ['nz', f'ReadyMadeAutoBuilderDraft.{drop}.IsOwned']
                elif drop.startswith('Armor_'):
                    cat, track = 'Armor', ['armor', str(uid), f'IsGet.{drop}']
                else:
                    cat = 'Treasure Chest'
                if cat == 'Treasure Chest' and drop.startswith('Weapon_'):
                    weapon_chests.setdefault(drop, []).append(f'{prefix}{field}/TBox/{uid}')
                name = draft_names.get(f'{drop}_Name') if cat == 'Yiga Schematic' else None
                add(f'{prefix}{field}/TBox/{uid}', field, cat, name or label(drop) or 'Treasure chest', trans, track,
                    kind='Chest', layer=layer, source=source, reward=drop, **extra)
            elif scene:
                add(f'{prefix}{field}/Lock/{uid}', field, 'Temple Lock', 'Temple lock', trans, layer=layer, source=source)
            elif gyaml.startswith('Enemy_Lynel'):
                add(f'{prefix}{field}/Lynel/{uid}', field, 'Lynel', book_names.get(gyaml.replace('_Boss', '') + '_Name') or 'Lynel',
                    trans, layer=layer, source=source)
            elif gyaml.startswith('Enemy_') and gyaml.split('_', 2)[1] in BOSSES:
                if has(f'IsDefeatBossEnemy.{uid}'):
                    cat = BOSSES[gyaml.split('_', 2)[1]]
                    add(f'{prefix}{field}/Boss/{uid}', field, cat, book_names.get(gyaml + '_Name') or cat, trans,
                        ['nz', f'IsDefeatBossEnemy.{uid}'], layer=layer, source=source)
            elif gyaml.startswith('Enemy_CaveMaster'):
                frogs.setdefault(dyn.get('LocationName', ''), (field, trans))
            elif gyaml == 'Npc_CraftSignboard001':
                add(f'{prefix}{field}/Sign/{uid}', field, 'Hudson Sign', 'Hudson construction sign', trans, ['guid', str(uid)],
                    layer=layer, source=source)
            elif gyaml in ('Npc_HiddenKorokFly', 'Npc_HiddenKorokGround'):
                korok_types[uid] = dyn.get('HideType')
            elif gyaml == 'Obj_Plant_Korok_A_01':
                flowers.append((trans, dyn.get('TrackingFlowerType')))
            elif gyaml == 'FldObj_KorokStartingBlock_A_01':
                starts.append(trans)
            elif gyaml == 'FldObj_KorokGoalBlock_A_02':
                goals.append(trans)
            elif gyaml == 'Obj_KorokPotFixedVine_A_01':
                pots.append(trans)
            elif gyaml in ('KorokCarry_Destination', 'KorokCarryPassenger_Pair'):
                carry[uid] = (gyaml, trans, [link.get('Dst') for link in actor.get('Links') or []])
            elif gyaml == 'FldObj_DragonTears_01':
                tears.append(trans)
            elif re.fullmatch(r'Npc_DressFairy_\d\d', gyaml):
                fairies.setdefault(gyaml, trans)
            elif gyaml == 'FldObj_CliffHorseGod_A_01' and has('IsAppear_HorseGod'):
                add(f'MainField/GreatFairy/HorseGod', 'MainField', 'Great Fairy', npc_names.get('Npc_HorseGod_Name') or 'Malanya',
                    trans, ['nz', 'IsAppear_HorseGod'], sub='Horse god')
            elif re.fullmatch(r'Obj_ResearcherNotes_A_\d\d', gyaml):
                flag = gyaml + '_Generation'
                add(f'{prefix}{field}/Tablet/{uid}', field, 'Stone Tablet', 'Stone tablet', trans,
                    ['nz', flag] if has(flag) else None, layer=layer, source=source, sub=f'Tablet {int(gyaml[-2:])}')
            elif gyaml.startswith('Item_CookSet'):
                add(f'{prefix}{field}/Pot/{uid}', field, 'Cooking Pot', 'Cooking pot', trans, layer=layer, source=source)
            elif gyaml.startswith('Obj_TreeCherry_A_01'):
                add(f'{prefix}{field}/Cherry/{uid}', field, 'Cherry Tree', 'Cherry tree', trans, layer=layer, source=source)
            elif GODDESS_STATUES.fullmatch(gyaml):
                add_near(f'{prefix}{field}/Goddess/{uid}', field, 'Goddess Statue',
                         npc_names.get(f'{gyaml}_Name') or npc_names.get('TwnObj_SuperGoddesStatue_A_01_Name') or 'Goddess Statue',
                         trans, layer=layer, source=source,
                         sub=nearest(field, trans, 'City', 400.0) or nearest(field, trans, 'Spot', 150.0) or nearest(field, trans))
            elif gyaml == 'MiasmaSwarm':
                add_near(f'{prefix}{field}/Gloom/{uid}', field, 'Gloom Spawn', 'Gloom spawn', trans, layer=layer, source=source)
            elif gyaml == 'Npc_NushiShop':
                add_near(f'{prefix}{field}/Koltin/{uid}', field, 'Koltin Balloon', npc_names.get('Npc_NushiShop_Name') or 'Koltin',
                         trans, layer=layer, source=source)
            elif TEMPLE_BOSSES.fullmatch(gyaml):
                base = gyaml.removesuffix('_Underground')
                # A Depths rematch has its own defeat flag, as the overworld bosses do; a temple boss counts when the
                # temple's quest is complete.
                track = (['nz', f'IsDefeatBossEnemy.{uid}'] if gyaml != base and has(f'IsDefeatBossEnemy.{uid}') else
                         ['complete', f"Step_{TEMPLE_QUESTS[TEMPLE_BOSSES.fullmatch(gyaml).group(1)]}"] if gyaml == base else None)
                add_near(f'{prefix}{field}/TempleBoss/{uid}', field, 'Dungeon Boss', book_names.get(f'{base}_Name') or 'Temple boss',
                         trans, layer=layer, min_gap=250.0, source=source, track=track,
                         sub='Depths rematch' if gyaml != base else nearest(field, trans, 'Dungeon'))
            elif gyaml in TRAVEL_GATES:
                add_near(f'{prefix}{field}/Gate/{uid}', field, 'Other Travel Gate', 'Travel gate', trans, layer=layer, min_gap=10.0,
                         source=source)
            elif gyaml.startswith('Obj_Zonau_DeepElevator_'):
                add_near(f'{prefix}{field}/Elevator/{uid}', field, 'Zonai Elevator', 'Zonai elevator', trans, layer=layer,
                         source=source)
            elif MINIGAMES.fullmatch(gyaml):
                host = npc_names.get(f'{gyaml}_Name') or npc_names.get(f"{gyaml.rsplit('_', 1)[0]}_Name")
                add_near(f'{prefix}{field}/Minigame/{uid}', field, 'Minigame', nearest(field, trans) or 'Minigame', trans,
                         layer=layer, min_gap=100.0, source=source, sub=f'Host: {host}' if host else 'Mine cart' if 'Train' in gyaml else None)
            elif gyaml == 'Obj_Mineral_D_01':
                zonaite.append((field, layer, trans))

    shifted = place_temples(out, temples, temple_of, boxes, places_msg)
    if temples_out is not None:
        for scene, temple in temples.items():
            name = temple['location']
            gate = gates.get(name, {})
            place = map_temples.placement(markers['scene'].get(name, []), markers['world'].get(name, []),
                                          (gate['scene'], gate['world']) if len(gate) == 2 else None)
            if not place and scene in shifted:
                place = dict(zip(('yaw', 'x', 'y', 'z'), (0.0, *(round(v, 3) for v in shifted[scene]))))
            temples_out[scene] = {
                'place': place,
                'boxes': [[*(round(v, 3) for v in centre), round(yaw, 6), *(round(v, 3) for v in half),
                           map_temples.floor_id(temple, number)] for centre, yaw, half, number in boxes[scene]]}

    # A chest weapon found nowhere else in the map units (in no other chest, not lying around, not carried by an
    # enemy) is a unique weapon: Biggoron's Sword, the Hylian Shield, the Fierce Deity Sword and the like.
    for drop, keys in weapon_chests.items():
        keys = [k for k in keys if k in out]           # the temple copies of world chests are gone
        if len(keys) == 1 and drop not in loose_weapons:
            out[keys[0]]['cat'] = 'Unique Weapon'
    cells = {}
    for field, layer, pos in zonaite:
        x, y, z = (float(v) for v in pos)
        if all(math.isfinite(v) for v in (x, y, z)):
            layer = layer or layer_of(field, 'Zonaite Deposit', x, y, z)
            cells.setdefault((field, layer, math.floor(x / ZONAITE_CELL), math.floor(z / ZONAITE_CELL)), []).append((x, y, z))
    for (field, layer, cx, cz), points in sorted(cells.items()):
        mid = [sum(p[i] for p in points) / len(points) for i in range(3)]
        pos = min(points, key=lambda p: math.dist(p, mid))
        add_near(f'{field}/Zonaite/{layer}/{cx}/{cz}', field, 'Zonaite Deposit',
                 'Zonaite deposit' if len(points) == 1 else f'{len(points)} Zonaite deposits', pos, layer=layer)

    for loc, (field, pos) in sorted(frogs.items()):
        if loc and has(f'IsGetCaveMasterMedal.{loc}'):
            add(f'{field}/Bubbulfrog/{loc}', field, 'Bubbulfrog', places_msg.get(loc) or loc, pos,
                ['nz', f'IsGetCaveMasterMedal.{loc}'], sub='Bubbulfrog')
    for tear, (title, near) in sorted(tear_regions.items()):
        if has(f'Complete_{tear}'):
            add(f'MainField/DragonTear/{tear}', 'MainField', "Dragon's Tear", title, _near(tears, near, 600.0) or near,
                ['nz', f'Complete_{tear}'])
    for actor, pos in sorted(fairies.items()):
        if has(f'IsAppear_{actor[4:]}'):
            add(f'MainField/GreatFairy/{actor}', 'MainField', 'Great Fairy', npc_names.get(f'{actor}_Name') or 'Great Fairy',
                pos, ['nz', f'IsAppear_{actor[4:]}'])
    for draft, place in SCHEMA_STONES.items():
        if place in place_at:
            field, pos = place_at[place]
            add(f'{field}/SchemaStone/{draft}', field, 'Schema Stone', draft_names.get(f'{draft}_Name') or 'Schema stone', pos,
                ['nz', f'ReadyMadeAutoBuilderDraft.{draft}.IsOwned'])

    # Koroks: the hidden ones and the pairs of Korok friends, from the game's own korok table.
    koroks = table('Banc/MainField/HiddenKorok/MainField.hiddenkorok') or {}
    trails = _flower_trails(flowers)
    pairs = []
    for gyaml, origin, targets in carry.values():
        if gyaml == 'KorokCarryPassenger_Pair':
            peer = next((carry[t] for t in targets if t in carry and carry[t][0] == 'KorokCarry_Destination'), None)
            if peer:
                pairs.append((origin, peer[1]))
    for raw, pos in (koroks.get('HiddenKorok') or {}).items():
        hide = korok_types.get(int(raw))
        sub, path = KOROK_PUZZLES.get(hide, 'Korok seed'), None
        if hide == 10 and _near(pots, pos, 30.0) is not None:
            sub = 'Acorn in a hole'
        elif hide == 3 and trails:
            path = min(trails, key=lambda t: math.dist(t[-1], pos)) + [pos]
        elif hide == 4 and starts:
            path = [_near(starts, pos), pos]
        elif hide == 11 and starts and goals:
            path = [_near(starts, pos), _near(goals, pos)]
        add(f'MainField/Korok/{raw}', 'MainField', 'Korok Seed', 'Korok seed', pos, ['nz', f'IsAppearKorok.{raw}'], sub=sub,
            path=[[round(p[0], 1), round(p[2], 1)] for p in path] if path else None)
    for raw, pos in (koroks.get('CarryKorok') or {}).items():
        pair = _near([p[1] for p in pairs], pos, 5.0)
        start = next((p[0] for p in pairs if p[1] is pair), None) if pair else None
        add(f'MainField/KorokFriends/{raw}', 'MainField', 'Korok Seed', 'Korok friends', pos, ['clear', f'KorokCarryProgress.{raw}'],
            sub='Bring the Korok to its friend', path=[[round(start[0], 1), round(start[2], 1)], [round(pos[0], 1), round(pos[2], 1)]] if start else None)
    return sorted(out.values(), key=lambda p: (p['cat'], p['name'], p['id']))


# Enum values in progress.sav are the murmur3 hashes of their names.
CLEAR, OPEN, ENTER, COMPLETE = 1654019904, 404286466, 2121473774, 1275749364
# bool64key entry whose value is the offset of a list of u64 actor hashes ending in 0: the actors the save remembers
# as used for good (opened chests, Hudson signs). Read the same way by the old ZGW map (save-format.mjs).
GUID_LIST = 0xa3db7114


def guids(progress):
    """The save's set of used actor hashes; None when the save has no list or it runs off the end."""
    where = progress.index.get(GUID_LIST)
    if not where or where[0] != 'bool64key':
        return None
    at = struct.unpack_from('<I', progress.data, where[1] + 4)[0]
    if at < progress.data_offset or at % 4:
        return None
    found = set()
    for at in range(at, len(progress.data) - 7, 8):
        value = struct.unpack_from('<Q', progress.data, at)[0]
        if not value:
            return found
        found.add(value)
    return None


def state(progress, used, track):
    """'done', 'found' (a shrine entered, not cleared), 'open' (not done) or None when the save says nothing."""
    rule, key = track[0], track[1]
    if rule in ('guid', 'armor'):
        if used is not None and int(key) in used:
            return 'done'
        if rule == 'armor':
            value = progress.get(track[2])
            if value is not None:
                return 'done' if value else 'open'
        return None if used is None else 'open'
    value = progress.get(key)
    if value is None:
        return None
    if rule == 'nz':
        return 'done' if value else 'open'
    if rule == 'open':
        return 'done' if value == OPEN else 'open'
    if rule == 'clear':
        return 'done' if value == CLEAR else 'open'
    if rule == 'complete':
        return 'done' if value == COMPLETE else 'open'
    if rule == 'shrine':
        return 'done' if value == CLEAR else 'found' if value in (OPEN, ENTER) else 'open'
    return None
