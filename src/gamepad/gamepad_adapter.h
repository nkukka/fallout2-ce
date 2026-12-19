/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */

#ifndef FALLOUT_GAMEPAD_ADAPTER_H
#define FALLOUT_GAMEPAD_ADAPTER_H

// Engine-side adapter for the fallout-gamepad library (architecture §4).
// With FALLOUT_GAMEPAD=0 every entry point is an empty inline function and the library is not
// linked.

#include <SDL.h>

#include <stdint.h>

#ifndef FALLOUT_GAMEPAD
#define FALLOUT_GAMEPAD 0
#endif

namespace fallout {

struct Object;

// Safe-point phases (same values as the library's fgp_phase).
enum GamepadPhase : int {
    kGamepadPhaseWorld = 1,
    kGamepadPhaseCombatTurn = 2,
    kGamepadPhaseWorldmap = 4,
};

#if FALLOUT_GAMEPAD

void gamepadAdapterInit();
void gamepadAdapterExit();
// Returns true if the event was a controller event the engine must not see.
bool gamepadAdapterHandleEvent(const SDL_Event* event);
void gamepadAdapterTick();
void gamepadAdapterFocus(bool gained);
void gamepadAdapterTextInput(bool begin);
void gamepadAdapterTextField(int win, int x, int y, int maxLength);
// Pointer filter (hook 9). x/y are what _mouse_info passes to _mouse_simulate_input (a delta in
// relative mode, else absolute); buttons bit 0 = left, bit 1 = right. Returns true and replaces
// all five values while the pad owns the pointer.
bool gamepadAdapterFilterMouse(int* x, int* y, int* buttons, int* wheelX, int* wheelY);
// Pointer placement (hook 10): the placed hotspot while the pad owns the pointer.
bool gamepadAdapterPointerPosition(int* x, int* y);
void gamepadAdapterRenderOverlay(SDL_Renderer* renderer);
void gamepadAdapterSafePoint(int phase);
void gamepadAdapterMapChanged();
void gamepadAdapterScreenEnter(const char* tag);
void gamepadAdapterScreenLeave(const char* tag);
// FGP_API_VERSION of the linked library (0 when the layer is compiled out).
uint32_t gamepadAdapterApiVersion();
// True while the library hid the engine cursor (set_engine_cursor): the pointer still moves and
// clicks, only its drawing (mouse.cc) and the map's hex cursor (game_mouse.cc) are suppressed.
bool gamepadAdapterCursorSuppressed();
// The pad owns the pointer right now (the click in flight is a gamepad one).
bool gamepadAdapterPointerOwned();
// The map's hex cursor drew this AP text ("3", "X", "") on this tile (game_mouse.cc): the native
// preview, reported in the host JSON ("hex_cursor") for the M02 combat destination checks.
void gamepadAdapterNoteHexPreview(int tile, const char* apText);
// X01: the player starts an attack on `defender` (combat.cc _combat_attack; any input route).
void gamepadAdapterNoteAttack(Object* defender, int hitLocation);

#else

inline void gamepadAdapterInit() {}
inline void gamepadAdapterExit() {}
inline bool gamepadAdapterHandleEvent(const SDL_Event*) { return false; }
inline void gamepadAdapterTick() {}
inline void gamepadAdapterFocus(bool) {}
inline void gamepadAdapterTextInput(bool) {}
inline void gamepadAdapterTextField(int, int, int, int) {}
inline bool gamepadAdapterFilterMouse(int*, int*, int*, int*, int*) { return false; }
inline bool gamepadAdapterPointerPosition(int*, int*) { return false; }
inline void gamepadAdapterRenderOverlay(SDL_Renderer*) {}
inline void gamepadAdapterSafePoint(int) {}
inline void gamepadAdapterMapChanged() {}
inline void gamepadAdapterScreenEnter(const char*) {}
inline void gamepadAdapterScreenLeave(const char*) {}
inline uint32_t gamepadAdapterApiVersion() { return 0; }
inline bool gamepadAdapterCursorSuppressed() { return false; }
inline bool gamepadAdapterPointerOwned() { return false; }
inline void gamepadAdapterNoteHexPreview(int, const char*) {}
inline void gamepadAdapterNoteAttack(Object*, int) {}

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
