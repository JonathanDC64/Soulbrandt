# Getting started

## What you need

- **Your own copy of Demon's Souls for the PS3**, as a folder with `PS3_GAME` in it:

    | Version | Title ID | What it needs |
    |---|---|---|
    | US disc | BLUS30443 | version 1.00 |
    | European disc | BLES00932 | version 1.00 |
    | Japanese disc | BCJS30022 | its 1.04 update |
    | Asian disc | BCAS20071 | its 1.04 update |
    | US PlayStation Store | NPUB30910 | installed in RPCS3 |
    | European PlayStation Store | NPEB01202 | installed in RPCS3 |

    The update for the Japanese and Asian discs can be a folder or a `.pkg` file, which setup has RPCS3 install.
    Setup can't read ISO files yet.

- **RPCS3**, the free PS3 emulator. Setup uses it to prepare the game's files. You don't need the PS3 system
  software. If your game files are already prepared, setup can use them as they are, and shows how.
- **Windows 10 or 11** (64-bit) with a graphics card that supports DirectX 12, or **Linux**, or a **Mac** with Apple
  silicon on macOS 13.3 or later (less tested). See [Linux and Mac](linux-and-mac.md).
- **A processor with SSE4.1**, which most have since about 2011.
- **An internet connection during setup.** Setup downloads a compiler and Python (about 60 MB on Windows, about
  130 MB on Linux). If a download fails, setup says why, and gives the file's address and the folder to put your own
  copy in.

## Setup

1. Download the zip for Windows (`Soulbrandt-X.Y.Z-windows.zip`) or the tarball for Linux
   (`Soulbrandt-X.Y.Z-linux.tar.xz`) from the
   [Releases](https://github.com/JonathanDC64/Soulbrandt/releases) page, and unpack it into a folder of its own. On
   a Mac, unzip `Soulbrandt-X.Y.Z-macos.zip`: it holds the app. (Up to 0.2.1 the files are named
   `DemonsSoulsRecomp-X.Y.Z-...`.)
2. Start `Soulbrandt.exe` (on Linux `Soulbrandt`, on a Mac `Soulbrandt.app`). Setup opens.
3. Pick how setup gets your game's files:
    - **Import from RPCS3**: setup finds the game in RPCS3's list and prepares its files with RPCS3. It can bring your
      save, trophies and some settings across too.
    - **I have decrypted files**: for game files that are already prepared: your disc copy, plus the 27 prepared
      files (`EBOOT.elf` and the `.sdat` files).
    - **Show me how**: step by step, with free tools only.
4. Start the build. It runs on your PC and can take a while; setup shows an estimate first. You can stop it and carry
   on later. It needs about 4 GB free where it builds; press **Change** next to **Build folder** to build on another
   drive. On Linux that drive must be formatted for Linux (not FAT32 or exFAT).
5. Pick a preset: **Original** plays as on the PS3; **Enhanced** sets 60 fps, a resolution that fits your display,
   SMAA, 16x anisotropic filtering, the sharp scaling filter, borderless fullscreen, and HDR when Windows has HDR on
   for your display. Then a few choices and your online name.
   Setup may also offer an optional page, **NVIDIA and AMD files**, with the files FSR 3.1 and DLSS need. Tick what
   you want and press **Download**, or press **Skip**: nothing is downloaded unless you tick it, and the game asks
   when you first pick FSR 3.1 or DLSS. You can change anything later in Settings.

Then press **Play**.

!!! note "Windows protected your PC"
    Windows may warn you the first time you start `Soulbrandt.exe`, because the program isn't signed yet. Click
    **More info**, then **Run anyway**.

## Where your files go

Your settings, logs, saves, shader cache and setup's build go in one folder:

| System | Folder |
|---|---|
| Windows | `%LOCALAPPDATA%\Soulbrandt` |
| Linux | `~/.local/share/Soulbrandt` |
| Mac | `~/Library/Application Support/Soulbrandt` |

Files an earlier version keeps in its own places stay where they are and are still used. Nothing is moved or
deleted. If you unpack a new version into another folder, its start screen offers to copy the saves from the earlier
one.

**A portable install:** put an empty file named `portable.txt` next to `Soulbrandt.exe` before its first start. Your
files then stay inside the program's folder, and you can move or rename it. It must be a folder you can write to,
not one under Program Files.

## Updates

The game checks for a new version at start and asks before changing anything. Your saves and settings are kept, and
you can go back one version. After an update, setup builds the game once more, as on the first start. The Mac app doesn't update itself: download the new app and put it in place of the old
one.

## The menu

Press **F1** at any time to open the menu (on a controller, **L3 + R3**, or Select + Start: Settings > Interface >
Gamepad menu buttons). Most settings apply right away, and each one has a short help text. See
[Settings](settings.md).
