---
title: "Load Game list: what shows a row's face"
author: maintainer
date: 2026-12-14
branch: master
touches:
  - port/des_slots.cpp
---

## Decided
- The face beside a Load Game row is the dialog's layout piece SYSTEX_MENU_PROF00..03, not the preview entry at
  dialog +0x108 (+0xC "shown" byte and model). A piece is visible while bit 0x40000000 of its +0x18 is set.
- The list's opening sets that bit from each row's in-use byte (0x00F62C40(piece, used), after 0x00F50818 finds the
  piece by its UTF-16 name among the dialog's pieces: array at +0xC, count at +0x10, name record at piece +0x1C).
  Nothing sets it after, so a row keeps the last face drawn in it.
- port/des_slots.cpp finds the four pieces at the opening and keeps the bit equal to the row's in-use byte whenever
  the window fills a row or a delete frees one (setting on only).

## Tried and ruled out
- Clearing the preview's shown byte (+0xC) and freeing its model for a free row: the log said "off", the screen still
  showed the face.

## Watch out
- The game's own list (setting off) also keeps a deleted character's face beside "No profile data found." until the
  list opens again; that is the original behaviour and stays with the setting off.
- Check what the screen shows, not only the dialog's bytes: the probe's `pics` field (DES_SLOTS_LOG=1) reads the
  pieces' bits.
