---
title: Release checks on the 0.2.2 draft
author: maintainer
date: 2026-12-13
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
- 0.2.2 release checks (12-13) ran on the draft's own files: sums, sign_release.py --dry-run (attestations), check_game_files on the unpacked Windows zip, Linux tar and Mac app, package.py check-keys, the Windows zip end-to-end, the Linux tar end-to-end in WSL, and 0.2.1 -> 0.2.2 -> back -> 0.2.2 through 0.2.1's own engine (update-check/apply/back with DES_UPDATE_FEED, a local http server and a throwaway key in the test copy's release-keys.txt). Scripts: work/tmp/rel-0.2.2-final.
- 0.2.1's updater looks for DemonsSoulsRecomp-<v>-*: the draft's DemonsSoulsRecomp copies are byte-identical to the Soulbrandt files, and that is what it fetched.

## Tried and ruled out
- Reading the version from the program with the dev pattern (x.y.z-dev.N+g…): a release program says plain x.y.z, so setup was made ready for "" and the boot opened setup's screen. Read version= from setup/release-info.txt.

## Watch out
- The draft has no SHA256SUMS.sig until the maintainer signs: 0.2.1 offers no release without it.
- check_game_files flags the renamed program (Soulbrandt.exe, Soulbrandt) in an unpacked download: allow it by its path, as the Mac app's program is.
- Git Bash rewrites /mnt/c/... arguments to wsl --exec: set MSYS_NO_PATHCONV=1.
- Under xvfb-run in WSL, the program can outlive the test and ignore SIGTERM: check pgrep after, and kill -9 only the test folder's process.
- Unzipping or untarring "$D"/*-windows.zip matches the DemonsSoulsRecomp copy too: name the Soulbrandt file. tar needs --force-local for C:/ paths.
