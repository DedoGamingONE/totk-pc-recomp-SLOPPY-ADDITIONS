"""A player on a slow connection must not lose lines or go silent (runtime/coop_relay.c, conn_main and put).

  python tests/coop_slow_link_test.py <totk-coop-server.exe> [--expect-loss]

Player 1 sends poses and the places of ten enemies 60 times a second, and numbered lines; player 2 reads only 80 KB/s, as
over a slow connection, and sends poses of its own. The enemies' places must not queue up either: their delay stays flat. Every numbered line has to reach player 2 in order, the newest pose has to
arrive soon, and player 2's own poses have to keep reaching player 1. --expect-loss: only report (an older relay).
"""
import os, socket, subprocess, sys, tempfile, threading, time

SECONDS, RATE = 20, 80_000
PORT = 28791 + os.getpid() % 1000
PAD = b'x' * 3400                       # a real pose line with skeleton, horse and glider is 2.5 to 4.5 KB


def join(name):
    s = socket.socket()
    s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 32768)
    s.connect(('127.0.0.1', PORT))
    s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
    s.sendall(b'~proto 11 m=73bcb694 p=0000000000000000\n')
    hello = s.recv(64)
    return s, int(hello.split()[1])


def main():
    with tempfile.TemporaryDirectory() as d:
        srv = subprocess.Popen([sys.argv[1], '--port', str(PORT), '--status-port', '0', '--local-only', '--state-dir', d], cwd=d, stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT)
        try:
            time.sleep(1)
            fast, a = join('fast')
            slow, b = join('slow')
            t0, stop = time.monotonic(), threading.Event()
            sent, got, delay, gaps, dead = [0], [], [], [], []
            enemy = []          # (when it came, how late) of every enemy line

            def pose(i):
                return b'P\t%d\t%d\t' % (i, int((time.monotonic() - t0) * 1000)) + PAD + b'\n'

            def fast_send():
                while not stop.is_set():
                    out = pose(a)
                    ms = int((time.monotonic() - t0) * 1000)
                    for e in range(10):
                        out += b'E %x Enemy_Test %d ' % (0xe000 + e, ms) + b'z' * 150 + b'\n'
                    if sent[0] < 60 * SECONDS:
                        out += b'F n%d ' % sent[0] + b'y' * 300 + b'\n'
                        sent[0] += 1
                    try: fast.sendall(out)
                    except OSError as e: dead.append(f'fast send {e}'); return
                    time.sleep(1 / 60)

            def slow_send():
                while not stop.is_set():
                    try: slow.sendall(pose(b))
                    except OSError as e: dead.append(f'slow send {e}'); return
                    time.sleep(1 / 60)

            def lines(s, limit, on_line):
                buf, start, n = b'', time.monotonic(), 0
                s.settimeout(1)
                while not stop.is_set():
                    if limit and n > limit * (time.monotonic() - start): time.sleep(.01); continue
                    try: k = s.recv(4096 if limit else 65536)
                    except socket.timeout: continue
                    except OSError as e: dead.append(f'recv {e}'); return
                    if not k: dead.append('closed by the relay'); return
                    n += len(k); buf += k
                    *full, buf = buf.split(b'\n')
                    for l in full: on_line(l)

            def on_slow(l):
                if l.startswith(b'F n'): got.append(int(l[3:].split()[0]))
                elif l.startswith(b'E '): enemy.append((time.monotonic() - t0, time.monotonic() - t0 - int(l.split()[3]) / 1000))
                elif l.startswith(b'P\t%d\t' % a): delay.append((time.monotonic() - t0) - int(l.split(b'\t')[2]) / 1000)

            last = [time.monotonic()]
            def on_fast(l):
                if l.startswith(b'P\t%d\t' % b):
                    now = time.monotonic(); gaps.append(now - last[0]); last[0] = now

            ts = [threading.Thread(target=f, args=x, daemon=True) for f, x in
                  ((fast_send, ()), (slow_send, ()), (lines, (fast, 0, on_fast)), (lines, (slow, RATE, on_slow)))]
            for t in ts: t.start()
            time.sleep(SECONDS + 3)      # 3 s for what still waits
            stop.set()
            gaps.append(time.monotonic() - last[0])
            for t in ts: t.join(3)
            fast.close(), slow.close()
            missing = sent[0] - len(set(got))
            tail = sorted(delay[len(delay) // 2:]) or [float('inf')]
            print(f'lines sent {sent[0]}, missing at the slow player {missing}, in order {got == sorted(got)}')
            print(f'poses at the slow player {len(delay)}, typical delay {tail[len(tail) // 2]:.2f} s, worst {tail[-1]:.2f} s')
            first = [d for t, d in enemy if 4 < t < 10] or [float('inf')]
            late = [d for t, d in enemy if SECONDS - 5 < t < SECONDS] or [float('inf')]
            grew = sum(late) / len(late) - sum(first) / len(first)
            print(f'enemy places {len(enemy)}, delay {sum(first) / len(first):.2f} s early, {sum(late) / len(late):.2f} s at the end')
            print(f"longest silence of the slow player {max(gaps):.2f} s; connections lost: {dead or 'none'}")
            # The slow player here is slow at reading, so about 150 KB always waits in its own receive buffer and the
            # relay's send buffer: close to 2 s at this rate. The limit only catches poses queueing behind old ones.
            ok = not missing and got == sorted(got) and tail[-1] < 4 and max(late) < 4 and grew < .75 and max(gaps) < 1 and not dead
        finally:
            time.sleep(.5)
            srv.terminate()
            for l in srv.communicate(timeout=10)[0].decode(errors='replace').splitlines():
                if 'gone' in l or 'dropped:' in l or 'waited' in l: print('  relay:', l)
    print('passed' if ok else 'FAILED')
    return 0 if ok or '--expect-loss' in sys.argv else 1


if __name__ == '__main__':
    sys.exit(main())
