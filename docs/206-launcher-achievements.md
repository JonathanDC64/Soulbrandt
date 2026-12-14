# 206. RecompLauncher achievements (2026-12-14)

When RecompLauncher starts the game, the game's own PS3 trophies become launcher achievements: the launcher shows the
toast, keeps the unlocks and does the syncing. This is written from the launcher's published spec (Recomp Achievements,
channel version 1). The launcher's manifest and what it asks of the download are in
[166-recomplauncher.md](166-recomplauncher.md).

## What the player gets

- Each trophy the game unlocks reaches the launcher as an achievement, with the trophy's name and text. Trophies the
  player had before the launcher connected are sent as "earlier" (kept, never Ranked).
- The launcher says "quiet" and shows the toast itself: the game's own trophy pop-up and tune stay off while the
  launcher is connected. If the connection is gone, the game's own pop-ups come back.
- `RL_SESSION` is set only when the launcher's achievements are on for the player's account. Without it nothing here
  runs: no thread, no connection, the game as before.

## The channel

- `RL_SESSION` names it: a named pipe (`\\.\pipe\RecompLauncher-<session>`, or `//./pipe/...`) on Windows, a Unix
  socket path on Linux and the Mac, `tcp:<port>:<key>` on Android (127.0.0.1; the key is the first line sent). The tcp
  form works on every platform. On Android the launcher passes it as a string extra of the intent that opens the game,
  and `GameActivity` sets it as `RL_SESSION`. A game that is still running is brought to the front with the same
  channel, so no new-intent handling is needed. A restart from the menus carries the extra on (RestartActivity); the
  launcher ends a session when its connection closes, so the new start may be refused.
- One JSON object per line, both ways. `port/ui/src/launcher_link.cpp` does it all on one worker thread; the game's
  threads only queue. It connects at once, looks again about every 2 s while the connection is gone (one look takes at
  most 500 ms), and logs a line when it connects or loses the connection (for the first three losses only, so a
  launcher that keeps closing it fills no log), never one for each try. Each connection starts with the key (tcp),
  `hello`, the latest `native_list`, then the queued lines in order. A queued line leaves the queue only once written
  whole, so one cut off by a broken connection goes again whole (the launcher keeps an unlock once, so a line that
  comes twice does no harm). A line already handed to the connection but not yet read when the launcher closes it is
  not sent again, as with the launcher's own library; an unlock lost that way comes back at the next start, with the
  earlier ones.
- Incoming: `quiet` is the only line read. `list`, `peek` and unknown lines are ignored.

## What is sent

- `hello`: `sdk` 1, `console` "ps3", `memory` false, `game` "soulbrandt", `version` (the port's).
- `native_list`: every trophy but the platinum (finishing the list earns Mastered), by id, with its title and
  description as the set has them (the launcher cuts them at 200 characters itself). `gamerscore` is the trophy's own PSN
  value: bronze 15, silver 30, gold 90. The launcher puts those on its scale: 10, 25 and 50 points.
- `native` `{id}` for each unlock in play, `{id, earlier:true}` for the ones unlocked before the list was sent. An unlock
  that came through the game's unlock hook before the list went out is sent as a plain `native` after it, not as earlier.
  The list waits for the game to register its trophies (tried once a second).
- `casual` `{reason}`: "debug" when the trophy test knob is used, "cheats" in a developer build (`DES_DEV`, docs/55),
  once each.

## Not done yet

- `save_loaded`: the runtime has no save-load hook yet.
- Memory lists and `event` lists: the port sends none (`memory` is false).
- Casual rules for mods: an unlock with mods loaded is not marked Casual yet.
- The `voids` list in the launcher's list file is the launcher's to apply; the game sends only `casual`.

## Testing

- `launcher_check` (CI, Windows and Linux): the lines, the session forms, and exchanges with a stand-in on a pipe or
  socket and on tcp: a dropped connection found again, `quiet` split across reads and with CRLF, an over-long line
  skipped, a launcher that comes after the game, a busy pipe (Windows), and a line cut off mid-way sent again whole.
- `tools/launcher/fake_launcher.py` stands in for the launcher on a real run (Python standard library):
  - `py -3 -I tools/launcher/fake_launcher.py --log work/tmp/ach.jsonl` prints the `RL_SESSION=` value to start the game
    with (`--tcp` for the Android form), shows each line and answers `hello` with `quiet`.
  - `--drop-after 10` closes the first connection after 10 s to see the game find it again; `--seconds N` ends it.
  - `py -3 -I tools/launcher/fake_launcher.py -- bash tools/des/play.sh DES_SKIP_INTRO=1` starts the command with
    `RL_SESSION` set, and ends when it ends with a summary of the lines by type.
  - Unlock a trophy with `DES_TROPHY_TEST=<id>` (a real unlock: set `PS3_TROPHY_DIR` to a scratch folder).
