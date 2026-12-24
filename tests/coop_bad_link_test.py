"""Two players of whom one has a bad connection (tools/coop/bad_link.py), against the server program: does everything that
happened arrive, once and in order, and how old is what is shown of the other player?

  python tests/coop_bad_link_test.py <totk-coop-server.exe> [profile ...]     (all profiles at once, about 35 s)

Both send poses and enemies 60 times a second, as large as real ones, and lines that must not be lost. The measured player is
the one behind the bad line; `down` is what he sees, `up` what the other sees of him. Fails above LIMITS, which are the
measured values of 2026-12-23 (co-op v24) with room for a busy computer. A build that is worse for the player fails.
"""
import concurrent.futures, itertools, select, socket, subprocess, sys, tempfile, threading, time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools' / 'coop'))
from bad_link import BadLink, PROFILES

SECONDS = 25
HELLO = b'~proto 11 m=73bcb694 p=0000000000000000\n'
POSE, ENEMIES, EVENTS = 2000, 5, 10      # bytes, how many, a second
# ms: a pose's age when it comes, typically and one in twenty; the longest time without one (not counting what the profile
# itself takes away); s until poses come again after `cut`
LIMITS = {'good': (40, 80, 150), 'wifi': (60, 150, 600), 'bad': (1300, 1700, 900), 'dark': (60, 150, 150), 'cut': (60, 150, 150)}
BACK_S = 3


class Player:
    """Sends like a game, writes down what it hears, and joins again when the connection ends."""
    def __init__(self, name, port, clock):
        self.name, self.port, self.clock, self.stop, self.sock, self.id = name, port, clock, False, None, None
        self.poses, self.events, self.sent, self.joined, self.lost_at, self.waits = [], [], 0, [], [], b''
        self.lock = threading.Lock()
        threading.Thread(target=self.hear, daemon=True).start()
        threading.Thread(target=self.say, daemon=True).start()

    def hear(self):
        while not self.stop:
            try:
                s = socket.create_connection(('127.0.0.1', self.port), 5)
                s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                s.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, 32768)     # coop_net.h coop_sock_session
                s.settimeout(None)
                self.waits = b''
                s.sendall(HELLO)
                buf = b''
                while not self.stop:
                    data = s.recv(65536)
                    if not data: break
                    now = self.clock()
                    *full, buf = (buf + data).split(b'\n')
                    for l in full:
                        if l.startswith(b'I '): self.id = int(l.split()[1]); self.sock = s; self.joined.append(now)
                        elif l.startswith(b'P\t'): self.poses.append((now, now - int(l.split(b'\t')[2])))
                        elif l.startswith(b'F n'): self.events.append(int(l.split()[1][1:]))
                        elif l.startswith(b'?'):
                            with self.lock: s.sendall(b'=' + l[1:] + b'\n')
            except OSError: pass
            if not self.stop and self.sock: self.lost_at.append(self.clock())
            self.sock = None
            time.sleep(.5)

    def say(self):
        due = time.perf_counter()
        for i in itertools.count():
            if self.stop: return
            due += 1 / 60
            time.sleep(max(0, due - time.perf_counter()))
            if not self.sock: due = time.perf_counter(); continue
            ms = self.clock()
            out = b'P\t%d\t%d\t' % (self.id, ms) + b'x' * POSE + b'\n'
            for e in range(ENEMIES if i % 2 else 0): out += b'E %x Enemy_Test %d ' % (0xe000 + 256 * self.id + e, ms) + b'z' * 150 + b'\n'
            event = b''
            if i % (60 // EVENTS) == 0 and 2000 < ms < SECONDS * 1000: event = b'F n%d ' % self.sent + b'y' * 60 + b'\n'; self.sent += 1
            out += event
            # as the game does: what happened waits its turn, poses and places only go when nothing waits
            self.waits = (self.waits or out) if not event else self.waits + (event if self.waits else out)
            try:
                with self.lock:
                    while self.waits:
                        if not select.select([], [self.sock], [], 0)[1]: break
                        self.waits = self.waits[self.sock.send(self.waits[:4096]):]
            except (OSError, AttributeError, ValueError): self.waits = b''


def gaps(player, a, b, skip=None):
    t = [a] + [p[0] for p in player.poses if a <= p[0] <= b] + [b]
    return max((y - x for x, y in zip(t, t[1:]) if not (skip and x < skip[1] and y > skip[0])), default=b - a)


def run(exe, profile, port):
    p, say, bad = PROFILES[profile], [], []
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as d:
        log = (Path(d) / 'log.txt').open('wb')
        srv = subprocess.Popen([exe, '--port', str(port), '--status-port', '0', '--local-only', '--state-dir', d], cwd=d, stdout=log, stderr=log)
        try:
            time.sleep(1)
            with BadLink(p, port) as link:
                t0 = time.perf_counter()
                clock = lambda: int((time.perf_counter() - t0) * 1000)
                other, me = Player('other', port, clock), Player('me', link.port, clock)
                time.sleep(SECONDS + 4)              # 4 s for what is still on its way
                other.stop = me.stop = True
                hole = p.get('dark') or p.get('cut')
                skip = (hole[0] * 1000 - 300, (sum(hole) + 2 + BACK_S) * 1000) if hole else None
                typical, high, silence = LIMITS[profile]
                for way, hears, speaks in (('down', me, other), ('up', other, me)):
                    ages = sorted(a for t, a in hears.poses if 3000 < t < SECONDS * 1000 and not (skip and skip[0] < t < skip[1]))
                    if len(ages) < 100: bad.append(f'{way}: only {len(ages)} poses came'); continue
                    mid, late, gap = ages[len(ages) // 2], ages[len(ages) * 19 // 20], gaps(hears, 3000, SECONDS * 1000, skip)
                    missing, order = speaks.sent - len(set(hears.events)), hears.events == sorted(set(hears.events))
                    say.append(f'{way:4} {len(ages) / (SECONDS - 3):4.0f} poses/s, age {mid} ms, one in twenty over {late} ms, longest gap {gap} ms; '
                               f'{speaks.sent} events, {missing} missing' + ('' if order else ', OUT OF ORDER'))
                    if mid > typical or late > high or gap > silence: bad.append(f'{way}: above {typical}/{high}/{silence} ms')
                    if not order: bad.append(f'{way}: events twice or out of order')
                    # a cut takes what was on its way and said while he was away; the game says the state of things again when it joins (coop_*_connected)
                    if missing > (EVENTS * (p['cut'][1] + 2) if p.get('cut') else 0): bad.append(f'{way}: {missing} events missing')
                if p.get('cut'):
                    back = [next((t for t, a in w.poses if t > sum(p['cut']) * 1000), 1e9) - sum(p['cut']) * 1000 for w in (me, other)]
                    say.append(f'back after the cut in {back[0]:.0f} and {back[1]:.0f} ms')
                    if max(back) > BACK_S * 1000: bad.append('back too late')
                elif len(me.joined) != 1: bad.append(f'the connection ended {len(me.joined) - 1} times')
                if len(other.joined) != 1: bad.append('the other player lost his connection')
                say.append(f'{link.lost} packets lost on the way')
        finally:
            srv.terminate(); srv.wait(10); log.close()
    return profile, say, bad


def main():
    exe, names = str(Path(sys.argv[1]).resolve()), sys.argv[2:] or list(PROFILES)
    held = [socket.create_server(('127.0.0.1', 0)) for _ in names]      # all at once: two profiles must not get the same port
    ports = [k.getsockname()[1] for k in held]
    for k in held: k.close()
    with concurrent.futures.ThreadPoolExecutor(len(names)) as ex: results = list(ex.map(lambda n, p: run(exe, n, p), names, ports))
    for name, say, bad in results:
        print(f'{name}: {"FAILED" if bad else "ok"}')
        for l in say + ['! ' + b for b in bad]: print('  ', l)
    return any(bad for _, _, bad in results)


if __name__ == '__main__':
    sys.exit(main())
