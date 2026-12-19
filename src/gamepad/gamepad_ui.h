/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */

#ifndef FALLOUT_GAMEPAD_UI_H
#define FALLOUT_GAMEPAD_UI_H

// UI enumeration for the fallout-gamepad host callbacks (enum_windows / enum_elements),
// built on windowManagerVisit(), plus the FGP_DEBUG_DUMP_UI debug aid.

#include "gamepad_adapter.h"

#if FALLOUT_GAMEPAD

#include <fallout_gamepad/fallout_gamepad.h>

namespace fallout {

// Host callback signatures (fgp_host.enum_windows / enum_elements). Return the number written.
int gamepadUiEnumWindows(void* user, fgp_ui_window* out, int cap);
int gamepadUiEnumElements(void* user, int32_t windowId, fgp_ui_element* out, int cap);

// Innermost GamepadScreenScope tag, or nullptr.
const char* gamepadCurrentScreenTag();

// Called every input tick: writes the FGP_DEBUG_DUMP_UI file once the screen tag has settled.
void gamepadUiDebugDumpTick();

} // namespace fallout

#endif

#endif /* FALLOUT_GAMEPAD_UI_H */
