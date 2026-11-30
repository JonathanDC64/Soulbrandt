# Making a mod

## A mod's folder

A mod is one folder. Inside, the game's folders it changes, laid out as on the disc below `PS3_GAME\USRDIR`:

```
My Mod/
    param/gameparam/gameparamna.parambnd.dcx
    parts/lg_m_1000.partsbnd.dcx
    msg/na_english/item.msgbnd.dcx
```

Put only the files you change. A file the game never opens changes nothing, so a backup copy of a game file left in
the mod does no harm, but it does make the download bigger.

Ship plain files, not files locked again for the PS3 (`NPD` `.sdat` or `.edat`): the game can't read those. Scripts
(`.luabnd.dcx.sdat` and the talk scripts) work as plain files under their usual names. One exception: a locked file
that is an unchanged copy of one of the game's, at its own place or under a new name in the same folder, is fine. The
game reads the game's own file in its place.

## Look or gameplay

The game decides from your files whether your mod changes how the game plays, which keeps players offline (see
[Using mods](index.md#online-play)). A mod that only changes textures, models, text, sound, movies, effects, lighting
or fog keeps online play. If yours is a look mod, keep gameplay files out of it.

## Mods that change the same file

Many mods ship a whole archive for a few changes: the param archive for a few weapons, the item text for a few names.
The game merges these when two mods that are on have them, so both mods' changes are kept:

- **Params:** each mod's file is compared with the disc's, row by row and value by value. The merged file has every
  value a mod changes, every row a mod adds, and not the rows a mod removes.
- **Text:** merged by text ID.
- **Equipment pieces:** each part (the model, the textures) from the mod that changes it, so one mod's model and
  another's textures can go together. When a mod adds or removes parts, or two change the same part, the higher mod
  gives the whole piece.
- **When two change the same value or text,** the higher mod's is used. The log names each one.

Scripts and maps aren't merged: the higher mod gives the whole file.

## Program patches

A mod can carry patches for the game's program in RPCS3's format: a `patch.yml`, or a file whose name ends in
`_patch.yml`, at the top of the mod's folder. A mod can be only a patch file.

- Every patch for the running disc applies at start. Patches in the same `Group:` are alternatives: only the first
  applies.
- **Only patches that change the program's data apply** (numbers, text, tables). A patch that changes its code
  doesn't, because this version's program was translated from the original code once, at setup. The log says why for
  each patch.
- A mod with a patch file counts as a gameplay mod.

For new code, see [Native plugins](plugins.md).

## Testing your mod

- The log (in the data folder's `logs`) has a `[mods]` line for each mod, and lines for each file merged, each patch,
  each music track and each texture that needed attention.
- **Memory in this area** on the Mods screen shows how close your mod brings each area to the game's limits. Walk
  through the areas your mod changes and watch it. See [Memory and limits](limits.md).
