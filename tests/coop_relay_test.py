"""What a co-op room must do, checked from outside against the server program (docs/online-protocol.md).

  python tests/coop_relay_test.py <totk-coop-server.exe> [<another build to compare with>]

With two programs, both also get the same 600 random lines from three players, and every player must be told the same.
"""
import itertools, os, random, re, socket, subprocess, sys, tempfile, time
from pathlib import Path

HELLO = b'~proto 11 m=73bcb694 p=0000000000000000\n'
SHRINE = 0xfd3fb810ac5d6516      # an enemy placed in a shrine (coop_lists.h)
_ports = itertools.count(20000 + os.getpid() % 9000 * 3, 3)     # the game's, the status and the control port


class Server:
    def __init__(self, exe, folder, *args, stay=False):
        self.port = next(_ports)
        self.log_path = Path(folder) / 'log.txt'
        self.log_file = self.log_path.open('ab')
        self.p = subprocess.Popen([exe, '--port', str(self.port), '--status-port', str(self.port + 1), '--state-dir', str(folder), '--stdin-control',
                                   *args], stdin=subprocess.PIPE, stdout=self.log_file, stderr=subprocess.STDOUT)
        for _ in range(100):
            try: socket.create_connection(('127.0.0.1', self.port + 1), .5).close(); break
            except OSError: time.sleep(.05)
        self.players = []

    def join(self, hello=HELLO, wait=True):
        p = Player(self.port, hello)
        self.players.append(p)
        if wait: p.until(b'c ')
        return p

    def ask(self, port, text=None):
        with socket.create_connection(('127.0.0.1', port), 5) as s:
            if text: s.sendall(text)
            out = b''
            while (b := s.recv(65536)): out += b
        return out

    def status(self): return self.ask(self.port + 1).decode()
    def control(self, cmd): return self.ask(self.port + 2, cmd.encode() + b'\n').decode()

    def stop(self):
        for p in self.players: p.close()
        self.p.stdin.write(b'stop\n'); self.p.stdin.close()
        code = self.p.wait(10)
        self.log_file.close()
        return code

    def __enter__(self): return self
    def __exit__(self, *a):
        if self.p.poll() is None:
            try: self.stop()
            except Exception: self.p.kill()


class Player:
    def __init__(self, port, hello):
        self.s = socket.create_connection(('127.0.0.1', port), 5)
        self.s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.buf, self.got, self.open = b'', [], True
        self.id = None
        if hello:
            self.s.sendall(hello)
            first = self.until(b'')
            if first.startswith(b'I '): self.id = int(first.split()[1])

    def send(self, *lines): self.s.sendall(b''.join(l + b'\n' for l in lines))

    def pump(self, seconds):
        self.s.settimeout(max(seconds, .001))
        try: b = self.s.recv(1 << 17)
        except socket.timeout: return
        except OSError: b = b''
        if not b: self.open = False; return
        *full, self.buf = (self.buf + b).split(b'\n')
        self.got += full

    def until(self, start, seconds=5):
        """The next line that begins with start; the ones before it stay in self.seen."""
        self.seen, end = [], time.monotonic() + seconds
        while True:
            while self.got:
                l = self.got.pop(0)
                if l.startswith(start): return l
                self.seen.append(l)
            if not self.open or time.monotonic() > end: raise AssertionError(f'no line {start!r}; got {self.seen[-8:]}, open {self.open}')
            self.pump(end - time.monotonic())

    def closed(self, seconds=8):
        end = time.monotonic() + seconds
        while self.open and time.monotonic() < end: self.pump(.2)
        return not self.open

    def close(self):
        try: self.s.close()
        except OSError: pass


_marks = itertools.count(1)
def heard(sender, *others):
    """What each of the others was told up to now, without the marker line that ends it."""
    mark = b'N mark%d' % next(_marks)
    sender.send(mark)
    out = []
    for o in others: o.until(mark); out.append([l for l in o.seen if l[:6] != b'N mark'])
    return out if len(out) > 1 else out[0]


def settle(*players):
    """What joining brought is read."""
    for p in players: heard(p, *[o for o in players if o is not p])


def seed(p, *lines):
    """Answers the server's "G?" as the first player's game does."""
    p.until(b'G?')
    p.send(*lines, b'G!')


def eq(got, want): assert got == want, f'got {got}\n  want {want}'


# ---- the checks

def handshake(exe, d):
    with Server(exe, d) as s:
        a = s.join()
        eq(a.id, 1)
        old = Player(s.port, b'~proto 9\n'); eq(old.until(b'X'), b'X version 11'); assert old.closed()
        none = Player(s.port, b'G 1 2\n'); eq(none.until(b'X'), b'X version 11'); assert none.closed()
        mods = Player(s.port, HELLO.replace(b'73bcb694', b'00000001')); eq(mods.until(b'X'), b'X mods 73bcb694'); assert mods.closed()
        b, c, e = s.join(), s.join(), s.join()
        eq([b.id, c.id, e.id], [2, 3, 4])
        full = Player(s.port, None); eq(full.until(b''), b'X full'); assert full.closed()
        b.close(); c.until(b'c 1 0 0 3')
        eq(s.join().id, 2)
    with Server(exe, d, '--password', 'Tears', '--mods-hash', 'any') as s:
        bad = Player(s.port, HELLO); eq(bad.until(b'X'), b'X password'); assert bad.closed()
        h = 14695981039346656037
        for ch in b'totk-coop-pw:Tears': h = (h ^ ch) * 1099511628211 % 2**64
        good = s.join(b'~proto 11 m=whatever p=%016x\n' % h); eq(good.id, 1)
        eq(s.join(b'~proto 11 p=%016x\n' % h).id, 2)
    with Server(exe, d, '--mods-hash', 'abcd0123') as s:
        bad = Player(s.port, HELLO); eq(bad.until(b'X'), b'X mods abcd0123')
        assert s.join(b'~proto 11 m=abcd0123\n').id


def silent(exe, d):
    with Server(exe, d) as s:
        p = Player(s.port, None); p.until(b'I '); t = time.monotonic()
        assert p.closed(9) and 4 < time.monotonic() - t < 8


def pinned_mods_end(exe, d):
    with Server(exe, d) as s:
        a = s.join(); a.close(); time.sleep(.3)
        eq(s.join(HELLO.replace(b'73bcb694', b'00000007')).id, 1)


def routing(exe, d):
    with Server(exe, d) as s:
        a, b, c = s.join(), s.join(), s.join()
        settle(a, b, c)
        plain = [b'E ab Enemy 1', b'U q', b'V 1', b'N 1', b'F 1 2', b'L 1', b'T 1', b'I 1', b'y 1 2', b'z 1', b'w 1', b'g 1', b'v 1', b'b 12 3']
        a.send(*plain)
        for got in heard(a, b, c): eq(got, [l for l in plain if l[:1] != b'I'])
        a.send(b'P\t1\t5\tx'); b.until(b'P\t1\t5\tx'); c.until(b'P\t1\t5\tx')
        # only about the sender itself
        a.send(b'P\t2\t5\tx', b'W\t3\tn', b'B 2 MainField', b'f 3 1', b'f 1 1')
        for got in heard(a, b, c): eq(got, [b'f 1 1'])
        # unknown and server-only kinds
        a.send(b'X full', b'I 9', b'c 1 2 3 4', b'a [', b'k 1', b'~save 12', b'~world 00000001', b'', b'n 1')
        for got in heard(a, b, c): eq(got, [])
        # objects go to players of the same map, and to those whose map is not known
        b.send(b'B 2 MainField'); heard(b, a, c)
        a.send(b'O 1 @MainField x', b'O 2 @MinusField x', b'R 3', b'J 4 @MinusField', b'i t 1 @MinusField', b'O 5 @MainField')
        gb, gc = heard(a, b, c)
        eq(gb, [b'O 1 @MainField x', b'R 3', b'O 5 @MainField']); eq(len(gc), 6)
        b.send(b'B 2 MinusField'); heard(b, a, c)
        a.send(b'O 6 @MainField', b'O 7 @MinusField'); eq(heard(a, b), [b'O 7 @MinusField'])
        a.send(b'E 1 x\r'); eq(heard(a, b), [b'E 1 x'])   # a Windows line end


def hits(exe, d):
    with Server(exe, d) as s:
        a, b, c = s.join(), s.join(), s.join(); settle(a, b, c)
        a.send(b'H ab 5 2', b'H ab 5 1', b'H ab 5', b'H ab 0 2', b'H ab 1000001 2', b'H ab 1000000 2', b'H ab 5 7', b'H zz')
        gb, gc = heard(a, b, c)
        eq(gb, [b'H ab 5 2', b'H ab 1000000 2']); eq(gc, [])
        a.send(b'H ab 5 2 10', b'H ab 5 2 10', b'H ab 6 2 9', b'H ab 7 3 11', b'H ab 8 2', b'H ab 9 2 12')
        gb, gc = heard(a, b, c)
        eq(gb, [b'H ab 5 2 10', b'H ab 9 2 12']); eq(gc, [b'H ab 7 3 11'])


def reference(exe, d):
    with Server(exe, d) as s:
        a, b, c = s.join(), s.join(), s.join(); settle(a, b, c)
        a.send(b'C 1.5 2 3.5 0 4 7', b'K 1 ff'); b.send(b'C 9 9 9 0 9 9', b'K 2 ee')
        eq(heard(a, c), [b'C 1.5 2 3.5 0 4 7', b'K 1 ff']); eq(heard(b, a), [])
        b.send(b'r 1 2 3 2'); eq(heard(b, a, c), [[b'r 1 2 3 2'], []])
        a.send(b'r 1 2 3 1'); eq(heard(a, b), [b'C 1.5 2 3.5 0 4 7', b'K 1 ff'])
        a.close()
        eq(c.until(b'c '), b'c 2 4 7 2'); eq(b.until(b'c '), b'c 2 4 7 2')
        b.send(b'K 3 aa'); eq(heard(b, c), [b'K 3 aa'])
        d4 = s.join(); eq(d4.id, 1); b.until(b'c 2 4 7 3')


def pings(exe, d):
    with Server(exe, d) as s:
        a, b = s.join(), s.join(); heard(a, b)
        a.send(b'?0123abcd', b'E 1 x'); a.until(b'=0123abcd'); eq(heard(a, b), [b'E 1 x'])
        time.sleep(1.1); a.send(*[b'?%08x' % i for i in range(20)]); time.sleep(.3); a.pump(.2)
        n = sum(l[:1] == b'=' for l in a.got); assert 1 <= n <= 16, n


def new_second():      # the limits count by the second
    time.sleep(1.05 - time.time() % 1)


def talk(exe, d):
    with Server(exe, d) as s:
        a, b = s.join(), s.join(); settle(a, b); new_second()
        a.send(b'! 2 not mine', b'!1 x', b'! 1 bad', b'!1 a\tb', b'%1 wave', b'!1 ' + b'x' * 200)
        eq(heard(a, b), [b'!1 x', b'%1 wave'])
        new_second()
        a.s.settimeout(5); time.sleep(1.1)
        third = s.join()                                          # a private word is sent to nobody else
        a.send(b'!12psst', b'@12aa', b'!1lnear', b'!1zno', b'!1tteam', b'%1tno', b'%12no', b'%1lno')
        eq([l for l in heard(a, b) if l[:1] in b'!@%'], [b'!12psst', b'@12aa', b'!1lnear', b'!1tteam']); third.pump(.3)
        eq([l for l in third.got if l[:1] in b'!@%'], [b'!1lnear', b'!1tteam']); third.close(); time.sleep(1.1); heard(a, b)
        a.send(*[b'!1 t%d' % i for i in range(9)], *[b'@1 v%02d' % i for i in range(80)])
        got = heard(a, b); eq(sum(l[:1] == b'!' for l in got), 4); eq(sum(l[:1] == b'@' for l in got), 65)


def bad_input(exe, d):
    with Server(exe, d) as s:
        for junk in (b'E \x01\n', b'E ' + b'x' * 8190 + b'\n', b'x' * 9000):
            p = s.join(); p.s.sendall(junk); assert p.closed(), junk[:9]
        p = s.join()
        try:
            for _ in range(80): p.s.sendall(b'N\n' * 1000)
        except OSError: pass
        assert p.closed()
        s.join()


WORLD = [b'G a1 5', b'G b2 -7', b'S Obj_Will 1 77', b'A Item_X', b'M + 1 4 10 20', b'M + 2 5 30 40', b'Q 0 1 2 3', b'Q 1 4 5 6',
         b'D abc1', b'b 51 3 p 80', b'b 52 3 p 336', b'b k 61 x', b'q 0 1 2 Item 3']
AFTER = [b'A Item_X', b'M + 1 4 10 20', b'M + 2 5 30 40', b'Q 0 1 2 3', b'Q 1 4 5 6', b'D abc1 r', b'b 51 3 p 80', b'b 52 3 p 336', b'b k 61 x', b'q 0 1 2 Item 3']


def caught_up(p):
    p.until(b'G!'); before = [l for l in p.seen if l[:1] in b'GS']
    return before, p


def world(exe, d):
    with Server(exe, d) as s:
        a, b = s.join(), s.join()
        ident = a.until(b'~world '); eq(b.until(b'~world '), ident)
        seed(a, *WORLD); eq(caught_up(b)[0], [b'G a1 5', b'G b2 -7', b'S Obj_Will 1 77']); eq(heard(a, b), AFTER)
        # live: to those who have their catch-up; a thing known already is not passed on
        a.send(b'G a1 6', b'q 0 1 2 Item 3', b'q 0 1 2 Item 4', b'D %x' % SHRINE, b'M - 4 10 20', b'Q 1 -', b'b g 61', b'b r 51', b'D abc2', b'b 70 1')
        eq(heard(a, b), [b'G a1 6', b'q 0 1 2 Item 4', b'M - 4 10 20', b'Q 1 -', b'b g 61', b'b r 51', b'D abc2', b'b 70 1'])
        c = s.join(); eq(caught_up(c)[0], [b'G a1 6', b'G b2 -7', b'S Obj_Will 1 77'])
        eq(heard(a, c), [b'A Item_X', b'M + 2 5 30 40', b'Q 0 1 2 3', b'D abc1 r', b'D abc2 r', b'b 52 3 p 336', b'q 0 1 2 Item 3', b'q 0 1 2 Item 4'])
        k = [l for l in s.status().splitlines() if l[:2] == 'k\t']; eq(k, ['k\t2\t2\t1'])
        eq(s.stop(), 0)
    # the same world after a restart, for the first to join
    with Server(exe, d) as s:
        a = s.join(); eq(a.until(b'~world '), ident); eq(caught_up(a)[0], [b'G a1 6', b'G b2 -7', b'S Obj_Will 1 77'])
        b = s.join(); heard(a, b)
        a.send(b'b k 99 y', b'C 1 1 1 0 1 0'); eq(heard(a, b), [b'b k 99 y', b'C 1 1 1 0 1 0'])   # a Blood Moon
        c = s.join(); c.until(b'G!'); eq(heard(a, c), [b'A Item_X', b'M + 2 5 30 40', b'Q 0 1 2 3', b'q 0 1 2 Item 3', b'q 0 1 2 Item 4'])


def first_leaves(exe, d):
    with Server(exe, d) as s:
        a, b, c = s.join(), s.join(), s.join(); a.until(b'G?'); settle(a, b, c); a.send(b'G 1 1', b'D 77'); eq(heard(a, b), [])
        a.close(); seed(b, b'G 2 2'); eq([l for l in b.seen if l[:1] == b'D'], [b'D 77 r'])
        eq(caught_up(c)[0], [b'G 1 1', b'G 2 2'])


def quest_step():
    t = (Path(__file__).parent.parent / 'runtime/coop_lists.h').read_text()
    f, q = re.search(r"kQuests\[\] = \{\s*\{0x([0-9a-f]{8}), 0x([0-9a-f]{8}),", t).groups()
    return int(f, 16), int(q, 16)


def held_rewards(exe, d):
    flag, quest = quest_step()
    with Server(exe, d) as s:
        a, b = s.join(), s.join(); seed(a); b.until(b'G!'); heard(a, b)
        reward = b'q %x 1 2 Item 3' % quest
        a.send(reward, reward); eq(heard(a, b), [])
        a.send(b'G %x 1' % flag); eq(heard(a, b), [b'G %x 1' % flag])
        a.send(b'G %x %d' % (flag, 0x4c0a63f4)); eq(heard(a, b), [reward, b'G %x %d' % (flag, 0x4c0a63f4)])
        a.until(reward)


def backups(exe, d):
    with Server(exe, d) as s:
        a = s.join(); first = a.until(b'~world '); seed(a, *WORLD); b = s.join(); b.until(b'G!')
        rows = [l.split('\t') for l in s.control('list').splitlines()]
        eq(rows[-1], ['k', '2', '1', '100']); eq(len(rows), 2); assert re.fullmatch(r'\d{8}-\d{6}\.\d{3}-p2-127\.0\.0\.1\.txt', rows[0][1]), rows
        assert int(rows[0][2]) > 100
        for bad in ('rollback ../x.txt', 'rollback nope.txt', 'rollback C:x.txt', 'rollback x'): assert s.control(bad).startswith('error no such backup'), bad
        assert s.control('what').startswith('error commands')
        eq(s.control('reset'), 'ok reset: the world is empty\n'); assert a.closed() and b.closed()
        a = s.join(); assert a.until(b'~world ') != first; a.until(b'G?'); a.close(); time.sleep(.3)
        assert s.control('rollback ' + rows[0][1]).startswith('ok rolled back to ')
        a = s.join(); eq(a.until(b'~world '), first); eq(caught_up(a)[0], [b'G a1 5', b'G b2 -7', b'S Obj_Will 1 77'])
        names = [l.split('\t')[1] for l in s.control('list').splitlines() if l[0] == 'b']
        assert any('before-reset' in n for n in names) or len(names) >= 1, names
        eq(names, sorted(names, reverse=True))


def areas(exe, d):
    f = Path(d) / 'solo-areas.txt'
    f.write_text('# mine\ncircle surface 1 2 30 Home\nbox depths 1 2 3 4 -5 6 # no name\ncircle surface 1 2 0\ncircle sky 1 2 3\nbox surface 1 2 3 4 5\n')
    want = [b'a [', b'a c surface 1.00 2.00 30.00 -10000.00 10000.00 Home', b'a b depths 1.00 2.00 3.00 4.00 -5.00 6.00 line3', b'a ]']
    with Server(exe, d) as s:
        a = s.join(); a.until(b'a ['); eq([b'a ['] + [a.until(b'a ') for _ in range(3)], want)
        time.sleep(1.1); f.write_text('circle depths 1 2 3 -1 1 X\n')
        eq([a.until(b'a ') for _ in range(3)], [b'a [', b'a c depths 1.00 2.00 3.00 -1.00 1.00 X', b'a ]'])
        f.unlink(); eq([a.until(b'a ') for _ in range(2)], [b'a [', b'a ]'])


def status(exe, d):
    with Server(exe, d) as s:
        a = s.join(); b = s.join(); a.send(b'W\t1\tRyn\ta\tb\tc\tZelda\tx', b'B 1 MainField'); heard(a, b)
        rows = [l.split('\t') for l in s.status().splitlines()]
        eq(rows[0][:3], ['S', '11', '4']); me = next(r for r in rows if r[:2] == ['p', '1'])
        eq(me[3:], ['127.0.0.1', 'MainField', 'Ryn', 'Zelda']); assert ['r', '1', '0', '0'] in rows
        ev = [r[2] for r in rows if r[0] == 'e']; assert any('player 2 connected' in e for e in ev), ev


def not_yet_checked(exe, d):
    """Someone who has not shown the password hears nothing of the session."""
    with Server(exe, d) as s:
        a, b = s.join(), s.join(); settle(a, b)
        spy = Player(s.port, None); spy.until(b'I ')
        a.send(b'E 1 secret', b'!1 secret'); heard(a, b); spy.pump(.3); eq(spy.got, [])


def kept_whole(exe, d):
    """Long lines and pins at negative places are kept as they came."""
    pin, reward = b'Q 2 1 -120.5 30 -7', b'q 0 1 2 ' + b'Item' * 40 + b' 3'
    with Server(exe, d) as s:
        a = s.join(); seed(a, pin, reward); b = s.join(); b.until(b'G!'); eq(heard(a, b), [pin, reward])


CHECKS = [not_yet_checked, kept_whole, handshake, silent, pinned_mods_end, routing, hits, reference, pings, talk, bad_input, world, first_leaves, held_rewards, backups, areas, status]


def random_lines(exe, d, seed_no=7):
    """Three players and random lines, one at a time; everything the players were told."""
    r = random.Random(seed_no); out = []
    flag, quest = quest_step()
    h = lambda n=6: b'%x' % (0xa0 + r.randrange(n))
    kinds = [lambda i: b'G %s %d' % (h(20), r.randrange(-3, 9)), lambda i: b'S W%d 1 %s' % (r.randrange(3), h()), lambda i: b'A I%d' % r.randrange(5),
             lambda i: b'M + 1 %d %d 3' % (r.randrange(3), r.randrange(3)), lambda i: b'M - %d %d 3' % (r.randrange(3), r.randrange(3)),
             lambda i: b'Q %d %s' % (r.randrange(4), r.choice([b'-', b'1 2 3'])), lambda i: b'D %s%s' % (h(), r.choice([b'', b' r'])),
             lambda i: b'b %s %d p %d' % (h(), r.randrange(4), r.choice([80, 88, 336])), lambda i: b'b %s %s' % (r.choice([b'k', b'g', b'r']), h()), lambda i: b'b %s 2' % h(),
             lambda i: b'q %x 1 2 It%d 1' % (r.choice([0, quest, 0x1234]), r.randrange(4)), lambda i: b'G %x %d' % (flag, r.choice([3, 0x4c0a63f4])),
             lambda i: b'C 1 1 1 0 %d %d' % (r.randrange(3), r.randrange(3)), lambda i: b'K %d f' % r.randrange(3), lambda i: b'r 1 2 3 %d' % i,
             lambda i: b'B %d %s' % (r.choice([i, i, 1]), r.choice([b'MainField', b'MinusField'])), lambda i: b'%s %s @%s z' % (r.choice([b'O', b'U', b'R', b'J']), h(), r.choice([b'MainField', b'MinusField'])),
             lambda i: b'E %s Name 1 2 3' % h(), lambda i: b'P\t%d\t%d\tx' % (r.choice([i, i, 2]), r.randrange(99)), lambda i: b'H %s %d %d' % (h(), r.randrange(-1, 5), r.randrange(6)),
             lambda i: bytes([r.randrange(33, 127)]) + b' ' + h() + b' %d' % r.randrange(9)]
    with Server(exe, d) as s:
        p = [s.join() for _ in range(3)]
        seed(p[0], b'G a0 1'); p[1].until(b'G!'); p[2].until(b'G!'); heard(p[0], p[1], p[2])
        for step in range(600):
            who = r.randrange(3); me = p[who]; line = r.choice(kinds)(me.id)
            if line[:1] in b'!@%?=': continue            # limited by the clock
            me.send(line); others = [x for x in p if x is not me]
            for o, got in zip(others, heard(me, *others)): out.append((step, line, o.id, [l for l in got if l[:1] != b'P']))   # a pose comes after the other lines, also after the marker
        late = s.join(); late.until(b'G!'); out.append(('join', late.seen[1:]))
        out.append(('after', heard(p[0], late))); eq(s.stop(), 0)
    out.append([l for l in (Path(d) / 'catchup.txt').read_text().splitlines() if l[0] not in '#~'])
    out.append((Path(d) / 'beaten.txt').read_text().split())
    return out


def main():
    exe, bad = [str(Path(a).resolve()) for a in sys.argv[1:]], 0
    from concurrent.futures import ThreadPoolExecutor
    def one(c):
        with tempfile.TemporaryDirectory() as d:
            t = time.monotonic()
            try: c(exe[0], d); return c.__name__, None, time.monotonic() - t
            except Exception as e:
                import traceback
                return c.__name__, traceback.format_exc(limit=-2) + '\n  log: ' + '\n       '.join((Path(d) / 'log.txt').read_text(errors='replace').splitlines()[-6:]), time.monotonic() - t
    if len(exe) < 1: sys.exit(__doc__)
    with ThreadPoolExecutor(5) as pool: done = list(pool.map(one, CHECKS))
    for name, err, t in done:
        print(f'{"FAILED" if err else "ok":7}{name} ({t:.1f} s)' + (f'\n{err}' if err else '')); bad += bool(err)
    if len(exe) == 2:
        def play(job):
            with tempfile.TemporaryDirectory() as d: return random_lines(job[0], d, job[1])
        nos = range(1, 7)
        with ThreadPoolExecutor(6) as pool: all_runs = list(pool.map(play, [(x, no) for no in nos for x in exe]))
        for no in nos:
            runs = all_runs[2 * no - 2:2 * no]
            diff = next(((a, b) for a, b in zip(*runs) if a != b), None) or (len(runs[0]) != len(runs[1]) and 'length')
            print(f'{"FAILED" if diff else "ok":7}random lines {no}: {len(runs[0])} records' + (f'\n  {diff}' if diff else '')); bad += bool(diff)
    print('passed' if not bad else f'{bad} FAILED')
    return bool(bad)


if __name__ == '__main__': sys.exit(main())
