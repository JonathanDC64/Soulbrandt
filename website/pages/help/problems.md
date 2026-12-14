# Common problems

## Setup

**Windows says "Windows protected your PC."** The program isn't signed yet. Click **More info**, then **Run anyway.**

**Setup can't start RPCS3.** If RPCS3 is set to run as administrator, setup cannot start it: untick that in
`rpcs3.exe`'s Properties.

**My game isn't found, or isn't supported.** Setup needs a folder with `PS3_GAME` in it: the US or European disc at
version 1.00, or the Japanese or Asian disc with its 1.04 update. It can't read ISO files yet. The Japanese
PlayStation Store version (NPJA00102) and the US demo don't work. See [Getting started](../play/index.md).

**A download fails during setup.** Setup says why, and gives the file's address and the folder to put your own copy
in.

**The build stops on Linux.** The build folder must be on a drive formatted for Linux, not FAT32 or exFAT. Press
**Change** next to **Build folder** to pick another.

**A portable install doesn't start.** Its folder must be one you can write to, not one under Program Files.

## Playing

**Pauses when a new area loads, on Linux.** Vulkan couldn't start, so the game fell back to its older renderer,
which compiles shaders as it goes. Check your Vulkan driver.

**Only the HUD shows on Intel HD or UHD graphics, on Vulkan.** Intel's older driver may draw only the HUD over a flat
colour. Use Settings > Display > Renderer and pick D3D12.

**I picked FSR 3.1 or DLSS but TAA runs.** The files aren't there yet, and the row says why. Pick the option again to
get them.

**DLSS makes no frames.** An old NVIDIA driver may do that, and the row says so. Update the NVIDIA driver, or pick TAA or FSR 3.1.

**The frame rate drops with the new graphics options.** Ambient occlusion, motion blur with objects, frame generation
and the other new options cost frame rate, most on integrated graphics and handhelds. Turn on only what your PC holds.

**The Mac version, and FSR 3.1 and frame generation on the Mac and Linux, have had little play.** Report what you find
(F1 > Report an issue), and tell us when it works too.

**A Steam Deck ignores the keyboard.** Keys and the mouse stay out of the game while the Deck's controls are on.
To use a keyboard on a docked Deck, set **Keyboard and mouse with a gamepad** to **On** (Settings > Controls).

**A controller's back buttons do nothing.** They work when the controller reports them to the game; not every
controller does.

## Online

**I play offline though Online is on.** A mod that changes how the game plays is on: the notice at start, and the Mods
screen, name it. Turn it off and restart to play online. Seamless co-op still works with it.

**I never meet RPCS3 players.** They use other servers.

## Mods

**A mod is under Needs attention.** Its card says what is wrong and what to do. See
[Using mods](../modding/index.md#needs-attention).

**A loading screen never ends with a mod on.** The mod may have reached one of the game's limits: the Mods screen
and the log say which. See [Memory and limits](../modding/limits.md).

**A mod's change doesn't show.** A mod higher in the list may replace that file: its card says "Move this mod up to
use its own."
