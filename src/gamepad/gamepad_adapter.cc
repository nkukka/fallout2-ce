/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */

#include "gamepad_adapter.h"

#if FALLOUT_GAMEPAD

#include <fallout_gamepad/fallout_gamepad.h>
#include <fallout_gamepad/fallout_gamepad_sdl2.h>

namespace fallout {

// Skeleton: all entry points are inert. Hook tasks add behaviour.
void gamepadAdapterInit() {}
void gamepadAdapterExit() {}
bool gamepadAdapterHandleEvent(const SDL_Event*) { return false; }
void gamepadAdapterTick() {}
void gamepadAdapterFocus(bool) {}
void gamepadAdapterTextInput(bool) {}
void gamepadAdapterTextField(int, int, int, int) {}
bool gamepadAdapterFilterMouse(int*, int*) { return false; }
bool gamepadAdapterPointerPosition(int*, int*) { return false; }
void gamepadAdapterRenderOverlay(SDL_Renderer*) {}
void gamepadAdapterSafePoint(int) {}
void gamepadAdapterMapChanged() {}
void gamepadAdapterScreenEnter(const char*) {}
void gamepadAdapterScreenLeave(const char*) {}

uint32_t gamepadAdapterApiVersion()
{
    return fgp_api_version();
}

} // namespace fallout

#endif
