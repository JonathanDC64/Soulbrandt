// Written for Demon's Souls. Android only: buttons and sticks on the screen, for playing without a controller (Settings,
// Controls, Touch controls: Automatic shows them while no controller is connected, On always, Off never). Drawn in the
// overlay document (overlay.hpp), and given to the game as port 0's pad by the runtime (cellPad_host_touch).
//
// The window's thread hands every finger here (WM_RSX_FINGER: on_finger). The layout is docs/204's action arc: R1
// under the right thumb with Circle, R2, L1 and L2 round it and Cross, Square and Triangle further out, lock-on (R3)
// above, the D-pad as four words on the left edge (L. Hand, R. Hand, Spell, Item), Select, Start and Menu at the top.
// A finger that goes down on a button is that button's until it lifts. Elsewhere on the lower left it is the stick,
// placed where it came down (pushed past its ring it holds Circle, the run, when Run with the touch stick is on).
// Anywhere else it turns the camera as the mouse does (des_touch_look_take, for mouse look's des_mouse_look), and two
// quick taps there lock on. The Menu button opens this UI's menu, as F1 does. A press buzzes (GameActivity.buzz)
// unless Touch buzz is off; Touch controls opacity fades them all.
// While a menu of the game is up the fight's controls go: a tap there clicks (the mouse in the game's menus, which the
// controls turn on: des_touch_controls_on), a drag up or down is the wheel, and a Back button (Circle) shows. Every
// finger is the mouse while the controls are hidden, as SDL's own touch-to-mouse was (one at a time).
//
// Everything here is empty off Android: on_finger takes no finger there.
#pragma once

#include <functional>

namespace Rml {
class ElementDocument;
}

namespace ui::touch {

// A finger event from the window's thread (WM_RSX_FINGER's wp and lp; clientW and clientH: the drawable's size, to
// scale lp to the UI's buffer; 0 for the same). send(msg, wp, lp) gives the window a message: WM_MOUSEMOVE,
// WM_LBUTTONDOWN and WM_LBUTTONUP with the finger's lp for the fingers that are the mouse, and F1's WM_KEYDOWN and
// WM_KEYUP for the Menu button. True: the finger is taken (always, on Android); false: leave it to SDL's mouse.
bool on_finger(unsigned long long wp, long long lp, int clientW, int clientH,
    const std::function<void(unsigned msg, unsigned long long wp, long long lp)>& send);

// Once per UI frame (the UI's thread), with the overlay document: decides whether the controls show, makes and places
// them, and shows what is held. menu_open: a menu of this UI is up (the controls wait under it). Going hidden lets
// go of every control.
void update(Rml::ElementDocument* overlay, bool menu_open);

// The controls show now, or would with the frame's update: keeps the UI awake each frame. The UI's thread (it looks at
// the setting at most every quarter second, and at the pads about once a second).
bool visible();

}  // namespace ui::touch
