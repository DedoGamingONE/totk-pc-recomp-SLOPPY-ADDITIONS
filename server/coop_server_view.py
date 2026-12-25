#!/usr/bin/env python3
"""The co-op server's window: who is on it, what happened, and its world's backups.

  coop_server_view.py                          run the server program beside this file and show it
  coop_server_view.py --watch HOST[:PORT]      show a server that runs somewhere else (PORT: its status port)
  coop_server_view.py --status HOST[:PORT]     the same once, as text
  coop_server_view.py --order "list" | "reset" | "rollback <backup>" [--port PORT]     its world, on the server's own computer

The server program runs as this window's child: it ends with the window, and always saves its world first. The status and
order lines are in docs/online-protocol.md. The settings (server.json) and the world folder stay beside this file.
"""
import argparse, json, os, re, socket, subprocess, sys, threading, time
from pathlib import Path

HERE = Path(__file__).resolve().parent
PROGRAM = 'totk-coop-server.exe' if os.name == 'nt' else 'totk-coop-server'
SETTINGS = {'port': 5578, 'status_port': 0, 'world': 'world', 'password': '', 'mods': ''}   # status_port 0: port + 1
STOP_S, LOG_MOST = 20, 5_000_000


def ask(host, port, order=None, seconds=3):
    """What the server says to a connection on its status port, or to an order on its control port."""
    with socket.create_connection((host, port), seconds) as s:
        s.settimeout(seconds)
        if order: s.sendall(order.encode() + b'\n')
        return b''.join(iter(lambda: s.recv(65536), b'')).decode('utf-8', 'replace').splitlines()


def long(seconds):
    m = max(0, int(seconds)) // 60
    return f'{m // 60} h {m % 60:02} min' if m >= 60 else f'{m} min'


def read_status(lines):
    """-> a summary, one row per player and one text per event, newest first."""
    f = [l.split('\t') for l in lines]
    kind = lambda k, n: [x for x in f if x[0] == k and len(x) >= n]
    if not kind('S', 5): raise OSError('this is not the status port of a co-op server')
    version, places, started, now = map(int, kind('S', 5)[0][1:5])
    ref, moons, rests = map(int, (kind('r', 4) or [['r', -1, 0, 0]])[0][1:4])
    kept = (kind('k', 4) or [['k', 0, 0, 0]])[0]
    players = [(p[1], (p[5] or '(joining)') + (' (sets the time and weather)' if int(p[1]) == ref else ''),
                (p[6] or 'link').replace('_', ' ').capitalize(), p[4] or '-', long(now - int(p[2])), p[3]) for p in kind('p', 7)]
    summary = (f'{len(players)} of {places} players, running for {long(now - started)}, co-op version {version}. The world: {kept[1]} progress '
               f'values, {kept[2]} beaten enemies, {moons} Blood Moons, {rests} rests.')
    return summary, players, [time.strftime('%d %b %H:%M:%S  ', time.localtime(int(e[1]))) + e[2] for e in reversed(kind('e', 3))]


def read_backups(lines):
    """-> (file name, when, before what, size), newest first."""
    out = []
    for f in (l.split('\t') for l in lines):
        m = f[0] == 'b' and re.fullmatch(r'(\d{8})-(\d{6})(?:\.\d+)?-(.*)\.txt', f[1])
        if not m: continue
        why = re.sub(r'^p(\d)-(.*)', r'player \1 joined from \2', m[3]).replace('before-', 'a ')
        out.append((f[1], time.strftime('%d %b %Y %H:%M:%S', time.strptime(m[1] + m[2], '%Y%m%d%H%M%S')), 'Before ' + why, f'{int(f[2]) / 1024:.0f} KB'))
    return out


class Server:
    """The server program as a child, with its settings."""

    def __init__(self, folder, program=None):
        self.folder, self.program = Path(folder), Path(program or Path(folder) / PROGRAM)
        self.child, self.set = None, dict(SETTINGS)
        try: self.set.update(json.loads((self.folder / 'server.json').read_text('utf-8')))
        except (OSError, ValueError): pass

    def save(self): (self.folder / 'server.json').write_text(json.dumps(self.set, indent=1) + '\n', 'utf-8')
    def status_port(self): return int(self.set['status_port']) or int(self.set['port']) + 1
    def world(self): return self.folder / Path(self.set['world']).expanduser()
    def runs(self): return self.child is not None and self.child.poll() is None

    def start(self):
        if self.runs(): return
        world = self.world(); world.mkdir(parents=True, exist_ok=True)
        log = world / 'server.log'
        if log.exists() and log.stat().st_size > LOG_MOST: log.replace(world / 'server.log.1')
        env = dict(os.environ, TOTK_COOP_PASSWORD=self.set['password'], TOTK_COOP_MODS_HASH=self.set['mods'])   # not where others can read it
        with log.open('ab') as out:
            self.child = subprocess.Popen(
                [self.program, '--port', str(self.set['port']), '--status-port', str(self.status_port()), '--state-dir', world, '--stdin-control'],
                stdin=subprocess.PIPE, stdout=out, stderr=out, env=env, creationflags=subprocess.CREATE_NO_WINDOW if os.name == 'nt' else 0)

    def stop(self):
        """-> False when it had to be killed: its world is as last saved, at most 30 seconds old."""
        child, self.child = self.child, None
        if child is None or child.poll() is not None: return True
        try: child.stdin.write(b'stop\n'); child.stdin.close()
        except OSError: pass   # it is ending already
        try: child.wait(STOP_S); return True
        except subprocess.TimeoutExpired: child.kill(); child.wait(); return False


class Window:
    def __init__(self, server, host, port):
        import tkinter as tk
        from tkinter import messagebox, ttk
        self.tk, self.ttk, self.box = tk, ttk, messagebox
        self.server, self.host, self.port, self.players, self.asking = server, host, port, [], False
        r = self.root = tk.Tk()
        r.title('TotK co-op server'); r.minsize(860, 460)
        for theme in (HERE / 'sv_ttk/sv.tcl', HERE.parent / 'installer/vendor/sv_ttk/sv.tcl'):
            if theme.exists():
                r.tk.call('source', str(theme)); ttk.Style().theme_use('sun-valley-dark'); break
        page = ttk.Frame(r, padding=16); page.pack(fill='both', expand=True)
        top = ttk.Frame(page); top.pack(fill='x')
        self.title = ttk.Label(top, font=('', 13)); self.title.pack(side='left')
        self.buttons = []
        def button(where, text, do):
            b = ttk.Button(where, text=text, command=do); b.pack(side='right', padx=(8, 0)); self.buttons.append(b); return b
        if server:
            button(top, 'Settings', self.settings); self.power = button(top, 'Stop', self.toggle)
        self.summary = ttk.Label(page); self.summary.pack(anchor='w', pady=(6, 12))
        self.table = self.list_of(page, (('id', 'No.', 45), ('name', 'Player', 250), ('figure', 'Plays as', 110), ('map', 'Map', 150), ('time', 'Here for', 90), ('from', 'Address', 120)), 4)
        self.table.pack(fill='x')
        ttk.Label(page, text='What happened').pack(anchor='w', pady=(14, 4))
        self.events = tk.Listbox(page, activestyle='none', borderwidth=0, highlightthickness=0); self.events.pack(fill='both', expand=True)
        if host in ('127.0.0.1', 'localhost'):
            low = ttk.Frame(page); low.pack(fill='x', pady=(12, 0))
            button(low, 'Empty the world', self.reset); button(low, 'Backups', self.backups)
        r.protocol('WM_DELETE_WINDOW', self.close)
        if server: self.start()
        self.tick()

    def list_of(self, where, columns, height):
        t = self.ttk.Treeview(where, columns=[c[0] for c in columns], show='headings', height=height, selectmode='browse')
        for key, head, width in columns: t.heading(key, text=head, anchor='w'); t.column(key, width=width, anchor='w')
        return t

    def behind(self, job, then):
        """job() on a thread of its own, then(its result or OSError) in the window."""
        out = []
        def run():
            try: out.append(job())
            except (OSError, ValueError) as x: out.append(x)
        t = threading.Thread(target=run, daemon=True); t.start()
        def look(): then(out[0]) if out else self.root.after(50, look)
        look()

    def tick(self):
        if not self.asking:
            self.asking = True
            self.behind(lambda: read_status(ask(self.host, self.port)), self.show)
        self.root.after(2000, self.tick)

    def show(self, got):
        self.asking = False
        failed, on = isinstance(got, Exception), self.server is None or self.server.runs()
        summary, self.players, events = ('', [], None) if failed else got
        if self.server:
            self.title['text'] = f'Running. Players join port {self.server.set["port"]}' if on else 'Stopped'
            self.power['text'] = 'Stop' if on else 'Start'
        else: self.title['text'] = f'{self.host}:{self.port}'
        if not on and self.server.child: summary = f'The server ended by itself (code {self.server.child.returncode}). Its log: {self.server.world() / "server.log"}'
        elif failed and on: summary = f'No answer: {got}'
        self.summary['text'] = summary
        self.table.delete(*self.table.get_children())
        for p in self.players: self.table.insert('', 'end', values=p)
        if events is not None: self.events.delete(0, 'end'); self.events.insert('end', *events)

    def sure(self, question):
        n = len(self.players)
        also = f'\n\n{n} player{"s are" if n > 1 else " is"} connected and will be disconnected.' if n else ''
        return self.box.askyesno('TotK co-op server', question + also, parent=self.root)

    def start(self):
        try: self.server.start()
        except OSError as x: self.box.showerror('TotK co-op server', f'The server program does not start: {x}', parent=self.root)

    def stop(self, then=lambda: None):
        for b in self.buttons: b.state(['disabled'])
        self.title['text'] = 'Saving the world ...'
        def done(clean):
            for b in self.buttons: b.state(['!disabled'])
            if clean is not True: self.box.showwarning('TotK co-op server', 'The server did not answer and was ended. Its world is as last saved, at most 30 seconds old.', parent=self.root)
            then()
        self.behind(self.server.stop, done)

    def toggle(self):
        if not self.server.runs(): self.start()
        elif not self.players or self.sure('Stop the server? The world is saved.'): self.stop()

    def close(self):
        if not self.server or not self.server.runs(): self.root.destroy()
        elif not self.players or self.sure('Close and stop the server? The world is saved.'): self.stop(self.root.destroy)

    def order(self, order, then):
        def done(got):
            if isinstance(got, Exception): got = [f'The server does not take orders: {got}']
            then(got)
        self.behind(lambda: ask('127.0.0.1', self.port + 1, order, 15), done)

    def tell(self, lines): self.box.showinfo('TotK co-op server', '\n'.join(lines), parent=self.root)

    def reset(self):
        if self.sure("Empty the server's world? The next player to join starts it with their own progress. A backup is made first."): self.order('reset', self.tell)

    def backups(self):
        w = self.tk.Toplevel(self.root); w.title('Backups of the world'); w.minsize(620, 380)
        page = self.ttk.Frame(w, padding=16); page.pack(fill='both', expand=True)
        t = self.list_of(page, (('when', 'Saved', 170), ('why', 'Made', 330), ('size', 'Size', 80)), 12)
        def fill(lines):
            t.delete(*t.get_children())
            for name, *row in read_backups(lines): t.insert('', 'end', iid=name, values=row)
        def back():
            if t.selection() and self.sure(f'Go back to the world of {t.set(t.selection()[0], "when")}? A backup of the present one is made first.\n\n'
                                           'Players who are further in their own save bring that progress with them when they join.'):
                self.order('rollback ' + t.selection()[0], lambda lines: (self.tell(lines), self.order('list', fill)))
        self.ttk.Button(page, text='Go back to this one', command=back).pack(side='bottom', anchor='e', pady=(12, 0))
        t.pack(fill='both', expand=True)
        self.order('list', fill)

    def settings(self):
        w = self.tk.Toplevel(self.root); w.title('Server settings'); w.transient(self.root)
        page = self.ttk.Frame(w, padding=16); page.pack()
        fields, entry = (('port', 'Port the players join'), ('status_port', 'Port for this window (0: the next one)'), ('password', 'Password (empty: none)'),
                         ('mods', "Mods code (empty: as the first player's, any: not checked)"), ('world', "The world's folder")), {}
        for i, (key, text) in enumerate(fields):
            self.ttk.Label(page, text=text).grid(row=i, column=0, sticky='w', pady=4, padx=(0, 12))
            entry[key] = self.ttk.Entry(page, width=34, show='\u2022' if key == 'password' else ''); entry[key].insert(0, self.server.set[key]); entry[key].grid(row=i, column=1)
        def save():
            new = {k: e.get().strip() for k, e in entry.items()}
            try: new['port'], new['status_port'] = int(new['port']), int(new['status_port'] or 0)
            except ValueError: new['port'] = 0
            if not (0 < new['port'] < 65534 and 0 <= new['status_port'] < 65535):
                self.box.showerror('Server settings', 'A port is a number from 1 to 65533.', parent=w); return
            new['world'] = new['world'] or 'world'
            if new == {k: self.server.set[k] for k in new}: w.destroy(); return
            if self.server.runs() and not self.sure('The server restarts for the new settings. Restart it now?'): return
            w.destroy()
            def use(): self.server.set.update(new); self.server.save(); self.port = self.server.status_port(); self.start()
            self.stop(use)
        self.ttk.Button(page, text='Save', command=save).grid(row=len(fields), column=1, sticky='e', pady=(12, 0))


def main():
    a = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    for name in ('--watch', '--status', '--order', '--program'): a.add_argument(name)
    a.add_argument('--port', type=int, default=5579, help='status port, for --order')
    a = a.parse_args()
    host, _, port = (a.watch or a.status or '127.0.0.1').partition(':')
    port = int(port or a.port)
    try:
        if a.order: print('\n'.join(ask('127.0.0.1', port + 1, a.order, 15))); return 0
        if a.status:
            summary, players, events = read_status(ask(host, port))
            print(summary, *('  '.join(p) for p in players), *events, sep='\n'); return 0
    except OSError as x: print(f'{host}:{port}: {x}', file=sys.stderr); return 1
    server = None if a.watch else Server(HERE, a.program)
    Window(server, host, port if a.watch else server.status_port()).root.mainloop()
    if server: server.stop()
    return 0


if __name__ == '__main__': sys.exit(main())
