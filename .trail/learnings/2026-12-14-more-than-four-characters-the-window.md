---
title: "More than four characters: the window, the scrollbar, the region check"
author: maintainer
date: 2026-12-14
branch: master
touches:
  - port/ui/tests/ui_render_compare_stubs.cpp
  - cellAudio.d
  - cellAudio_old.d
  - des_route/route.txt
  - des_route/route_steps.txt
  - des_route/summary.json
  - docs/115-steam-for-online.md
  - docs/118-macos-spike.md
  - docs/119-portable-graphics.md
  - docs/121-enemy-perception.md
---

## Decided
- More than four characters (feat/more-characters, PR #954): the Load Game list's four rows are a window onto N
  characters; files move into the save's four slots before a load, a delete or New Game. Rows = max(4, characters),
  no free row after four (12-13). The pause menu's System > Load Profile is the same DsMenuDlgSelectProfile list.
- The scrollbar is the menu file's own track/thumb pieces, added to T01-00's piece list (a copy in the port's heap),
  shown only while the list scrolls. The thumb moves by writing the piece's cached float rect (+0x50, +0x58).

## Tried and ruled out
- Wrapping the layout loader 0x00F99438: the lift calls it directly, so DES_REGISTER_FUNCTION never sees it.
- Moving the thumb through its shape data: a piece copies its shape's rect when it is made.

## Watch out
- tools/region/region_table.py check takes any 8-digit hex literal inside the game's code range for an address
  (a file magic like 0x00627264 fails CI). Write tags as characters, and run the check before pushing.
- menu.drb is found by scanning back from a drawn dialog's piece record for the loaded magic; re-check it each frame
  (it is loaded once today, but a mod could load it again).
