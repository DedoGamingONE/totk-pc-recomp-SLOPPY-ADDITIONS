"""Faster quick menus (totk.ini fast_quick_menu): edits to the game's own Sequence AI modules, made in place.

The idea comes from the GameBanana mod "Faster Quick Menu" by Catzy123. We studied what it changes and redo those
changes on the player's own files, so none of the mod's files ship. The quick menus (weapon, bow, shield, material
and the ability wheel) then open and close about as quickly as Breath of the Wild's:

- Open (Sequence/Before{Weapon,Bow,Shield,Material}Shortcut.module.ainb): SeqOneShotOpenScreen opens ShortCut_00
  with Option = Direct (game::ui::ScreenOpenOption 2) instead of FromCurrent (1), which skips the opening animation.
  (0 is FromStart; vanilla files use all three.)
- Start (Sequence/ShortCutPauseOn.module.ainb): the menu's body (the Element_ModuleIF_Child node, where the calling
  menu's own module runs) starts in the step that pauses the game and captures the background, instead of the step
  after it.
- Close ({Weapon,Bow,Shield,Material,SpecialPower}Shortcut.module.ainb): when the d-pad is released, the game first
  ran SeqOneShotDoShortCutOutBefore, then waited for WaitEquip.module and SeqExecuteWaitShortCutDecide together. Now
  only the first step is sequential: the decide wait runs beside it, and the equip wait is dropped. The menu closes
  without waiting for the equip to finish.

Every edit keeps the file's size, so the resource size table needs no change. A Simultaneous or Sequential node keeps
its plug slots, and a slot is re-aimed at another node (an s32 in the child plug), or a slot count drops:
- Close: the release Sequential S keeps only its first child. The Simultaneous P above it points at the decide
  Simultaneous D instead of S, and D's first slot (WaitEquip) points at S. P {D {S, decide}} runs S and the decide
  wait side by side, as P {S, D {decide}} would.
- Start: the pause Sequential runs [open BG, X, layer off], where X = {capture, GamePauseOn, Y} and Y = {PreGamePause
  off, the menu's body}. Before, the third step was {layer off, menu body}. The steps run in the same order as
  [open BG, {capture, GamePauseOn, PreGamePause off, menu body}, {layer off}].
Each file's SHA-256 is checked first, and each re-aimed slot is checked to be the only reference to its plug.

AINB 0x407 layout used here (our own reading of the format). The header is magic "AIB " and version u32, then u32
fields: the command count at 0x0c, the node count at 0x10, the string pool at 0x24, the input/output parameter section
at 0x34. The commands (24 bytes each) start at 0x74, and the nodes (60 bytes each) follow them. A node has its name
(a string pool offset) at +0x08 and its parameter block at +0x14. A parameter block has 6 property ranges (u32 first,
u32 count) and 6 input/output ranges (u32 first input, count, first output, count; type 0 is Int), then 10 plug infos
(u8 count, u8 first index) and a u32 array of plug offsets after those infos. Plug type 2 is a child, and a child plug
of a Sequential or Simultaneous node starts with the s32 index of the node it runs. The parameter section starts with
6 pairs of u32 (input array offset, output array offset). An Int input is 16 bytes: name, source node and output
(s16 each), flags, default s32. The files' enum-resolve tables are empty: the game::ui::ScreenOpenOption and
FromCurrent strings in the pool are leftovers, and Option holds the number itself.
"""
import hashlib
import struct

NODE_SIZE, COMMAND_SIZE, NODES_AT = 60, 24, 0x74
PLUG_INFO_AT = 6 * 8 + 6 * 16   # after the property and input/output ranges of a parameter block
CHILD = 2
FROM_CURRENT, DIRECT = 1, 2   # game::ui::ScreenOpenOption

# Each edit names the vanilla state it expects, so a file that differs stops the run instead of being misedited:
# ('child', node, slot, old node, new node), ('count', node, old count, new count),
# ('int', node, node name, input name, old value, new value).
def _close(seq, sim, decide, wait_equip):
    return [('child', sim, 0, seq, decide), ('child', decide, 0, wait_equip, seq), ('count', seq, 2, 1)]

_OPEN = [('int', 2, 'SeqOneShotOpenScreen', 'Option', FROM_CURRENT, DIRECT)]
EDITS = {   # identical in 1.2.1 and 1.4.3
    'Sequence/BeforeWeaponShortcut.module.ainb':
        ('07ed356339aac88f524cfe6366b63f549e60c8015d8cab27faca4c97f7bf5d6f', _OPEN),
    'Sequence/BeforeBowShortcut.module.ainb': ('f279b07b6b154a7ed128c97a813a126176eb4543bc404384a2cff831956305cd', _OPEN),
    'Sequence/BeforeShieldShortcut.module.ainb': ('1354ef108e7f3ed8826c5733f1d5e7c5951cc66c89435b85fa0dff8f1c150cf6', _OPEN),
    'Sequence/BeforeMaterialShortcut.module.ainb': ('00cb7f6e71d1cea54cdba65949a88ac4ed2a866ea32d9684df45dac7c67de1db', _OPEN),
    'Sequence/ShortCutPauseOn.module.ainb':
        ('23fc8d1222599e208727366cb5d9df7e5bd643328931a10ebae05d899611f43d', [('child', 0, 2, 6, 3), ('child', 7, 2, 9, 6), ('child', 6, 0, 3, 9)]),
    'Sequence/WeaponShortcut.module.ainb': ('399f42a035dcb0b997a5bfe401e896b2d9768012c0e367ff6ae733edcc356ec1', _close(seq=5, sim=8, decide=13, wait_equip=7)),
    'Sequence/ShieldShortcut.module.ainb': ('c10a6ccdb9b56f3ef9e40a29043c8bd0791c194830c5a572240aa3b77c37b424', _close(seq=5, sim=8, decide=13, wait_equip=7)),
    'Sequence/MaterialShortcut.module.ainb': ('647707b1b35569a260f1538ea70ad77d6c4474796ddcd18ef6c7cab80dcf7f0a', _close(seq=5, sim=8, decide=13, wait_equip=7)),
    'Sequence/BowShortcut.module.ainb': ('1036d2f702bc57da22fcb6175a15a877ffb928710d43b921b83954f484c9bb5c', _close(seq=6, sim=10, decide=15, wait_equip=8)),
    'Sequence/SpecialPowerShortcut.module.ainb': ('d8d8f0c74faccc34b9a3a452a8dc7bd5a9070a8df85217ebaa14b56cd38416af', _close(seq=10, sim=8, decide=14, wait_equip=12)),
}


class Ainb:
    def __init__(self, data):
        self.b = bytearray(data)
        assert self.b[:4] == b'AIB ' and self.u32(4) == 0x407, 'not an AINB 0x407 file'
        self.commands, self.nodes = self.u32(0x0c), self.u32(0x10)
        self.pool = self.u32(0x24)

    def u32(self, at): return struct.unpack_from('<I', self.b, at)[0]
    def s32(self, at): return struct.unpack_from('<i', self.b, at)[0]

    def string(self, offset):
        at = self.pool + offset
        return self.b[at:self.b.index(0, at)].decode()

    def node_at(self, index):
        assert 0 <= index < self.nodes, index
        at = NODES_AT + self.commands * COMMAND_SIZE + index * NODE_SIZE
        assert struct.unpack_from('<h', self.b, at + 2)[0] == index, f'node {index} is not where expected'
        return at

    def plugs(self, index, kind):
        """The file offsets of node index's plug infos entry for kind and of its plugs."""
        block = self.u32(self.node_at(index) + 0x14)
        info = block + PLUG_INFO_AT + kind * 2
        count, first = self.b[info], self.b[info + 1]
        table = block + PLUG_INFO_AT + 10 * 2 + first * 4
        return info, [self.u32(table + i * 4) for i in range(count)]

    def all_plug_offsets(self):
        return [p for n in range(self.nodes) for kind in range(10) for p in self.plugs(n, kind)[1]]

    def children(self, index):
        return [self.s32(p) for p in self.plugs(index, CHILD)[1]]

    def node_name(self, index):
        return self.string(self.u32(self.node_at(index) + 8))

    def int_input(self, index, name):
        """The file offset of the default value of node index's Int input called name."""
        block = self.u32(self.node_at(index) + 0x14)
        first, count = struct.unpack_from('<2I', self.b, block + 6 * 8)
        inputs = self.u32(self.u32(0x34))   # the Int (type 0) input array
        hits = [inputs + i * 16 for i in range(first, first + count) if self.string(self.u32(inputs + i * 16)) == name]
        assert len(hits) == 1, (index, name, len(hits))
        return hits[0] + 12


def edit(path, data):
    """The edited file for RomFS path, or SystemExit when data is not the vanilla file the edits were made for."""
    sha, edits = EDITS[path]
    digest = hashlib.sha256(data).hexdigest()
    if digest != sha:
        raise SystemExit(f'{path}: not the vanilla file (SHA-256 {digest}); fast_quick_menu leaves it out')
    f = Ainb(data)
    shared = f.all_plug_offsets()
    for e in edits:
        if e[0] == 'child':
            _, node, slot, old, new = e
            plug = f.plugs(node, CHILD)[1][slot]
            assert f.s32(plug) == old, (path, node, slot, f.s32(plug))
            assert shared.count(plug) == 1, (path, node, slot, 'plug shared with another node')
            struct.pack_into('<i', f.b, plug, new)
        elif e[0] == 'count':
            _, node, old, new = e
            info, offsets = f.plugs(node, CHILD)
            assert len(offsets) == old and new < old, (path, node, len(offsets))
            f.b[info] = new
        elif e[0] == 'int':
            _, node, node_name, name, old, new = e
            assert f.node_name(node) == node_name, (path, node, f.node_name(node))
            at = f.int_input(node, name)
            assert f.s32(at) == old, (path, node, name, f.s32(at))
            struct.pack_into('<i', f.b, at, new)
    out = bytes(f.b)
    assert len(out) == len(data)
    return out

