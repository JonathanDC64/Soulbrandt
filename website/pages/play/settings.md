# Settings

Open the menu with **F1** (or **L3 + R3** on a controller). Most settings apply right away; those that need a restart
ask first, and can restart the game for you. The tabs are Display, Picture, Game, Controls, Network, Interface and
About.

Everything added in 0.2.2 is off, or as in the original game, by default.

## Display

### Window

- **Display mode:** window, borderless fullscreen, or exclusive fullscreen on Windows. Alt+Enter switches.
- **Renderer:** DirectX 12 or Vulkan. Windows starts on DirectX 12, except with a GeForce GTX 10 series card or older,
  which starts on Vulkan. Linux starts on Vulkan.
- **Aspect ratio:** 16:9, 16:10 for the Steam Deck's screen, **ultrawide** 21:9 and 32:9, or Match the display.

### HDR

- **HDR** on HDR displays, with settings for brightness, peak and shadows. On Linux: a Steam Deck OLED in Game Mode,
  or a desktop with HDR on for the display (KDE Plasma 6). If the picture stays SDR, the row says why.

### Frame rate

- **Frame rate:** 30 (the original), 60, 120, 144, 165 or 240 fps, a number of your own, or unlocked. The game's
  timing is fixed so it still plays the way it should. Above 60 fps is less tested.
- **Cutscene frame rate:** cutscenes play at your frame rate, with their camera smoothed. Pick 30 fps for the
  original's.
- **V-sync** on or off, **Even frames** for smooth motion, and G-Sync or FreeSync.
- **Frame rate counter**, with a graph of frame times if you like, and where it sits. Off by default. With frame
  generation on it shows the frames you see, and the game's own rate beneath them.

## Picture

### Sharpness

- **Render resolution** from 50% (for handhelds) up to 300% (4K). 100% is the default.
- **Scaling filter:** Bilinear or a Sharp one.
- **HUD and menus:** Render resolution (the default), or Window resolution, which draws the HUD, menus and text sharp at
  the window's size when the 3D picture is drawn smaller.
- **Anti-aliasing:** Off (the default), FXAA or SMAA. The Upscaler replaces it while it is on.
- **Upscaler:** Off (the default), TAA, FSR 3.1 or DLSS. Under it, while it is on:
    - **Quality:** how big the 3D picture is drawn before it is scaled to the window: Ultra Performance (33%),
      Performance (50%), Balanced (58%), Quality (67%) or Native (100%, which is DLAA with DLSS). Native is the
      default.
    - **Sharpness:** Default (each upscaler's own), or 0 to 100% in steps of 10.
    - **DLSS model:** Auto (the default), Transformer (K), Transformer 2 (M), CNN (E) or NVIDIA's default. Only with
      DLSS.
    - **Drawing:** a line that says what is drawing and at what size.
- **Frame generation:** Off (the default), FSR 3.1 or DLSS. It makes extra frames between the game's own, so motion
  looks smoother. Under it, while it is on:
    - **Amount:** Auto (the default), 2x, 3x or 4x. FSR 3.1 makes 2x; DLSS what your card can.
- **NVIDIA Reflex:** Off (the default), On or On + Boost. On an NVIDIA card with DLSS frame generation, it cuts the
  delay frame generation adds.
- **Preview:** on Frame generation and Amount, the menu steps aside to show the game while frame generation keeps
  making frames, so you can judge the result.

### Textures

- **Texture filtering** (Original, Nearest, Bilinear or Trilinear), **Anisotropic filtering** up to 16x, and
  **Mipmaps**.

### Shadows

- **Shadow resolution:** With render resolution (the default, the game's 2048), 2048, 4096 or 8192. Integrated graphics
  stop at 4096.
- **Shadow edges:** Original (the default) or Soft.

### Effects

- **Depth of field** and **Motion blur** can be turned off. Motion blur also has **Camera and objects**, which blurs
  what moves on its own, such as enemies and swings. Camera is the default.
- **Sharp hair** (with Depth of field on): stops the blur from smearing hair and other thin edges against the sky.
  Off by default.
- **Bloom:** 0 to 200%, in steps of 10. 100% is the game's glow (the default); lower dims it, Off removes it.
- **Effects quality:** Original (the default) or High, which draws depth of field and motion blur at the render
  resolution.
- **Ambient occlusion:** Off (the default), On, or On, full strength. Soft shade in corners and where things meet
  the ground. **Ambient occlusion quality** (Low, Medium, High or Ultra; Medium is the default) shows when it is on.
- **Contact shadows:** Off (the default) or On. Small sharp shadows where feet and props meet the surface.

### Upscalers and frame generation

What runs where:

- **TAA** runs on any graphics card.
- **FSR 3.1** runs on any graphics card, on Windows, Linux and the Mac.
- **DLSS** needs an NVIDIA RTX card, on Windows and Linux. DLSS frame generation needs an RTX 40 series or newer.
  DLSS is not on the Mac: the row shows it locked, with the reason.
- **Frame generation needs an upscaler on:** any of them for FSR 3.1; FSR 3.1 or DLSS for DLSS.

The files:

- They are downloaded when you pick the option, and are never in the zip. Setup can also get them (see
  [Getting started](index.md)).
- On Windows the game asks, then gets AMD's files. On Linux and the Mac it gets our own FSR 3.1 builds.
- For DLSS, the game shows NVIDIA's licence page first. Decline downloads nothing.
- Until the files are there, TAA runs, and the row says why.

These options cost frame rate, most on integrated graphics and handhelds.

## Game

- Skip the logos and the opening movie, and go straight into your last save.
- **At the Nexus statue** in front of where you wake (each off by default, in Settings > Game):
    - **Stat respec:** your stats go back to your class's, and the souls your levels cost come back to spend again.
    - **Change appearance**, **name** or **body.** Armour the new body can't wear comes off and stays in your
      inventory.
    - **Change tendency** of any world, or your character's.
- **Use several souls at once,** as Drop does. On by default.
- **Escaped crystal lizards come back** the next time their area loads. Off by default, as in the original.
- **More than four characters**: make as many as you like, and Load Game lists them all, four rows at a time,
  scrolling and wrapping around. The ones past four are kept in a folder next to the save folder. Off by default.
- **Language** (Settings > Game > Language). The European disc has English, French, German, Spanish and Italian,
  plus Japanese, Chinese (Traditional) and Korean; the US disc has English and Japanese; the Asian disc has English,
  Chinese (Traditional) and Korean. A change needs a restart.

### HUD

Move, resize, hide or show each part of the HUD, change its size, and choose where it goes on wide screens. **Button
icons** show the controller you're using, a Steam Deck's among them, or your keys.

## Controls

- **Controllers:** Xbox, DualSense, DualShock 4, Switch Pro, Switch 2 Pro (over USB), 8BitDo, the Steam Controller
  and most other gamepads, over USB or Bluetooth, with vibration. With several connected, **Automatic** plays the
  one you used last and shows its buttons, or you can pick one (Settings > Controls > Controller).
- **Keyboard and mouse,** laid out like the Souls games on PC. Turn on **Mouse look** in Settings > Controls to turn
  the camera with the mouse.
- **Keyboard and mouse with a gamepad:** on a Steam Deck, and with a Steam Controller while Steam runs in the
  background, keys and the mouse stay out of the game, because Steam presses keys for the controller too. Set it to
  **On** to use a keyboard on a docked Deck. Automatic by default.
- **Change Buttons:** each action can have a 2nd button, such as a back button or paddle. It opens on the tab of the
  device you last used.
- **Same buttons as the game:** the port's own menus take the buttons you set, as the game's menus do. On by default.
- **Keys 1 to 5** switch straight to the item in each item slot, without using it.
- **Forward attack** (the kick) can go on a key or button of its own, so attacking never kicks by accident. Off by
  default.
- **Deadzones** for each stick, with a live picture of the stick; an axial deadzone and smoothing for a stick that
  trembles.
- **Camera** (Settings > Controls > Camera): whether it follows your movement, whether walls turn it, and whether
  lock-on with no target turns it. As in the original by default.
- **Free camera:** the developers' camera, to fly around with time stopped or running (Settings > Controls >
  Camera). Off by default. Online play and co-op stay on while it's on, so friends can use it together.
- **Roll in any direction while locked on.** On by default; turn off **Roll toward the stick** for the original's four
  directions.
- **The mouse in the game's own menus:** point and click. Experimental, and off by default.

## Network

Online play, seamless co-op and the **Discord** status, which shows that you're playing, the area you're in and whether
you're online. See [Online and co-op](online.md).

## Interface

- Two looks for the menus: **DeS UI**, in the style of the game's pause menu (the default), and **Alpha UI**
  (Settings > Interface > Menu look). **UI scale** makes them bigger or smaller.
- Trophies, with pop-ups and a tune from the game.
