// Written for Demon's Souls. Android only: a notice when the phone gets hot (docs/202). Android says how hot it is
// (the thermal status, Android 11 and later); at "severe", where phones slow down to cool off, a toast says so, and
// with a frame rate above 30 it suggests 30. Nothing is changed by itself. Shown again only after the phone cooled
// below severe, and at most once every 10 minutes. DES_HEAT_FAKE=<0-6> (diagnostic) stands in for the status.
// Everything here is empty off Android.
#pragma once

namespace ui::heat_notice {

// The notice waits to be shown (it wakes the UI). Looks at the status about every 2 seconds; cheap otherwise, for
// the frame hook's sleep check.
bool pending();
// Shows the waiting notice as a toast (the UI is awake).
void show();
// No UI to show it with: dropped.
void discard();

}  // namespace ui::heat_notice
