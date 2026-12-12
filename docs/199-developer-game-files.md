# 199. The game's files for a source build

This page is for developers who build from source. Players use setup, which does these steps itself.

## What you need

- The game disc's files (`PS3_GAME`).
- RPCS3.
- Optional: `libsre.prx` from your PS3 firmware, prepared the same way. The game doesn't need it; it is only for the
  `LIBSRE_OWN=0` fallback ([docs/88](88-setup-screens.md)).

## Steps

1. In RPCS3, open *Utilities > Decrypt PS3 Binaries* and run it on `PS3_GAME/USRDIR/EBOOT.BIN`. Save the result as
   `work/game/EBOOT.ELF`.
2. Copy `PS3_GAME/ICON0.PNG` next to it. The program uses it as its icon.
3. Carry on with step 3 of "Building from source" in the [README](../README.md#building-from-source).

`work/` is not part of the repository: nothing made from the game's files is committed.
