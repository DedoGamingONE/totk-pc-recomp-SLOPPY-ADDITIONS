# The co-op server

A room for up to four players in which nobody has to host. It has no game and no game files. Every game joins it as it would join a host, and the server keeps the world: shared progress, beaten enemies and everything else a player who comes later needs.

- `totk_coop_server.c`: the program. The room itself is `runtime/coop_relay.c`, the same as in a hosting game.
- `coop_server_view.py`: a window that runs the program and shows who is on, what happened, and the world's backups.
- What is said on the wire, and what the server keeps: [docs/online-protocol.md](../docs/online-protocol.md).

## Running it

    totk-coop-server --state-dir world

Players join TCP port 5578 of this computer; let that port through its firewall. For friends elsewhere, a private network such as Tailscale is safest. Forwarding the port on the router works too; set a password then.

| Option | |
| --- | --- |
| `--port N` | the players' port, 5578 (also `TOTK_COOP_SERVER_PORT`) |
| `--state-dir DIR` | where the world is kept; without it the world ends with the server (also `STATE_DIRECTORY`) |
| `--password PW` | what players must have entered (better as `TOTK_COOP_PASSWORD`, where other users of the computer cannot read it) |
| `--mods-hash HEX` | the mods players must have; `any`: not checked; otherwise as the first player's (also `TOTK_COOP_MODS_HASH`) |
| `--status-port N`, `--control-port N` | for the window: the port + 1 and + 2; 0 turns one off. Orders are taken from this computer only |
| `--local-only` | only this computer can join; no window |
| `--stdin-control` | a line `stop`, or the end of its input, ends it |

Ctrl-C ends it as well. It saves the world first.

`solo-areas.txt` in the state folder lists the areas where everyone plays alone (`runtime/coop_areas.c`). A change is used at once.

## The window

    python coop_server_view.py

It needs Python with Tk and the program beside it. **Settings** has the ports, password and folder. **Backups** goes back to an earlier world. **Empty the world** lets the next player start it afresh. Closing the window ends the server.

`--watch HOST` shows a server that runs elsewhere, `--status HOST` prints it once, and `--order list` manages the backups without a window.

## Building it

    clang -O2 -std=gnu2x -Iruntime server/totk_coop_server.c runtime/coop_relay.c runtime/coop_world.c runtime/coop_areas.c -o totk-coop-server

On Windows add `-lws2_32 -lbcrypt`, on Linux `-lpthread`.
