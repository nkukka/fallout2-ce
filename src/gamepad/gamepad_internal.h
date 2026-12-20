/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */

#ifndef FALLOUT_GAMEPAD_INTERNAL_H
#define FALLOUT_GAMEPAD_INTERNAL_H

// Shared between the adapter's translation units. Not used by engine files.

#include "gamepad_adapter.h"

#if FALLOUT_GAMEPAD

#include <stddef.h>
#include <stdint.h>

#include <string>

#include <fallout_gamepad/fallout_gamepad.h>

namespace fallout {

// The library context, or nullptr when the layer failed to start.
fgp_ctx* gamepadContext();

// ---- gamepad_queries.cc: state, keys, actions, named queries ----
void gamepadRegisterConditions(fgp_ctx* ctx);
void gamepadGetState(void* u, fgp_host_state* out);
int32_t gamepadResolveKey(void* u, const char* name);
int32_t gamepadResolveAction(void* u, const char* name);
void gamepadInjectKey(void* u, int32_t key, int32_t down);
int gamepadPerform(void* u, const fgp_command* cmd);
void gamepadInterceptActions(void* u, int32_t on);
int gamepadQueryInt(void* u, const char* name, int32_t arg, int32_t* out);
// ---- gamepad_screens.cc: keys and queries of the Save/Load, Preferences and message-box graphs ----
bool gamepadScreensResolveKey(const char* name, int32_t* key);
bool gamepadScreensQueryInt(const char* name, int32_t arg, int32_t* out);
// Bit of the adapter's own "text_input" condition (set between begin/endTextInput).
void gamepadSetTextInputActive(bool active);

// ---- gamepad_walk.cc: walk primitives (W01) ----
struct GamepadWalkStats {
    int moves = 0;
    int lastMoveTile = -1;
    int lastMoveFrom = -1;
    int lastMoveResult = 0; // dudeMoveToTile: 0 registered, -1 refused
    int stops = 0;
    int lastStopFrom = -1;
    int lastStopResult = 0; // animationStopAtNextTile: 1 shortened, 0 cleared, -1 not moving
    int pathQueries = 0;
    uint32_t lastPathUs = 0;
    uint32_t maxPathUs = 0;
    uint64_t totalPathUs = 0;
};
const GamepadWalkStats& gamepadWalkStats();
// Player tile, hot point, flags, AP and camera tile; leaves the -1 defaults off the hex map.
void gamepadWalkFillState(fgp_host_state* out);
// FGP_CMD_MOVE_TO_TILE and FGP_CMD_STOP_MOVE.
int gamepadWalkPerform(const fgp_command* cmd);
int gamepadQueryTile(void* u, int32_t tile, fgp_tile_info* out);
int32_t gamepadScreenToTile(void* u, int32_t x, int32_t y);
int gamepadQueryPath(void* u, int32_t toTile, fgp_path* out);
bool gamepadTileInScrollBounds(int tile);
// Map generation: bumped on map load (gamepadAdapterMapChanged), map or elevation change.
uint32_t gamepadMapGeneration();
void gamepadNoteMapLoaded();

// ---- gamepad_world.cc: objects, highlight, engine cursor (C01) ----
int gamepadEnumObjects(void* u, uint32_t filter, fgp_object* out, int cap);
int gamepadQueryObject(void* u, fgp_handle h, fgp_object* out);
int gamepadQueryTarget(void* u, fgp_handle h, fgp_target_info* out);
void gamepadSetObjectHighlight(void* u, fgp_handle h, int32_t style);
void gamepadForgetHighlights();
void gamepadSetEngineCursor(void* u, int32_t visible, int32_t mode);
// query_tile's occupant: the topmost candidate object on the tile (not the player), or 0.
fgp_handle gamepadTileOccupant(int tile);
// Action wheel (Q01): the verbs of the engine's long-click action menu for an object, its menu
// art as RGBA, and query_handle("player").
int gamepadQueryObjectActions(void* u, fgp_handle h, fgp_radial_item* out, int cap);
int gamepadFetchIcon(void* u, int32_t icon, void** px, int32_t* w, int32_t* h);
// Wheel slot art by name (query icon.<name>): the fetch_icon id, -1 when unknown.
int gamepadIconByName(const char* name);
int gamepadQueryHandle(void* u, const char* name, fgp_handle* out);
// FGP_CMD_INTERACT / FGP_CMD_LOOK / FGP_CMD_RADIAL_PICK on cmd->target (A01, Q01): the native
// click and action-menu paths.
int gamepadWorldPerform(const fgp_command* cmd);
// rasterize_text: the engine's font as RGBA8 with a one-pixel shadow (A01 hint bar).
int gamepadRasterizeText(void* u, const char* utf8, int32_t font, uint32_t rgba, void** px, int32_t* w, int32_t* h);
// Host JSON lines for the world (world_active, cursor_suppressed, hex_cursor).
void gamepadWorldHostJson(std::string* s);
// Use-on targeting (U01): query_text "use.mode" / "use.label" (-1 = not a use query) and the
// cancel_use host action.
int gamepadUseQueryText(const char* name, char* out, int32_t cap);
bool gamepadUseCancel();
int gamepadQueryText(void* u, const char* name, int32_t arg, char* out, int32_t cap);

// ---- gamepad_worldmap.cc: world map (WM1, hook 17) ----
int gamepadQueryWorldmap(void* u, fgp_worldmap_info* out);
int gamepadEnumMapPoints(void* u, fgp_map_point* out, int cap);
// The world map's own loop is running (not the town map).
bool gamepadWorldmapUp();
// FGP_CMD_WORLDMAP_TRAVEL, and FGP_CMD_STOP_MOVE while the world map is up (stop travelling).
int gamepadWorldmapPerform(const fgp_command* cmd);
bool gamepadWorldmapQueryInt(const char* name, int32_t arg, int32_t* out);
void gamepadWorldmapHostJson(std::string* s);

// ---- gamepad_camera.cc: camera commands (K01) ----
struct GamepadCameraStats {
    int scrolls = 0;
    int refused = 0; // scrolls that moved nothing (every step at a limit)
    int lastDx = 0;
    int lastDy = 0;
    int lastDoneX = 0; // steps actually taken by the last scroll
    int lastDoneY = 0;
    int centers = 0;
    int lastCenterTile = -1;
    int lastCenterResult = 0; // tileSetCenter
    int lastFrom = -1; // centre tile before the last command
};
const GamepadCameraStats& gamepadCameraStats();
// FGP_CMD_SCROLL_MAP and FGP_CMD_CENTER_ON.
int gamepadCameraPerform(const fgp_command* cmd);

// ---- gamepad_harness.cc: log, files, frame capture, host JSON, exit ----
void gamepadLog(void* u, int level, const char* msg);
void gamepadFreeBuffer(void* u, void* p);
int gamepadReadFile(void* u, const char* path, char** data, size_t* len);
int gamepadWriteFile(void* u, const char* path, const char* data, size_t len);
int64_t gamepadFileMtime(void* u, const char* path);
int gamepadCaptureFrame(void* u, const char* pngPath, int32_t composited);
int gamepadDumpHostJson(void* u, char** json);
void gamepadRequestExit(void* u, int32_t code);
// Relative paths in file callbacks resolve against this directory ("" = cwd).
void gamepadSetUserDir(const char* dir);
// Overlay hook: writes pending captures. Called with the frame fully drawn, before present.
void gamepadFulfilCaptures(SDL_Renderer* renderer);
// After fgp_tick: performs a requested exit (outside any library call).
void gamepadHandlePendingExit();

} // namespace fallout

#endif

#endif /* FALLOUT_GAMEPAD_INTERNAL_H */
