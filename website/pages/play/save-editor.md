# Save editor (community tool)

A save editor for Soulbrandt characters is made by a player, outside this project:
[soulbrandt-des-save-editor](https://github.com/tojala1998/soulbrandt-des-save-editor). It is not part of
Soulbrandt, and this project doesn't maintain or support it: report problems with it to its author (see below), not
here.

It was written for Soulbrandt's own save files and the US disc (BLUS30443).
[Its README](https://github.com/tojala1998/soulbrandt-des-save-editor#readme) lists the Soulbrandt versions it has
been tested on. It changes a character's name, class, stats, souls, tendency, equipment (with upgrade levels and
paths), items, Thomas's stockpile, and learned and memorized spells.

- Close the game before you save. Before it overwrites a file, the editor asks you to confirm and keeps a dated copy
  of the old file in its backups folder.
- It edits one character file at a time (`USER.DAT`, `2USER.DAT`, `102USER.DAT` and so on, in the save folder under
  `gamedata`). Seamless co-op characters are in `savedata-coop`. After an edit, load and save the character once in
  the game, and the game updates its character list.
- It builds what it needs from your game folder the first time you run it (it finds the folder from Soulbrandt's log,
  or asks you to pick it). It includes no game data.
- It's a Windows program that needs the .NET 8 Desktop Runtime.
- To report a problem, use *Help > Report a bug...* in the editor: the report goes privately to the editor's author,
  and no GitHub account is needed. Feature requests go to
  [its issues](https://github.com/tojala1998/soulbrandt-des-save-editor/issues).

!!! warning "Back up your saves first"
    Edits the game doesn't expect can make a character unusable. Copy your save folder somewhere safe before you
    use any save editor.
