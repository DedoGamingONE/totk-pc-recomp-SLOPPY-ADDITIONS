"""Writes runtime/coop_lists.h: what co-op's shared progress (runtime/coop_progress.c and its parts) knows of the game's data.

    python tools/coop/progress_lists.py <romfs folder of the 1.4.3 install> [--check]

Python 3.14 (compression.zstd). The folder has romfs.bin and index.json. --check compares only.

The game keeps its state in flags, listed in GameData/GameDataList: kind, saved or not, what resets it, and for a group of
flags (a "struct") its members. A flag is named by the hash of its name. Which of them two games can share follows from who
writes them, and that is read from the game's event flows and AI graphs:

  once     only ever set: a talk had, a place seen, a movie played, a gate opened. Set in one game, set in all, for good.
  free     set and cleared again, and the world's own logic looks at it. The last change counts.
  left out what only a conversation looks at; what the logic of every game works out for itself, all the time ("held"); what
           says where this player is or what they are doing (TEMPORARY); minigames; what a character owns.
"""
import re
import sys
from collections import Counter, defaultdict
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))   # not there of itself in the setup's Python
import flows   # noqa: E402
import gamefiles   # noqa: E402

OUT = Path(__file__).resolve().parents[2] / 'runtime/coop_lists.h'


def name_hash(name):   # MurmurHash3, 32 bits, seed 0 (game_flag_hash in runtime/game_flags.c)
    data, h, turn = name.encode(), 0, lambda x, by: (x << by | x >> 32 - by) & 0xFFFFFFFF
    for i in range(0, len(data), 4):
        word = int.from_bytes(data[i:i + 4], 'little') * 0xCC9E2D51 & 0xFFFFFFFF
        h ^= turn(word, 15) * 0x1B873593 & 0xFFFFFFFF
        if i + 4 <= len(data):
            h = turn(h, 13) * 5 + 0xE6546B64 & 0xFFFFFFFF
    h ^= len(data)
    h = (h ^ h >> 16) * 0x85EBCA6B & 0xFFFFFFFF
    h = (h ^ h >> 13) * 0xC2B2AE35 & 0xFFFFFFFF
    return h ^ h >> 16


# ---- chosen by hand

# Groups of flags that are only ever set. The hexadecimal ones have no name in the files: first defeats of an enemy kind,
# movies kept for the memories, saddles and reins of the stables.
ONCE_GROUPS = ['HavePlayedEvent', 'IsVisitLocation', 'HaveTalked', 'IsVisitLocationArea_CaveEntrance', 'cd3ec27e', '9996d238',
               'DragonMemoryDataForUI', 'IsGetSkyObjZonauRobotBackground', 'CheckPoint_IsDisplayFoliage', 'IsActivateCannon',
               'IsOpenCannon', 'EnemyHaveKeyCrystalCancelAttachment', 'KeyCrystalDungeonUnlocked', 'IsGetFirstDrop', '7946378a', 'c4fa3732']
NOT_IN_GROUPS = ['IsOpenList', 'cbee25ea']   # how a menu shows such a group
ONCE_MEMBERS = ['MapData.IsOpenGround', 'MapData.IsOpenUnderGround', 'MapData.6ffb9cf7']
SEEDS, GEMS = 'IsAppearKorok', 'IsGetCaveMasterMedal'
# Groups that go through their values in the game's order. A crystal's way to its shrine is an event of the player who carries it.
SHRINES, ROOTS, PAIRS, CRYSTALS = 'DungeonState', 'ArrivalPointState', 'KorokCarryProgress', 'KeyCrystalDungeonState'
CRYSTALS_FROM = 'Open'

# Only ever set as well, but by the game's code: no file shows it.
ONCE_BY_CODE = '''
    AncientIsland07_Fallen AncientIsland09_Fallen AncientIsland10_Fallen AncientIsland11_Fallen AncientIsland12_Fallen AncientIsland13_Fallen
    BaseCamp_Npc_Goron011_Talk01 BlindRuins_CaveAppeared BlindRuins_ReportFireTreasure BlindRuins_ReportThunderTreasure
    BlindRuins_ReportWaterTreasure BlindRuins_ReportWindTreasure CarryToShrine04_ClearDark CharaDirectory_IsEnableCharaDirectory
    Connect_FirstIsland_Minus1stLight Connect_FirstIsland_Minus2ndLight Connect_FirstIsland_Minus3rdLight Connect_FirstIsland_Minus4thLight
    Fairy3_DeleteWagon Fairy4_DeleteWagon Fairy_MapOpen_DressFairy_00 Fairy_MapOpen_DressFairy_01 Fairy_MapOpen_DressFairy_02
    FirstIsland_IsGet_Master_OneTouchBond FirstReCycleBox GotoFironeZonauRemains_DepartedLater HaveMasterSword_Talk_Npc_Attacked_004
    HorseInn_Arrived{Futago,Heigen,Higakare,Kougen,LakeSide,Maritta,Minakare,Mori,RiverSide,Sanroku,Setsugen,Sitsugen,Tabanta}
    IsActivated_Minus00{01,03,06,07,08,09,10,12,13,14,15,16,17,18,19,20,22,24,25}_NPCZonauGolem IsActivated_Minus0001_NPCZonauGolem_Shop
    IsAppear_DressFairy_0{0,1,2,3} IsGameClear IsGetReward_BluePrint{2,3,4,5,6,7,8,9,10} JobSunazarashi_SetActor
    LargeDungeonWater_PipeEffectOff LargeDungeonWater_PipeWater_Off MainChallenge_GenerateBaseCampGuide MainChallenge_GenerateBaseCampGuide_Goron
    MainChallenge_GenerateBaseCampGuide_Zora Minus_DemonStatue{1,2,3,4,5,6} NPC_Kokiri007_Appear Npc_Attacked02_00{1,2,3,4}_HelpOn
    Npc_BaseCamp008_HelpOn Npc_Goron018_GoToCity Npc_NorthHateru_around001_HelpOn Npc_Road_012_HelpOn
    OpenWarpPoint_LargeDungeon{Fire,Thunder,Water} Revive_Restaurant Revive_TreasureShop SageOfFire_Get_SecretStone SageOfGerudo_GetHeart
    SageOfGerudo_PyramidLiftOn SageOfSky_IsOpenBackDoorInTempleOfTime SageOfSoul_EventStart_{LeftArm,LeftLeg,RightArm,RightLeg}
    SageOfSoul_SatelliteTemple_LightOn_ChangeActor SageOfSoul_TouchedHeadPart_ExitedArea SageOfWind_ZeldaBlack_Del SkyIsland0010_DungeonAppeared
    Tribune03_Starts_byChork Tribune11_Step1_Comp Tribune16_DeleteWagon Tribune_AllClear
    UndergroundBoss_{Gerudo,Goron,Rito,Zora}_0{1,2,3} subchallnpc000_twin_ChangeSchedule'''
FREE_BY_CODE = 'SkyIsland0012_Activated SkyIsland0013_Activated SkyIsland0014_Activated SageOfWind_IsRitoPlazaSnow SageOfWind_IsRitoVillageSnow'

# Where this player is, what they are doing or carry, their round of a minigame.
TEMPORARY = re.compile(r'''Playing|InGame$|(In|Now|Near)$|^IsNow_|_In_|_Link_|InBridge|InArea|OnArea|InTheMiddle|PositionCheck|NearNPC|infence|^MyHomeBuilder|
    ^MiniGame_|_MiniGame_|^Circuit_|^ShieldSurfing_|^UotoriTreasureShop_|^TreasureBoxShop_|^BuildHouse_|^Canyon_Gaman_|_Battle\d?$|BattleStart|
    IsFighting|RecentTalk|TalkBranch|^ExcludeChoice_|NewsPaper|OntheTable|MaxPouch|TipsGuidance|VehicleAlive|BuySpike|RayTalk|CreateRing|
    FirstMeetingTalk|SoonAfterSong|JustTalked|_Lesson$''', re.X)

# Counts that only grow, and other numbers of the world.
MOST = '''BZ_Chase_ClearNum BlindRuins_GetTreasureCount ClearCount_Tribune Connect_FirstIsland_TotalPart Connect_FirstIsland_TotalPartMinus
    Count_Rescue_NewCanyonMissingPersonsCase DemonStatue_{KnownWhereIs,Meet,WhereIs}Count FairyRevivalNum Hateno_VillageMayorElection_count
    HeroStatues_BallCarriedFirstNum HeroStatues_BallPutItFirstNum HorseInnChallenge007_NumbeOfDefeat HorseInn_RewardItemPresentedCount
    Kohga{Begin,Continue,Again,Final} MapOpenNumber MedohArmor_WaterMovedCount NumOfHugeEnemy1to3 NumOfHugeEnemy4to6 NumOfSageClear
    Num_ComplimentingChallenges Num_EightHeroStatues Num_ZonauReliefSearch PhotoSpot_Challenge_Clear PlayNum_MemoryOfTheDragon
    Raise_GoddesStatue_ClearSpringCount SageOfGerudo_DefenseCount SageOfGerudo_PyramidSwitchCount SageOfGerudo_RougeLightningLevel
    SageOfSoul_Collected_PartsCount SageOfZora_CheckTerminalNum Sage_ParasailList_MadeNum SageodZora_AncientFacility_WaterUP
    SageofZora_AncientFacility_WaterUP_S ShrineRegisterNumber Uotori_RevivePlan_GetWoodTotalCount Uotori_ReviveStatusCheck
    WellDiscoverNumCurrent WellReportNum'''
FREE_INTS = '''HeroStatues_BallEnterAreaTotalNum HeroStatues_NotRewardBallNum HorseInnMemberPoint HorseInn_NextRankNeetPoint
    HorseInn_NextRewardNeetPoint HorseInn_RewardItemPresentNum LargeDungeonFire_TerminalNum LargeDungeonFire_Turntable_0{2,3,5}_Angle
    LargeDungeonWind_TerminalNum NumOfNotToldPlates Num_Know_FourStonePlates_NotInform NushiShop_TravelState Residue_MemoryOfTheDragon
    Uotori_RevivePlan_GetWoodCount Uotori_RevivePlan_GetWoodCount_Remained WellDiscoverNumLeft WellDiscoverNumTotal'''
FREE_ENUMS = 'Opening_ZledaTalkState01 Opening_ZledaTalkState02 Opening_ZledaTalkState03 SageOfFire_Yunbo_Accessory SageOfSoul_Beam_CheckPoint'

# Where Hestu is, spread over his flags: two games settle them together. The arrays' first elements belong to it too.
HESTU = re.compile('^OldKorok_')
HESTU_ARRAYS = 'OldKorok_ExpandPouchNum OldKorok_LastTalkPlace OldKorok_TravelState'

# The events in which a temple's heart container is picked up.
HEARTS = ['DmT_ZO_BossOut', 'DmT_ZN_BossOut', 'DmT_GE_BossOut', 'DmT_BZ_GoBackBC', 'DmT_GO_BossOut', 'DmT_RT_BossOut']
KILLS, KILLS_ALSO = 'fb4b52f6', ('14b65ac0', 'd15a168f')   # defeats by enemy kind: a plain count, and one of four of another group


# What a player's hands or weapons do to a thing in the world, as the map's logic hears of it: the output of a logic node and the
# kinds of node it counts for. A sensor counts when it waits for a thing, not for somebody.
SIGNALS = {'Left': 'Lever', 'Right': 'Lever', 'OnState': 'LightSwitch|BootUp', 'SnappingStarted': '', 'AttachedScraBuild': 'PowerReceiver',
           'PointedKeyCrystal': 'KeyCrystal', 'Burning': 'Burnable', 'IsStrikedLightning': 'ChemicalPerceive', 'ContactWater': 'ChemicalPerceive',
           'ContactRitoSageSkill': 'ChemicalPerceive', 'ContactGerudoSageSkill': 'ChemicalPerceive', 'IsHit': 'Observer',
           'Dead': 'SimpleActor|DeathProcComplete'}
SOMEBODY = re.compile('^(Player|Npc_|Enemy_|Animal_|Item_)')
SCENERY = re.compile('^(Obj_RockBroken|WallCrack|FldObj_|Obj_Tree|TreasureLocater|IceWall)')   # broken: gone for everybody
NOT_SHARED = re.compile('^(SecretBase|MiniGame|Circuit|Goron_MiniGame)_|^BuildHouse_AreaInRoom|^Uotori_RevivePlan_NG|_OutofStock$')   # flags whose signals stay at home
ALWAYS_THERE = ('Logic_Create', 'Logic_Delete', 'RespawnTrigger')   # inputs that say whether a thing exists


def names(text):   # words, with {a,b} spelled out
    for word in text.split():
        head, brace, rest = word.partition('{')
        if not brace:
            yield word
            continue
        middle, _, tail = rest.partition('}')
        yield from (n for m in middle.split(',') for n in names(head + m + tail))


def number(name):   # a name's hash, or the hash itself
    return int(name, 16) if re.fullmatch('[0-9a-f]{8}', name) else name_hash(name)


# ---- the game's files

class Game:
    def __init__(self, folder):
        self.rom = gamefiles.RomFS(folder)
        data = gamefiles.byml_read(self.rom.read(self.rom.newest('GameData/GameDataList.Product.')))['Data']
        self.kind, self.values, self.kept, self.group = {}, {}, set(), {}
        for kind in ('Bool', 'Int', 'Enum', 'IntArray'):
            for row in data[kind]:
                flag = row['Hash'] & 0xFFFFFFFF
                self.kind[flag] = kind
                if row['SaveFileIndex'] == 0 and row['ResetTypeValue'] in (0x10, 0x50):   # kept in the save for good
                    self.kept.add(flag)
                if kind == 'Enum':
                    self.values[flag] = [(name, v & 0xFFFFFFFF) for name, v in zip(row['RawValues'], row['Values'])]
        self.members = defaultdict(dict)   # group: {member's name hash: flag or group}
        for row in data['Struct']:
            for m in row['DefaultValue']:
                self.members[row['Hash'] & 0xFFFFFFFF][m['Hash'] & 0xFFFFFFFF] = m['Value'] & 0xFFFFFFFF
                self.group[m['Value'] & 0xFFFFFFFF] = row['Hash'] & 0xFFFFFFFF
        self.conditions = {part & 0xFFFFFFFF for row in data['BoolExp'] for pair in row['Values'] for part in pair}
        self.flows, self.graphs = {}, {}
        for path in self.rom.files:
            if '.bfevfl' in path:
                self.flows[path.split('/')[-1].split('.')[0]] = flows.Flow(self.rom.read(path))   # a newer version comes later
            elif '.ainb' in path or path.endswith('.pack.zs'):
                raw = self.rom.read(path)
                for name, part in gamefiles.sarc_read(raw).items() if raw[:4] == b'SARC' else ((path, raw),):
                    if part[:4] == b'AIB ' and name not in self.graphs:
                        self.graphs[name] = flows.Graph(part).nodes

    def in_group(self, name, kind):   # a group's flags of a kind, with the hash of each one's name in it
        return {flag: member for member, flag in self.members[number(name)].items() if flag in self.kept and self.kind[flag] == kind}

    def member(self, path):
        at = None
        for part in path.split('.'):
            at = self.members[at][number(part)] if at else number(part)
        return at


def writers(game):
    """Per flag the ways files write it: 1 set, 0 cleared, H held, ? computed; and the names that graphs only read."""
    how, read = defaultdict(set), set()
    for nodes in game.graphs.values():
        for node in nodes:
            put, name = node['inputs'], node['name']
            flag = next((put[k] for k in ('GameDataNameBool', 'GameDataName') if isinstance(put.get(k), str)), None)
            if 'Set' in name and 'GameData' in name:
                if not flag:
                    continue
                if name == 'HoldGameDataSetBoolSimple':   # 0 follows its input, 1 only sets, 2 only clears
                    how[flag].add({0: 'H', 1: 1, 2: 0}[put['SetBoolValue']])
                elif 'SetBool' in name:
                    how[flag].add(1 if 'True' in name else 0)
                elif 'GameDataBool' in name:
                    how[flag].add(int(put['Value']) if isinstance(put['Value'], bool) else '?')
            else:
                read.update(v for v in list(put.values()) + list(node['fixed'].values()) if isinstance(v, str))
    for flow in game.flows.values():
        for event in flow.events:
            if event['name'] == 'EventTriggerSetGameDataBool':
                value = event['params']['Value']
                how[event['params']['GameDataName']].add(int(value) if isinstance(value, bool) else '?')
    return how, read


# ---- the lists

def sort_flags(game):
    lists, how_written = {}, writers(game)
    how, read = how_written
    alone = lambda name: number(name) in game.kept and number(name) not in game.group
    once, free, hestu = set(), set(), {'B': set()}
    for group in ONCE_GROUPS:
        once |= {f for f, member in game.in_group(group, 'Bool').items() if member not in map(number, NOT_IN_GROUPS)}
    for kind in ('Fire', 'Water', 'Wind', 'Electric', 'Soul'):   # the temples' locks and maps
        temple = game.members[game.member('MapData.LargeDungeon.' + kind)]
        once |= {f for f in list(game.members[temple[number('IsOpen')]].values()) + [temple[number('IsGetMap')]] if f in game.kept}
    once |= {game.member(path) for path in ONCE_MEMBERS} | {number(n) for n in names(ONCE_BY_CODE)}
    free |= {number(n) for n in names(FREE_BY_CODE)}
    for name, ways in how.items():
        if not alone(name) or game.kind[number(name)] != 'Bool':
            continue
        if HESTU.match(name):
            hestu['B'].add(number(name))
        elif ways == {1}:
            once.add(number(name))
        elif 'H' not in ways and not TEMPORARY.search(name) and (name in read or number(name) in game.conditions):
            free.add(number(name))
    lists['Once'] = once
    lists['Seeds'], lists['Gems'] = set(game.in_group(SEEDS, 'Bool')), set(game.in_group(GEMS, 'Bool'))
    lists['Free'] = free - once
    for title, group in (('Shrines', SHRINES), ('Roots', ROOTS), ('Pairs', PAIRS), ('Crystals', CRYSTALS)):
        lists[title] = set(game.in_group(group, 'Enum'))
    lists['Most'], lists['FreeInts'] = {number(n) for n in names(MOST)}, {number(n) for n in names(FREE_INTS)}
    lists['FreeEnums'] = {number(n) for n in names(FREE_ENUMS)}
    lists['Hestu'], lists['HestuArrays'] = hestu['B'], {number(n) for n in names(HESTU_ARRAYS)}
    for title, flags in lists.items():
        kind = {'Most': 'Int', 'FreeInts': 'Int', 'FreeEnums': 'Enum', 'HestuArrays': 'IntArray', 'Shrines': 'Enum', 'Roots': 'Enum', 'Pairs': 'Enum',
                'Crystals': 'Enum'}.get(title, 'Bool')
        lost = [f'{f:08x}' for f in flags if game.kind.get(f) != kind or (f not in game.kept and kind != 'IntArray')]
        if lost:
            raise SystemExit(f'{title}: not such flags in this game: {lost}')
    every = [f for flags in lists.values() for f in flags]
    if len(every) != len(set(every)):
        raise SystemExit(f'in two lists: {[hex(f) for f in set(every) if every.count(f) > 1]}')
    return lists


def order_of(game, flags):
    orders = {tuple(game.values[f]) for f in flags}
    if len(orders) != 1:
        raise SystemExit('flags of one group with different values')
    return list(orders.pop())


def quests(game):
    """Per quest that is shared: its step flag, the hash of its name, its steps in order and which of them are a minigame's."""
    rows = gamefiles.byml_read(game.rom.read(game.rom.newest('RSDB/Challenge.Product.')))
    out = []
    for row in rows:
        name = row['__RowId'].split('/')[-1].split('.')[0]
        if row.get('GameSafetySetting') and not row.get('Category'):
            continue   # nothing but a minigame
        flag = name_hash('Step_' + name)
        games = {step['Name'] for step in row['Steps'] if step.get('IsMiniGame')}
        out.append((flag, name_hash(name), [v for _, v in game.values[flag]], {v for n, v in game.values[flag] if n in games}))
    return sorted(out)


def one_way(events):
    """What comes after what in a flow, with a fork's branches one after the other: every one of them happens."""
    after = [list(e['next']) for e in events]

    def reached(start):
        seen, todo = set(), [start]
        while todo:
            at = todo.pop()
            if at not in seen:
                seen.add(at)
                todo += after[at]
        return seen
    forks = sorted((i for i, e in enumerate(events) if e['kind'] == 'fork'), key=lambda i: len(reached(i)))   # the inner ones first
    for i in forks:
        branches = after[i]
        after[i] = branches[:1]
        for branch, then in zip(branches, branches[1:] + [events[i]['join']]):
            for at in reached(branch):
                if not after[at] and at != then:
                    after[at] = [then]
    return after


def gift(event):   # (kind, name, count) as in coop_rewards.c
    name, given = event['name'], event['params']
    if event.get('flow') == 'GetPouchContent' and name in ('GetPouchContentByActorName', 'GetPouchContentByActorNameImpl'):
        return ('i', given['ActorName'], 1)
    if event.get('flow') == 'HorseInnMaster' and name == 'Point_GetFlow':
        return ('p', 'HorseInnMemberPoint', next((v for v in given.values() if type(v) is int), 1))
    if name == 'EventTriggerAddOrRemovePouchContent' and type(given['Num']) is int and given['Num'] > 0:
        return ('i', given['Actor'], given['Num'])
    if name == 'EventTriggerIncreaseRupee' and type(given['Value']) is int and given['Value'] > 0:
        return ('r', 'rupee', given['Value'])


def rewards(game):
    """Per quest what the event that finishes it always gives: every way through its last step passes the gift too."""
    found = defaultdict(list)
    for flow in game.flows.values():
        ends = [(i, e['params']['ChallengeName']) for i, e in enumerate(flow.events)
                if 'ProgressChallengeStep' in e['name'] and e['params'].get('StepName') == 'Complete']
        gifts = [(i, gift(e)) for i, e in enumerate(flow.events) if gift(e)]
        if not ends or not gifts:
            continue
        after = one_way(flow.events)

        def ways(starts, without):
            seen, todo = set(), [s for s in starts if s != without]
            while todo:
                at = todo.pop()
                if at not in seen:
                    seen.add(at)
                    todo += [n for n in after[at] if n != without]
            return seen
        for end, quest in ends:
            always = Counter()
            for at, (kind, name, count) in gifts:
                led = any(end in ways([start], None) and end not in ways([start], at) for start in flow.entries.values())
                follows = at in ways([end], None) and not any(not after[k] for k in ways([end], at))
                if led and all(end not in ways([start], at) for start in flow.entries.values()) or follows:
                    always[kind, name] += count
            if always:
                found[quest].append(always)
    out = []
    for quest, places in found.items():   # finished in several places: what all of them give
        same = places[0]
        for other in places[1:]:
            same &= other
        out += [(name_hash(quest), kind, name, count, quest) for (kind, name), count in same.items()]
    return sorted(out)


def kills(game):
    rows = [(flag, member) for flag, member in game.in_group(KILLS, 'Int').items()]
    group, which = KILLS_ALSO
    rows += [(game.members[inner][number(which)], member) for member, inner in game.members[number(group)].items()]
    actors = {name_hash(name): name for name in (p.split('/')[-1].split('.')[0] for p in game.rom.files if p.startswith('Pack/Actor/'))}
    return sorted((flag, actors[member]) for flag, member in rows if member in actors)


def pouch(game):
    rows = gamefiles.byml_read(game.rom.read(game.rom.newest('RSDB/PouchActorInfo.Product.')))
    bundles = sorted((r['__RowId'], r['BundleActor'].split('/')[-1].split('.')[0], r['BundleActorNum']) for r in rows if r.get('BundleActor'))
    unseen = sorted(r['__RowId'] for r in rows if r.get('PouchSpecialDeal') == 'NotPushToPouch' and r.get('PouchCategory') == 'KeyItem')
    return bundles, unseen


def wills(game):
    """The chests with a Sage's Will: the hash of their place."""
    out = set()
    for path in game.rom.files:
        if path.startswith('Banc/') and path.endswith('.bcett.byml.zs') and b'Obj_SageWill' in (raw := game.rom.read(path)):
            for actor in gamefiles.byml_read(raw).get('Actors') or []:
                if (actor.get('Dynamic') or {}).get('Drop__DropActor') == 'Obj_SageWill':
                    out.add(int(actor['Hash']))
    return sorted(out)


def triggers(game):
    """The signals that lead to a saved flag: (logic group, a placement in it, the node's number in its module, the output's name)."""
    modules = {path.split('/')[-1].removesuffix('.ainb'): nodes for path, nodes in game.graphs.items() if path.startswith('Logic/')}
    out = {}
    for path in game.rom.files:
        if not path.startswith('Banc/') or not path.endswith('.bcett.byml.zs'):
            continue
        for group in gamefiles.byml_read(game.rom.read(path)).get('AiGroups') or []:
            if group.get('Logic'):
                out.update(dict.fromkeys(Group(group, modules, game).signals()))
    return sorted(out)


class Group:
    """One logic group of the map: its module with the modules in it, each known by its path ("" for the outermost)."""
    def __init__(self, group, modules, game):
        self.number, self.game, self.found, self.seen = group['Hash'], game, set(), set()
        refs = [r for r in group.get('References') or [] if 'Path' in r]
        self.placed = {r['Path']: r['Reference'] for r in refs if 'Reference' in r}
        self.inner = {}
        for r in refs:
            if r['Id'] == 'AiGroup':
                where = r['Path'].rpartition('/')[0]
                self.inner[where.rpartition('/')[0], r['InstanceName']] = where
        self.modules, self.parts = modules, {}
        self.open(group['Logic'].split('/')[-1].removesuffix('.ain'), '', None)

    def open(self, module, where, user):   # user: (path, node) of the module it is a node of
        self.parts[where] = self.modules[module], user
        for i, node in enumerate(self.modules[module]):
            inner = self.inner_of(where, node)
            if inner is not None:
                self.open(node['name'], inner, (where, i))

    def inner_of(self, where, node):
        return self.inner.get((where, node['fixed'].get('InstanceName'))) if node['name'] in self.modules else None

    def signals(self):
        for where, (nodes, _) in self.parts.items():
            for i, node in enumerate(nodes):
                flag = node['inputs'].get('GameDataNameBool') or node['inputs'].get('GameDataName')
                if ('Set' in node['name'] and 'GameData' in node['name'] and isinstance(flag, str) and number(flag) in self.game.kept and
                        self.game.kind[number(flag)] == 'Bool' and not NOT_SHARED.match(flag)):
                    self.back(where, i)
        return self.found

    def back(self, where, i):   # what node i is told
        if (where, i) in self.seen:
            return
        self.seen.add((where, i))
        node = self.parts[where][0][i]
        for name, wires in node['inputs'].items():
            if isinstance(wires, list) and not (name in ALWAYS_THERE and node['name'].startswith('ActorLogic')):
                for wire in wires:
                    self.said_by(where, wire)

    def said_by(self, where, wire):
        nodes, user = self.parts[where]
        node = nodes[wire.node]
        if node['name'] == 'input':
            wires = user and self.parts[user[0]][0][user[1]]['inputs'].get(node['fixed']['Name'])
            for outer in wires if isinstance(wires, list) else []:
                self.said_by(user[0], outer)
            return
        inner, said = self.inner_of(where, node), node['outputs'][wire.output]
        if inner is not None:
            for k, end in enumerate(self.parts[inner][0]):
                if end['name'] == 'output' and end['fixed']['Name'] == said:
                    self.back(inner, k)
            return
        told = any(isinstance(v, list) for name, v in node['inputs'].items() if name not in ALWAYS_THERE)
        if told and said != 'Dead':   # a gate, a counter: it only passes on what it is told
            self.back(where, wire.node)
        elif said in SIGNALS and re.search(SIGNALS[said], node['name']):
            thing = node['inputs'].get('ActorName') if said == 'IsHit' else node['fixed'].get('InstanceName')
            if not isinstance(thing, str) or said == 'IsHit' and SOMEBODY.match(thing) or said == 'Dead' and not SCENERY.match(thing):
                return
            place = self.place_of(where, wire.node)
            if place:
                self.found.add((self.number, place, wire.node, said))

    def place_of(self, where, i):
        """The placement a node is found by: its own, that of the area it looks at, or that of a neighbour, an area if there is one."""
        nodes = self.parts[where][0]
        placed = [self.placed.get((where and where + '/') + n['fixed'].get('InstanceName', '')) for n in nodes]
        near = sorted((k for k in range(len(nodes)) if placed[k]),
                      key=lambda k: (k != i, i not in nodes[k]['feeds'], nodes[k]['name'] != 'ActorLogicAreaActor', k))
        return placed[near[0]] if near else None


def shrine_enemies(game):   # their placements
    out = set()
    for path in game.rom.files:
        if path.startswith('Banc/SmallDungeon/') and path.endswith('.bcett.byml.zs'):
            out |= {a['Hash'] for a in gamefiles.byml_read(game.rom.read(path)).get('Actors') or [] if a['Gyaml'].startswith('Enemy_')}
    return sorted(out)


# ---- writing them

def table(kind, name, items, form, per_line):
    items = [form(i) for i in items]
    lines = [', '.join(items[i:i + per_line]) for i in range(0, len(items), per_line)]
    return f'static const {kind} {name}[] = {{\n    ' + ',\n    '.join(lines) + ',\n};\n'


def write(game):
    lists, word = sort_flags(game), lambda v: f'0x{v:08x}'
    out = ['''// Written by tools/coop/progress_lists.py from the game's own files (1.4.3); change that. Flags, quests and values are the hashes
// of their names (game_flag_hash). Read by coop_progress.c and its parts; what the lists mean is at the top of the tool.
#pragma once
#include <stdint.h>
''']
    for title, flags in lists.items():
        out.append(table('uint32_t', 'kProgress' + title, sorted(flags), word, 10))
    for title in ('Shrines', 'Roots', 'Pairs', 'Crystals'):
        order = order_of(game, lists[title])
        out.append(f'// {", ".join(name for name, _ in order)}\n' + table('uint32_t', f'k{title}Order', [v for _, v in order], word, 10))
        if title == 'Crystals':
            out.append(f'enum {{ CRYSTALS_FROM = {[name for name, _ in order].index(CRYSTALS_FROM)} }};   // the first that is shared\n')
    steps, rows, own = [], [], []
    for flag, quest, values, games in quests(game):
        rows.append(f'{{{word(flag)}, {word(quest)}, {len(steps)}, {len(values)}}}')
        own += [f'{{{word(flag)}, {word(v)}}}' for v in values if v in games]
        steps += values
    out.append(table('uint32_t', 'kQuestSteps', steps, word, 10))
    out.append('// A quest: its flag, its name, where its steps begin and how many it has.\n' +
               table('struct { uint32_t flag, quest; uint16_t first, count; }', 'kQuests', rows, str, 4))
    out.append('// Steps that are a minigame of the player who plays it.\n' + table('struct { uint32_t flag, step; }', 'kOwnSteps', own, str, 4))
    hearts = [name_hash('HavePlayedEvent.' + n) for n in HEARTS]
    if set(hearts) - lists['Once']:
        raise SystemExit('a heart container event is not shared')
    out.append('// The events a heart container is picked up in.\n' + table('uint32_t', 'kHeartEvents', hearts, word, 10))
    out.append('// How many of an enemy kind fell.\n' +
               table('struct { uint32_t flag; const char *enemy; }', 'kKills', kills(game), lambda k: f'{{{word(k[0])}, "{k[1]}"}}', 3))
    bundles, unseen = pouch(game)
    out.append('// Items that stand for several of another one.\n' + table('struct { const char *bundle, *item; int n; }', 'kBundles', bundles,
                                                                          lambda b: f'{{"{b[0]}", "{b[1]}", {b[2]}}}', 2))
    out.append('// Key items without a place in the pouch: only their IsGet flag tells.\n' + table('char *const', 'kUnseenItems', unseen, lambda n: f'"{n}"', 6))
    out.append("// The chests with a Sage's Will, by their place.\n" + table('uint64_t', 'kWillChests', wills(game), lambda v: f'0x{v:016x}ull', 5))
    out.append('// What finishing a quest gives, for one that was finished without a word of it: i item, r rupees, p stable points.\n' +
               table('struct { uint32_t quest; char kind; const char *name; int n; }', 'kQuestRewards', rewards(game),
                     lambda r: f'{{{word(r[0])}, \'{r[1]}\', "{r[2]}", {r[3]}}}', 2))
    out.append('// Signals of the map that lead to a flag, by group.\n' +
               table('struct { uint64_t group, placement; uint32_t output; uint16_t node; }', 'kTriggers', triggers(game),
                     lambda t: f'{{0x{t[0]:016x}ull, 0x{t[1]:016x}ull, {word(name_hash(t[3]))}, {t[2]}}}', 2))
    out.append('// The enemies placed in shrines.\n' + table('uint64_t', 'kShrineEnemies', shrine_enemies(game), lambda v: f'0x{v:016x}ull', 5))
    return '\n'.join(out)


def main():
    game = Game(sys.argv[1])
    text = write(game)
    if '--check' in sys.argv:
        same = OUT.read_text(encoding='utf-8') == text
        print('coop_lists.h is up to date' if same else 'coop_lists.h differs from the game files')
        return 0 if same else 1
    OUT.write_text(text, encoding='utf-8', newline='\n')
    print(f'{OUT}: {len(text)} bytes')
    return 0


if __name__ == '__main__':
    sys.exit(main())
