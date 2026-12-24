"""The server's window (server/coop_server_view.py) against the real server program.

  python tests/coop_server_view_test.py <totk-coop-server.exe> [<seconds the window stays>]
"""
import importlib.util, json, socket, sys, tempfile, time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
spec = importlib.util.spec_from_file_location('view', ROOT / 'server/coop_server_view.py')
view = importlib.util.module_from_spec(spec); spec.loader.exec_module(view)


def until(what, seconds=8, every=lambda: time.sleep(.05)):
    end = time.monotonic() + seconds
    while not what():
        assert time.monotonic() < end, 'it did not happen'
        every()


def join(port, password):
    s = socket.create_connection(('127.0.0.1', port), 5)
    s.sendall(b'~proto 11 m=00000001' + (b' p=%016x' % password if password else b'') + b'\n')
    return s


def main():
    exe = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as d:
        with socket.socket() as s: s.bind(('127.0.0.1', 0)); port = s.getsockname()[1] % 20000 + 30000
        (Path(d) / 'server.json').write_text(json.dumps({'port': port, 'password': 'a b'}))
        server = view.Server(d, exe)
        w = view.Window(server, '127.0.0.1', server.status_port())
        pump = lambda: (w.root.update(), time.sleep(.02))
        until(lambda: 'Running' in w.title['text'] and w.summary['text'].startswith('0 of 4'), every=pump)
        wrong = join(port, 0); wrong.settimeout(3)
        until(lambda: b'X password' in wrong.recv(200))
        h = 0xcbf29ce484222325
        for c in b'totk-coop-pw:a b': h = (h ^ c) * 0x100000001b3 % 2**64
        p = join(port, h)
        p.sendall('W 1\tÉpona\t\t\t\tzelda_dress\n'.encode().replace(b'W 1', b'W\t1') + b'B 1 MainField\nG 1 2\nG!\n')
        until(lambda: w.players, every=pump)
        row = w.players[0]
        assert row[0] == '1' and row[1].startswith('Épona (sets') and row[2] == 'Zelda dress' and row[3] == 'MainField' and row[5] == '127.0.0.1', row
        if len(sys.argv) > 2:   # so long it stays, to be looked at
            end = time.monotonic() + float(sys.argv[2]); until(lambda: time.monotonic() > end, 99, pump)
        q = join(port, h); until(lambda: len(w.players) == 2, every=pump)   # an empty world, as before the first, gets no backup
        rows = view.read_backups(view.ask('127.0.0.1', port + 2, 'list'))
        assert len(rows) == 1 and rows[0][2] == 'Before player 2 joined from 127.0.0.1', rows
        q.sendall(b'G 3 4\n'); until(lambda: '2 progress' in w.summary['text'], every=pump)   # an unchanged world would not be copied again
        said = view.ask('127.0.0.1', port + 2, 'reset'); assert said[0].startswith('ok'), said
        until(lambda: not w.players, every=pump)
        rows = view.read_backups(view.ask('127.0.0.1', port + 2, 'list')); assert rows[0][2] == 'Before a reset', rows
        closed = []; w.root.destroy, end = lambda: closed.append(1), w.root.destroy
        w.close(); until(lambda: closed, every=pump); end()
        assert 'stopped' in (Path(d) / 'world/server.log').read_text().splitlines()[-1]
    print('passed')


if __name__ == '__main__': sys.exit(main())
