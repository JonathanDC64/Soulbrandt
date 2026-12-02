# Coming from Dark Souls or Elden Ring

If you have modded *Dark Souls*, *Dark Souls III* or *Elden Ring* on PC, most of what you know carries over. Mods
are packaged the same way, the same mod profile format is read, and most of the same tools open the files. The files
themselves are *Demon's Souls'* own: older versions of the formats you know. A few kinds of file have no tool that
writes them yet.

## What works the same

- **A mod is a folder of the game's files.** It holds the files it changes, laid out as the game's folders, and the
  game reads them in place of its own, as Mod Engine 2 and me3 do. Nothing in the game's files is changed. See
  [Making a mod](making-mods.md#a-mods-folder).
- **The order.** When two mods have the same file, one wins, as with a mod loader's packages. See
  [The order](index.md#the-order).
- **The mod profile.** The game reads me3's profile format: packages, their order (`load_after`, `load_before`) and
  natives. A mod manager that writes a profile for me3 can manage mods here too, once the profile names this game
  (`game = "demonssouls"` under `[[supports]]`): one that lists only other games isn't used. See
  [Mod managers and profiles](managers.md#a-mod-profile).
- **The tools.** WitchyBND unpacks and repacks archives (`.bnd`, `.dcx`). Smithbox edits params, text, map layouts and
  models. DSAnimStudio and soulstruct-blender work too. See [Which tool for which file](#which-tool-for-which-file).
- **Params** are rows of values, edited with the same param definitions (Paramdex) the tools use for other games.
- **Text** is in FMG files inside message archives (`msg/na_english/*.msgbnd.dcx`).

## What's different

- **The formats are older.** *Demon's Souls* came before *Dark Souls*, so its files are the earliest versions of the
  series' formats: models are FLVER0, not FLVER2; textures are the PS3's TPF; map layouts and params are this game's
  own versions. Archives are BND3, as in *Dark Souls*. A tool must support *Demon's Souls* to save these files: one
  made only for the later games can't.
- **No big archives to unpack.** The disc keeps each file on its own, below `PS3_GAME\USRDIR`, so there is nothing
  like UXM to run first.
- **Map scripts are Lua, not EMEVD.** Each world's event scripts are Lua 5.0 source text in the world's script
  archive (`script/mWW.luabnd.dcx.sdat`). Setup keeps a readable copy of each in the data folder, under
  `inputs/PS3_GAME/USRDIR/script/` (`mWW.luabnd.dcx.sdat.unedat`): unpack that copy with WitchyBND and edit the text
  in any editor.
  DarkScript3 and other EMEVD tools don't apply. Ship the script as a plain file under its usual name: see
  [Making a mod](making-mods.md#a-mods-folder).
- **Textures are DXT1, DXT3 or DXT5.** There is no BC7. Such a texture can be any size, cube maps aside: see
  [Textures bigger than the disc's](media.md#textures-bigger-than-the-discs).
- **Sound is in Sony's banks,** not FMOD's (`.fsb`) as in *Dark Souls*, nor Wwise's as in *Elden Ring*. Each bank is
  three files (`sound/<bank>.mowb`, `.mosb`, `.moib`). Music and voice lines can be replaced with WAV, FLAC, Ogg
  Vorbis or Opus files, no bank editing needed: see [Music, movies and textures](media.md#music). Sound effects can't
  yet (see below).
- **Movies** are replaced with WebM files, not Bink: see [Movies](media.md#movies).
- **The game merges some files itself.** When two mods change the param archives, the text or an equipment piece, the
  game keeps both mods' changes at start, row by row and value by value. There's no need to merge them first. See
  [Mods that change the same file](making-mods.md#mods-that-change-the-same-file).
- **Changes to the game's program.** The program here is the PS3 game's code, translated to run on the PC. So a DLL
  made for *Dark Souls* or *Elden Ring* can't work here: it looks for those games' code. A mod changes the program
  in two ways:
    - **A patch file** in RPCS3's format (`patch.yml`), with the PS3 program's addresses. Patches written for RPCS3
      that change the program's data work as they are. Patches that change its code are built in at the next start,
      with some rules. See [Program patches](making-mods.md#program-patches).
    - **A native plugin**, a `.dll` or `.so` written for this version, which finds the game's functions by their PS3
      addresses. Plugins load on Windows and Linux only, not on a Mac. See [Native plugins](plugins.md).
- **Online play is decided for you.** You don't turn it off by hand: a mod that changes how the game plays keeps the
  session offline, and a mod that changes only how it looks keeps it online. Seamless co-op works with any mod. See
  [Online play](index.md#online-play).
- **me3's settings for its own games** in a profile, such as `savefile` and `start_online`, are passed over, and the
  log names them.
- **Memory.** The game was made for a PS3's memory. With mods on it gets much more, but it still has limits the later
  PC games don't: see [Memory and limits](limits.md).
- **New areas.** A mod can add a new block to a world, or a whole new world. See
  [New worlds and new blocks](making-mods.md#new-worlds-and-new-blocks).

## What's missing

These have no tool that writes them for *Demon's Souls* yet:

- **Sound effects.** No tool makes new Sony sound banks. A mod can use the game's own banks: a new world can use
  another world's (see [`areas.toml`](making-mods.md#another-worlds-banks-areastoml)).
- **Talk scripts and other state machines** (ESD): what NPCs say and the menus they open. ESDLang reads them but
  doesn't write them, and no released editor does.
- **Cutscenes** (`remo/*.remobnd.dcx`): no editor. Smithbox's cutscene editor covers *Dark Souls III* and later.
- **Menu layouts** (DRB): no editor. Menu textures and fonts can be replaced.
- **New effects.** WitchyBND turns effects (`sfx/*.ffxbnd.dcx`) into XML, so values can be changed, but no tool
  builds new ones.

## Which tool for which file

The tools as of December 2026. Each tool's own page says which games it supports; check that it lists
*Demon's Souls*.

| The files | Where | Tools | Notes |
|---|---|---|---|
| Archives | `.bnd`, `.dcx` | WitchyBND | BND3, and DCX with EDGE or DFLT compression |
| Params | `param/gameparam/*.parambnd.dcx` | Smithbox, WitchyBND | Save with the disc's param versions: see [What the Mods screen checks](making-mods.md#what-the-mods-screen-checks) |
| Draw params (lighting, fog) | `param/drawparam/` | Smithbox, WitchyBND | A look change: online play stays on |
| Text | `msg/*/*.msgbnd.dcx` | Smithbox, WitchyBND | |
| Models | `.flver` in `chr`, `obj`, `parts`, `map` | Smithbox, soulstruct-blender | FLVER0 |
| Textures | `.tpf`, and inside model archives | WitchyBND, then any DDS editor | DXT1, DXT3, DXT5; any size |
| Map layouts | `map/MapStudio/*.msb` | Smithbox, DSMapStudio, soulstruct-blender | |
| Collision | `.hkx` in `map` | soulstruct-blender | Havok 5.5 |
| Navigation | `.nvm`, `.mcg`, `.mcp` in `map` | soulstruct-blender | |
| Animations | `chr/*.anibnd.dcx` | DSAnimStudio, Smithbox, soulstruct-blender | Havok 5.5, with TAE events |
| Map scripts | `script/mWW.luabnd.dcx.sdat` | WitchyBND, then any text editor | Lua 5.0 |
| Talk scripts | `script/talk/mWW.talkesdbnd.dcx.sdat` | None writes them yet | ESD |
| Effects | `sfx/*.ffxbnd.dcx` | WitchyBND (as XML) | Values only |
| Music, voice lines | `sound/ds_bgm_*` | Any audio editor | WAV, FLAC, Ogg Vorbis, Opus: see [Music](media.md#music) |
| Sound effects | `sound/ds_se_*` | None yet | |
| Movies | `movie/*.pam` | Any video tool that makes WebM | See [Movies](media.md#movies) |
| Cutscenes | `remo/scnNNNNNN.remobnd.dcx` | None yet | |
| Menu layouts | `menu/*.drb` | None yet | |
| The game's program | | A patch file, or a native plugin | See [Program patches](making-mods.md#program-patches) and [Native plugins](plugins.md) |

## Testing a change

Change a file in your mod's folder, then close the game and start it again. (**Restart now** on the Mods screen shows
only when the list of mods that are on changes.) The game reads the mods afresh at each start, so there is no cache
to clear. The log names the files each mod gives, and why it left any out: see
[Testing your mod](making-mods.md#testing-your-mod).
