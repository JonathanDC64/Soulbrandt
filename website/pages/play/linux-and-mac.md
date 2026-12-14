# Linux and Mac

## Linux

Each release includes a Linux download. It needs x86-64 Linux with glibc 2.35 or newer, a Vulkan driver, `tar`, and
`curl` or `wget` (or `python3`). Nothing else needs installing. The game renders on Vulkan, and setup prepares its
shaders.

If Vulkan can't start, the game falls back to its older renderer on vkd3d (DirectX 12 on Vulkan), which compiles
shaders as it goes, with long pauses when a new area loads.

Linux is newer and less tested than Windows. Players run it on desktop Linux and on the Steam Deck.

### Steam Deck

- The game runs best with **Manual GPU Clock Control** at **800 MHz** and the **Thermal Power (TDP) Limit** at
  **15 W** (Quick Access menu > Performance).
- Keys and the mouse stay out of the game while the Deck's controls are on, because Steam's desktop layout presses
  them too. To use a keyboard on a docked Deck, set **Keyboard and mouse with a gamepad** to **On** (Settings >
  Controls).
- The same goes for a Steam Controller when Steam runs but didn't start the game, on Windows too.

## Mac

From 0.2.1 each release includes a native app for Macs with Apple silicon (M1 or newer) on macOS 13.3 or later.
Intel Macs aren't supported.

!!! warning "Less tested"
    The Mac version has had much less play than Windows and Linux, so expect more rough edges. Please
    [report](../help/index.md) what you find, including when it works.

The app isn't signed with an Apple account, so the first time macOS refuses to open it. Open System Settings >
Privacy & Security and choose **Open Anyway** (macOS 15 and later), or Control-click the app and choose **Open**
(macOS 13 and 14). You only do this once.

Setup works as on Windows and Linux, and finds RPCS3's Mac app. The game renders on Vulkan through MoltenVK, which
comes inside the app. The app doesn't update itself: when a new version is out, download its app and put it in place
of the old one.

[Mods](../modding/index.md) work as on Windows and Linux, in `~/Library/Application Support/Soulbrandt/mods`. Music,
voice lines and movies in open formats play too: the app carries the same FFmpeg libraries as the Windows and Linux
downloads. [Native plugins](../modding/plugins.md) are the exception: they are Windows and Linux only, and a Mac
doesn't load them.

On a Mac, a held key repeats instead of opening the accents menu, and the pointer is where you point in setup and the
menus.

## On both

- **FSR 3.1** upscaling and frame generation work on Linux and the Mac (Settings > Picture > Upscaler and Frame
  generation). The game downloads our own builds when you pick them, and they are never in the zip. They have had
  little play on either system: please report what you find.
- **DLSS** works on Linux with an NVIDIA RTX card. It is not on the Mac: the row shows it locked.
- **Copy and paste** in the menus use the desktop's clipboard, so the co-op code can be pasted into Discord.
