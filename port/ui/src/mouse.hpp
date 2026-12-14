// Written for Demon's Souls. The mouse's side of the window (docs/41, sections 1.3 and 3.2): raw mouse input on the
// window's thread. While the game has the mouse, its buttons and wheel go to cellPad for the keyboard layout, and with
// mouse look on the cursor is hidden and held in the window. The camera's side is des_mouse_look in des_options.cpp,
// which takes the counts with des_mouse_take (des_ui.h).
#pragma once

#include <string>

namespace ui::mouse {

// Called first in the overlay's window procedure, on the window's thread, for every message the overlay sees. True
// when the message is consumed (*result is then the window procedure's return value): only WM_SETCURSOR while the
// cursor is held, and this module's own posted message.
bool wndproc(void* hwnd, unsigned msg, unsigned long long wp, long long lp, long long* result);

// A document of the UI opened or closed (the render thread, from frame; or at startup). While one is open the cursor
// is the UI's.
void set_ui_open(bool open);

// Once a presented frame (the render thread, first thing in frame): notices whether the game's camera is taking the
// counts, so the mouse is the game's only while the camera runs.
void on_frame();

// The game crashed: the cursor is let go at once (the crash handler's thread).
void release_now();

// The window's client area, in the units of the mouse positions its messages carry (pixels on Windows, SDL's points
// elsewhere). The window's thread.
void client_size(void* hwnd, int& width, int& height);

// A mouse button went down over the UI (true) or up (false): while one is held the window keeps the mouse, also
// outside it. The window's thread.
void hold_buttons(void* hwnd, bool down);

#ifndef _WIN32
// The cursor's shape over the UI (an SDL_SystemCursor), from RmlUi on the render thread: set on the window's thread.
void set_cursor(int shape);

// The desktop's clipboard, through SDL on the window's thread (SDL's clipboard calls belong to the thread that made
// the window; there X11 also answers other programs' paste requests). From RmlUi on the render thread. set_clipboard
// posts the text; get_clipboard asks for it and waits up to a quarter of a second. False when there is no window yet
// or no answer came: the caller keeps the menus' own copy then.
bool set_clipboard(const char* text);
bool get_clipboard(std::string& text);

// The on-screen keyboard for a text field of the menus, on Android (elsewhere the desktop's keyboard types into the
// window already, and this does nothing). From RmlUi on the render thread, each time a field shows its caret: on, with
// the field's box as fractions of the picture (x, y, w, h) and what it takes (kind: 0 text, 1 digits, 2 a password);
// off when the field lets the keys go. If the player put the keyboard away (Back), the next call shows it again.
void text_input(bool on, float x, float y, float w, float h, int kind);
#endif

// A menu of the game opened or closed (game_menu.cpp, the render thread). While one is open the mouse is the menu's:
// no mouse look, and the buttons and wheel do not go to the keyboard layout.
void set_game_menu(bool open);

// The UI drew its own cursor this frame (the sword, host.cpp), or not: while it does, the system's is hidden over the
// window's picture. The render thread, once a frame; the window's thread acts on a change.
void set_own_cursor(bool drawn);

}  // namespace ui::mouse
