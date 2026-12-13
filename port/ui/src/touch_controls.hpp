// Written for Demon's Souls. Android only: buttons and sticks on the screen, for playing without a controller (Settings,
// Controls, Touch controls: Automatic shows them while no controller is connected, On always, Off never). Drawn in the
// overlay document (overlay.hpp), and given to the game as port 0's pad by the runtime (cellPad_host_touch).
//
// The window's thread hands every finger here (WM_RSX_FINGER: on_finger). A finger that goes down on a button is that
// button's until it lifts. Elsewhere on the left of the screen it is the left stick, on the right the camera stick: each
// is placed where the finger came down, and the finger's offset from there is the stick. The Menu button opens this
// UI's menu, as F1 does (the controller's chord needs L3). Any other finger does nothing while playing, as the mouse's
// clicks would reach the game. In the game's own menus a finger off the controls is the
// mouse, and so is every finger while the controls are hidden, as SDL's own touch-to-mouse was (one at a time).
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
