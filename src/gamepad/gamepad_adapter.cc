/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */

#include "gamepad_adapter.h"

#if FALLOUT_GAMEPAD

#include <fallout_gamepad/fallout_gamepad.h>
#include <fallout_gamepad/fallout_gamepad_sdl2.h>

#include <vector>

#include "gamepad_ui.h"

namespace fallout {

// Skeleton: all entry points are inert. Hook tasks add behaviour.
void gamepadAdapterInit() {}
void gamepadAdapterExit() {}
bool gamepadAdapterHandleEvent(const SDL_Event*) { return false; }
void gamepadAdapterTick()
{
    gamepadUiDebugDumpTick();
}
void gamepadAdapterFocus(bool) {}
void gamepadAdapterTextInput(bool) {}
void gamepadAdapterTextField(int, int, int, int) {}
bool gamepadAdapterFilterMouse(int*, int*) { return false; }
bool gamepadAdapterPointerPosition(int*, int*) { return false; }
void gamepadAdapterRenderOverlay(SDL_Renderer*) {}
void gamepadAdapterSafePoint(int) {}
void gamepadAdapterMapChanged() {}
// Screen tags nest (a dialog box over the character editor); the innermost one wins.
static std::vector<const char*> gScreenTags;

void gamepadAdapterScreenEnter(const char* tag)
{
    gScreenTags.push_back(tag);
}

void gamepadAdapterScreenLeave(const char* tag)
{
    for (size_t i = gScreenTags.size(); i > 0; i--) {
        if (gScreenTags[i - 1] == tag) {
            gScreenTags.erase(gScreenTags.begin() + (i - 1));
            return;
        }
    }
}

const char* gamepadCurrentScreenTag()
{
    return gScreenTags.empty() ? nullptr : gScreenTags.back();
}

uint32_t gamepadAdapterApiVersion()
{
    return fgp_api_version();
}

} // namespace fallout

#endif
