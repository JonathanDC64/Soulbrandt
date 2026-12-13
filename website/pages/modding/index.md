# Using mods

Put mods in the mods folder and turn each one on or off in the game. The game then reads a mod's files in place of
its own. Nothing is copied into the game's files, so turning a mod off gives the game back as it was.

Mods for the PS3 game or for RPCS3 that replace the game's files work as they are: textures, fonts, text, models,
parameters and scripts.

Modded *Dark Souls* or *Elden Ring* on PC before? See
[Coming from Dark Souls or Elden Ring](coming-from-dark-souls.md) for what is the same here and what isn't.

## Adding a mod

1. Open **Mods**, from the menu (F1) or the start screen, then **Open the mods folder.**
2. Unpack the mod into a folder of its own there. The folder's name is the mod's name in the list.
3. Back in the game, **Refresh the list.** The new mod is at the bottom, off.
4. Select it to turn it on, then **Restart now.** The game restarts with it and goes straight back into your game.

The game finds the mod's files inside its folder: a `PS3_GAME\USRDIR` or `USRDIR` folder, or the game's own folders
(`menu`, `param`, `parts`...), or one wrapper folder as archives often unpack. It leaves out notes and pictures, and
folders named `Original`, `Backup`, `Vanilla`, `Uninstall` or `Unmodded`, which mods ship to undo themselves.

## The Mods screen

- **The summary:** how many mods are on, a note when your changes wait for a restart (with **Restart now**), and
  "Playing offline" when a gameplay mod is on. With a mod on, it also shows **Memory in this area** (see
  [Memory and limits](limits.md)).
- **Your mods:** one card per mod, in their order. Select a card to turn it on or off. Its arrows, L1 and R1, or Page
  Up and Page Down move it up or down.
- **Needs attention:** folders the game can't use as they are, each saying what is wrong and what to do.
- **Checks on a mod:** a card names two things in a mod that the game can't take: an old `NpcParam.param` and a
  load list line that is too long. The mod can still be turned on. See
  [What the Mods screen checks](making-mods.md#what-the-mods-screen-checks).
- **Delete old builds:** shown when mods with changes to the game's program have left old builds on your disk. See
  [Patches that change the program's code](making-mods.md#patches-that-change-the-programs-code).

## The order

When two mods that are on change the same file, **the higher one wins.** A card says when a mod higher in the list
replaces some of its files: "Move this mod up to use its own."

Some files are merged instead, so both mods' changes are kept: the game's parameters (the param archives), its text,
and equipment pieces. See [Making a mod](making-mods.md#mods-that-change-the-same-file).

## Online play

| A mod that changes | Online play |
|---|---|
| Textures, fonts, menus, text, sound, movies, cutscenes (`remo`), materials (`mtd`), shaders (`shader`), effects, faces, equipment models, map models, lighting and fog (`param/drawparam`) | stays on |
| The game's parameters, map layouts, collision, characters, objects, scripts, or anything else | off for the session |

A mod that changes how the game plays keeps the whole session offline, so players with and without such mods never
meet. If Online is on in your settings, a notice at start says so and names the mods.

Files the game never opens don't count: a copy of a game file a mod keeps to undo itself doesn't make it a gameplay
mod.

A mod that changes the game's program counts as a gameplay mod too.

**Seamless co-op works with any mod,** since its games talk only to your friends' games. Everyone in the party
should have the same mods.

## Needs attention

| The card says | Why | What to do |
|---|---|---|
| Fix it | Loose files, and the game's own files show where each goes | Press it |
| No game files | None of the game's folders, and its files can't be put in place | Lay its files out as its notes say, as below `PS3_GAME\USRDIR` |
| Two versions | The game's folders in two places: usually two versions or options in one download | Keep one; move the other into a folder of its own |
| Fix it (changes the program) | A changed program (`EBOOT.BIN`), or an xdelta or bsdiff file that makes one, that setup hasn't read yet | Press it: setup keeps what the mod changes as a patch file, in a few seconds. See [Changed programs](making-mods.md#changed-programs-xdelta-and-bsdiff-files) |
| Changed program file | Setup read the mod's changed program and couldn't use it; the card gives the reason | A version of the mod without it may work |
| Locked files | Files locked as on the PS3 (an `NPD` `.sdat` or `.edat`), other than a game file the mod carries unchanged, or with its plain copy beside it | A copy of the mod with files that aren't locked, if there is one |
| Empty | Its folders hold no files | |
| Too many files | More than 200,000 | Check it is one mod |
| Rename its folder | A vertical bar in the name of its folder, or of a folder or file in it that the game reads: the list of mods that are on uses vertical bars between names. Only on Linux and Mac, as Windows names can't have one | Rename it without the vertical bar, then **Refresh the list** |

## On Linux and Mac

A mod's folders and files are found whatever the case of their names, as on Windows: `Menu/Title.tpf` works for
`menu/title.tpf`.

Mods work on a Mac as on Windows and Linux, music, voice lines and movies in open formats included. Only
[native plugins](plugins.md) are Windows and Linux only.
