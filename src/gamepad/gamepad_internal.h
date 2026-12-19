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
// Bit of the adapter's own "text_input" condition (set between begin/endTextInput).
void gamepadSetTextInputActive(bool active);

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
