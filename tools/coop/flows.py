"""The game's event flows (.bfevfl) and AI graphs (.ainb) as plain Python, as much of them as tools/coop/progress_lists.py asks
for. Both are read from their bytes; nothing is written."""
import struct
from typing import NamedTuple


# ---- event flows

class Flow:
    """events: per event a dict with kind (action, switch, fork, join, flow), actor, name, params, next (event numbers) and,
    of a switch, cases {value: event number}; entries: {name: event number}."""
    KINDS = ('action', 'switch', 'fork', 'join', 'flow')

    def __init__(self, data):
        self.data, self.events, self.entries = data, [], {}
        if data[:8] != b'BFEVFL\0\0':
            raise ValueError('not an event flow')
        charts, table = self.at('H', 0x20), self.at('Q', 0x28)
        for i in range(charts):
            self.chart(self.at('Q', table + 8 * i))

    def at(self, kind, where):
        return struct.unpack_from('<' + kind, self.data, where)[0]

    def text(self, where):
        return self.data[where + 2:where + 2 + self.at('H', where)].decode() if where else ''

    def params(self, where):
        if not where:
            return {}
        count, names = self.at('H', where + 2), self.at('Q', where + 8)
        return {self.text(self.at('Q', names + 8 + 16 * (i + 1) + 8)): self.value(self.at('Q', where + 16 + 8 * i)) for i in range(count)}

    def value(self, where):
        kind, count = self.data[where], self.at('H', where + 2)
        if kind == 1:
            return self.params(where)
        def one(i):
            if kind in (2, 7):
                return self.at('i', where + 16 + 4 * i)
            if kind in (3, 8):
                return self.at('I', where + 16 + 4 * i) != 0
            if kind in (4, 9):
                return self.at('f', where + 16 + 4 * i)
            return self.text(self.at('Q', where + 16 + 8 * i)) if kind in (0, 5, 10) else None
        return one(0) if count == 1 else [one(i) for i in range(count)]

    def chart(self, where):
        actors, _, _, events, entries = struct.unpack_from('<5H', self.data, where + 0x10)
        name, actor_at, event_at, entry_names, entry_at = struct.unpack_from('<5Q', self.data, where + 0x20)
        first = len(self.events)

        def called(actor, table, i):   # the actor's name, and that of its action or query
            place = actor_at + 0x38 * actor
            return self.text(self.at('Q', place)), self.text(self.at('Q', self.at('Q', place + table) + 8 * i))

        def follow(number):
            return [] if number == 0xFFFF else [first + number]
        for i in range(events):
            place = event_at + 0x28 * i
            kind = self.KINDS[self.data[place + 8]]
            a, b, c = struct.unpack_from('<3H', self.data, place + 10)
            event = {'kind': kind, 'actor': '', 'name': '', 'params': {}, 'next': [], 'cases': {}}
            if kind == 'action':
                event['actor'], event['name'] = called(b, 0x18, c)
                event['params'], event['next'] = self.params(self.at('Q', place + 16)), follow(a)
            elif kind == 'switch':
                event['actor'], event['name'] = called(b, 0x20, c)
                event['params'], cases = self.params(self.at('Q', place + 16)), self.at('Q', place + 24)
                event['cases'] = {self.at('i', cases + 8 * k): first + self.at('H', cases + 8 * k + 4) for k in range(a)}
                event['next'] = list(event['cases'].values())
            elif kind == 'fork':   # every branch, then its join
                event['next'] = [first + self.at('H', self.at('Q', place + 16) + 2 * k) for k in range(a)]
                event['join'] = first + b
            elif kind == 'join':
                event['next'] = follow(a)
            else:
                event['next'], event['params'] = follow(a), self.params(self.at('Q', place + 16))
                event['flow'], event['name'] = self.text(self.at('Q', place + 24)), self.text(self.at('Q', place + 32))
            self.events.append(event)
        for i in range(entries):
            number = self.at('H', entry_at + 0x20 * i + 0x1C)
            self.entries[self.text(self.at('Q', entry_names + 8 + 16 * (i + 1) + 8))] = first + number


# ---- AI graphs

class Wire(NamedTuple):
    """An input that another node gives."""
    node: int
    output: int


class Graph:
    """nodes: per node a dict with name, fixed {name: value}, inputs {name: value, or the Wires(node, output) of other nodes that
    give it}, outputs (names) and feeds: the sensors that look at this one's area. A graph used as a node
    of others takes and gives through its nodes "input" and "output". Whole and yes/no numbers, fractions and texts only."""
    IO, MANY, FIXED = 0x34, 0x38, 0x2C      # in the header: where the inputs and outputs are, the inputs with several wires, the fixed values

    def __init__(self, data):
        if data[:4] != b'AIB ':
            raise ValueError('not an AI graph')
        self.data, self.nodes = data, []
        self.pool = self.word(0x24)
        commands, count = self.word(0x0C), self.word(0x10)
        first, many = 0x74 + 0x18 * commands, self.word(self.MANY)

        def wires(source, param):
            if source >= 0:
                return [Wire(source, param)]
            return [Wire(*struct.unpack_from('<2H', data, many + 8 * (-100 - source + k))) for k in range(param)]
        fixed = struct.unpack_from('<6I', data, self.word(self.FIXED))
        places = struct.unpack_from('<12I', data, self.word(self.IO))
        for i in range(count):
            node = first + 0x3C * i
            body = self.word(node + 0x14)
            kind = struct.unpack_from('<H', data, node)[0] // 100
            out = {'name': self.text(self.word(node + 8)) or {1: 'input', 2: 'output'}.get(kind, ''), 'fixed': {}, 'inputs': {}, 'outputs': [],
                   'feeds': []}
            for k in range(data[body + 0x91], data[body + 0x91] + data[body + 0x90]):
                to, what = struct.unpack_from('<2I', data, self.word(body + 0xA4 + 4 * k))
                if self.text(what) == 'SensorHitInfo':
                    out['feeds'].append(to)
            for kind in range(4):   # whole, yes/no, fraction, text
                start, n = struct.unpack_from('<2I', data, body + 8 * kind)
                for k in range(start, start + n):
                    name, _, value = struct.unpack_from('<3I', data, fixed[kind] + 12 * k)
                    out['fixed'][self.text(name)] = self.value(kind, value)
                start, n, gives, given = struct.unpack_from('<4I', data, body + 0x30 + 16 * kind)
                for k in range(start, start + n):
                    name, source, param, _, value = struct.unpack_from('<Ihh2I', data, places[2 * kind] + 16 * k)
                    out['inputs'][self.text(name)] = self.value(kind, value) if source == -1 else wires(source, param)
                out['outputs'] += [self.text(self.word(places[2 * kind + 1] + 4 * k) & 0x7FFFFFFF) for k in range(gives, gives + given)]
            self.nodes.append(out)

    def word(self, at):
        return struct.unpack_from('<I', self.data, at)[0]

    def text(self, at):
        at += self.pool
        return self.data[at:self.data.index(0, at)].decode()

    def value(self, kind, word):
        return (struct.unpack('<i', struct.pack('<I', word))[0] if kind == 0 else word != 0 if kind == 1 else
                struct.unpack('<f', struct.pack('<I', word))[0] if kind == 2 else self.text(word))
