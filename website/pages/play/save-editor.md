# Save editor (community tool)

A save editor for Soulbrandt characters is made by a player, outside this project:
[soulbrandt-des-save-editor](https://github.com/tojala1998/soulbrandt-des-save-editor). It is not part of
Soulbrandt, and this project doesn't maintain or support it. Problems with it go to
[its issues](https://github.com/tojala1998/soulbrandt-des-save-editor/issues).

It was written for Soulbrandt's own save files and tested on Soulbrandt 0.2.1 with the US disc (BLUS30443). It
changes a character's name, class, stats, souls, tendency, equipment (with upgrade levels and paths), items, and
learned and memorized spells.

- Close the game before you save. Before it overwrites a file, the editor asks you to confirm and puts a dated copy
  of the old file in a `Backups` folder beside it.
- It edits one character file at a time (`USER.DAT`, `2USER.DAT`, `102USER.DAT` and so on, in the save folder under
  `gamedata`). Seamless co-op characters are in `savedata-coop`. It doesn't edit the list file (`04USER.DAT`): load
  and save the character once in the game, and the game updates the list.
- It makes its own item list from your game folder the first time you run it (it finds the folder from Soulbrandt's\n  log, or asks you to pick it). It includes no game data.
- It's a Windows program that needs the .NET 8 Desktop Runtime.

!!! warning "Back up your saves first"
    Edits the game doesn't expect can make a character unusable. Copy your save folder somewhere safe before you
    use any save editor.
