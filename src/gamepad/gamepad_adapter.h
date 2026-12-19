/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */

#ifndef FALLOUT_GAMEPAD_ADAPTER_H
#define FALLOUT_GAMEPAD_ADAPTER_H

// Engine-side adapter for the fallout-gamepad library (architecture §4).
// Every entry point is a no-op until the hook tasks fill it in. With FALLOUT_GAMEPAD=0
// they are empty inline functions and the library is not linked.

#include <SDL.h>

#include <stdint.h>

#ifndef FALLOUT_GAMEPAD
#define FALLOUT_GAMEPAD 0
#endif

namespace fallout {

#if FALLOUT_GAMEPAD

void gamepadAdapterInit();
void gamepadAdapterExit();
// Returns true if the event was a controller event the engine must not see.
bool gamepadAdapterHandleEvent(const SDL_Event* event);
void gamepadAdapterTick();
void gamepadAdapterFocus(bool gained);
void gamepadAdapterTextInput(bool begin);
void gamepadAdapterTextField(int win, int x, int y, int maxLength);
// Pointer filter / placement (hooks 9 and 10). Return true if the pad owns the pointer.
bool gamepadAdapterFilterMouse(int* x, int* y);
bool gamepadAdapterPointerPosition(int* x, int* y);
void gamepadAdapterRenderOverlay(SDL_Renderer* renderer);
void gamepadAdapterSafePoint(int phase);
void gamepadAdapterMapChanged();
void gamepadAdapterScreenEnter(const char* tag);
void gamepadAdapterScreenLeave(const char* tag);
// FGP_API_VERSION of the linked library (0 when the layer is compiled out).
uint32_t gamepadAdapterApiVersion();

#else

inline void gamepadAdapterInit() {}
inline void gamepadAdapterExit() {}
inline bool gamepadAdapterHandleEvent(const SDL_Event*) { return false; }
inline void gamepadAdapterTick() {}
inline void gamepadAdapterFocus(bool) {}
inline void gamepadAdapterTextInput(bool) {}
inline void gamepadAdapterTextField(int, int, int, int) {}
inline bool gamepadAdapterFilterMouse(int*, int*) { return false; }
inline bool gamepadAdapterPointerPosition(int*, int*) { return false; }
inline void gamepadAdapterRenderOverlay(SDL_Renderer*) {}
inline void gamepadAdapterSafePoint(int) {}
inline void gamepadAdapterMapChanged() {}
inline void gamepadAdapterScreenEnter(const char*) {}
inline void gamepadAdapterScreenLeave(const char*) {}
inline uint32_t gamepadAdapterApiVersion() { return 0; }

#endif

// RAII screen tag for screens without a GameMode flag (hook 16).
class GamepadScreenScope {
public:
    explicit GamepadScreenScope(const char* tag)
        : _tag(tag)
    {
        gamepadAdapterScreenEnter(_tag);
    }
    ~GamepadScreenScope() { gamepadAdapterScreenLeave(_tag); }
    GamepadScreenScope(const GamepadScreenScope&) = delete;
    GamepadScreenScope& operator=(const GamepadScreenScope&) = delete;

private:
    const char* _tag;
};

} // namespace fallout

#endif /* FALLOUT_GAMEPAD_ADAPTER_H */
