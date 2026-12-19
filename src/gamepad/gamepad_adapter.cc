/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */

#include "gamepad_adapter.h"

#if FALLOUT_GAMEPAD

#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <string>
#include <vector>

#include <fallout_gamepad/fallout_gamepad.h>
#include <fallout_gamepad/fallout_gamepad_sdl2.h>

#include "../debug.h"
#include "../dinput.h"
#include "../mouse.h"
#include "../svga.h"
#include "../text_font.h"
#include "../window_manager.h"
#include "gamepad_internal.h"
#include "gamepad_ui.h"

namespace fallout {

namespace {

    fgp_ctx* gCtx = nullptr;
    bool gInTick = false;

    // Text field announced by gamepadAdapterTextField for the next beginTextInput.
    fgp_rect gTextField {};
    int gTextFieldMaxLength = 0;
    bool gTextFieldKnown = false;

    const char* envString(const char* name)
    {
        const char* value = getenv(name);
        return value != nullptr && value[0] != '\0' ? value : nullptr;
    }

    bool isDirectory(const char* path)
    {
        struct stat st;
        return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
    }

    // FGP_PROFILE overrides; otherwise Fallout 1 in 2 is recognised by its base mod folder.
    const char* detectProfile()
    {
        if (const char* profile = envString("FGP_PROFILE")) {
            return profile;
        }
        return isDirectory("mods/fo1_base") ? "fo1in2" : "fo2";
    }

    // FGP_DEBUG_OVERLAY: a number (FGP_DBG_* mask) or names: focus_graph,candidates,path,state_text.
    uint32_t parseDebugOverlay(const char* value)
    {
        char* end = nullptr;
        unsigned long mask = strtoul(value, &end, 0);
        if (end != value && *end == '\0') {
            return static_cast<uint32_t>(mask);
        }
        static const struct {
            const char* name;
            uint32_t bit;
        } kNames[] = {
            { "focus_graph", FGP_DBG_FOCUS_GRAPH },
            { "candidates", FGP_DBG_CANDIDATES },
            { "path", FGP_DBG_PATH },
            { "state_text", FGP_DBG_STATE_TEXT },
            { "all", FGP_DBG_FOCUS_GRAPH | FGP_DBG_CANDIDATES | FGP_DBG_PATH | FGP_DBG_STATE_TEXT },
        };
        uint32_t flags = 0;
        std::string list = value;
        size_t start = 0;
        while (start <= list.size()) {
            size_t comma = list.find(',', start);
            if (comma == std::string::npos) comma = list.size();
            const std::string name = list.substr(start, comma - start);
            for (const auto& n : kNames) {
                if (name == n.name) flags |= n.bit;
            }
            start = comma + 1;
        }
        return flags;
    }

    uint64_t nowMicros()
    {
        static const Uint64 frequency = SDL_GetPerformanceFrequency();
        static const Uint64 origin = SDL_GetPerformanceCounter();
        const Uint64 ticks = SDL_GetPerformanceCounter() - origin;
        return static_cast<uint64_t>(ticks / frequency * 1000000 + (ticks % frequency) * 1000000 / frequency);
    }

    void rumble(void*, float lo, float hi, uint32_t ms)
    {
        if (gCtx != nullptr) {
            fgp_sdl2_rumble(gCtx, lo, hi, ms);
        }
    }

} // namespace

fgp_ctx* gamepadContext()
{
    return gCtx;
}

void gamepadAdapterInit()
{
    if (gCtx != nullptr) {
        return;
    }

    const char* script = envString("FGP_SCRIPT");
    const char* dumpDir = envString("FGP_DUMP_DIR");
    const char* userDir = envString("FGP_USER_DIR");
    gamepadSetUserDir(userDir != nullptr ? userDir : ".");

    fgp_host host;
    fgp_host_defaults(&host);
    host.get_state = gamepadGetState;
    host.resolve_key = gamepadResolveKey;
    host.resolve_action = gamepadResolveAction;
    host.inject_key = gamepadInjectKey;
    host.perform = gamepadPerform;
    host.log = gamepadLog;
    host.query_int = gamepadQueryInt;
    host.query_text = gamepadQueryText;
    host.enum_windows = gamepadUiEnumWindows;
    host.enum_elements = gamepadUiEnumElements;
    host.free_buffer = gamepadFreeBuffer;
    host.rumble = rumble;
    host.read_file = gamepadReadFile;
    host.write_file = gamepadWriteFile;
    host.file_mtime = gamepadFileMtime;
    host.capture_frame = gamepadCaptureFrame;
    host.dump_host_json = gamepadDumpHostJson;
    host.request_exit = gamepadRequestExit;
    host.intercept_actions = gamepadInterceptActions;
    host.query_tile = gamepadQueryTile;
    host.screen_to_tile = gamepadScreenToTile;
    host.query_path = gamepadQueryPath;
    host.enum_objects = gamepadEnumObjects;
    host.query_object = gamepadQueryObject;
    host.query_target = gamepadQueryTarget;
    host.set_object_highlight = gamepadSetObjectHighlight;
    host.set_engine_cursor = gamepadSetEngineCursor;
    host.rasterize_text = gamepadRasterizeText;
    host.query_object_actions = gamepadQueryObjectActions;
    host.fetch_icon = gamepadFetchIcon;
    host.query_handle = gamepadQueryHandle;
    host.query_worldmap = gamepadQueryWorldmap;
    host.enum_map_points = gamepadEnumMapPoints;

    fgp_init init;
    fgp_init_defaults(&init);
    init.profile = detectProfile();
    init.user_dir = userDir != nullptr ? userDir : ".";
    init.script_path = script;
    init.dump_dir = dumpDir;
    if (script != nullptr) {
        init.flags |= FGP_IF_HARNESS_EXIT | FGP_IF_DISABLE_REAL_DEVICES;
    }

    gCtx = fgp_create(&host, &init);
    if (gCtx == nullptr) {
        debugPrint("[fgp] gamepad layer disabled: %s\n", fgp_last_error(nullptr));
        return;
    }

    gamepadRegisterConditions(gCtx);

    if (const char* overlay = envString("FGP_DEBUG_OVERLAY")) {
        fgp_debug_set_overlay(gCtx, parseDebugOverlay(overlay));
    }

    if (fgp_sdl2_init(gCtx) != FGP_OK) {
        debugPrint("[fgp] SDL2 pad backend unavailable: %s\n", fgp_last_error(gCtx));
    }

    debugPrint("[fgp] gamepad layer on, profile %s%s%s\n", init.profile, script != nullptr ? ", script " : "",
        script != nullptr ? script : "");
}

void gamepadAdapterExit()
{
    if (gCtx == nullptr) {
        return;
    }
    fgp_ctx* ctx = gCtx;
    gCtx = nullptr;
    fgp_sdl2_shutdown(ctx);
    fgp_destroy(ctx);
}

bool gamepadAdapterHandleEvent(const SDL_Event* event)
{
    // Controller and hot-plug events go to the pad backend; mouse, keyboard, touch and focus
    // events are reported to the library (fgp_notify) and still reach the engine.
    return gCtx != nullptr && fgp_sdl2_handle_event(gCtx, event) != 0;
}

void gamepadAdapterTick()
{
    gamepadUiDebugDumpTick();

    if (gCtx == nullptr || gInTick) {
        return;
    }
    gInTick = true;
    fgp_sdl2_update(gCtx);
    fgp_tick(gCtx, nowMicros());
    gInTick = false;

    gamepadHandlePendingExit();
}

void gamepadAdapterFocus(bool)
{
    // Focus changes reach the library through fgp_sdl2_handle_event (SDL_WINDOWEVENT).
}

void gamepadAdapterTextInput(bool begin)
{
    gamepadSetTextInputActive(begin);
    if (gCtx == nullptr) {
        return;
    }
    if (begin) {
        fgp_notify(gCtx, FGP_N_TEXT_INPUT_BEGIN, gTextFieldKnown ? gTextFieldMaxLength : 0,
            gTextFieldKnown ? &gTextField : nullptr);
    } else {
        fgp_notify(gCtx, FGP_N_TEXT_INPUT_END, 0, nullptr);
    }
    gTextFieldKnown = false;
}

void gamepadAdapterTextField(int win, int x, int y, int maxLength)
{
    Rect windowRect;
    if (windowGetRect(win, &windowRect) != 0) {
        gTextFieldKnown = false;
        return;
    }
    gTextField.x = windowRect.left + x;
    gTextField.y = windowRect.top + y;
    gTextField.w = maxLength * fontGetMonospacedCharacterWidth();
    gTextField.h = fontGetLineHeight();
    gTextFieldMaxLength = maxLength;
    gTextFieldKnown = true;
}

bool gamepadAdapterFilterMouse(int* x, int* y, int* buttons, int* wheelX, int* wheelY)
{
    if (gCtx == nullptr) {
        return false;
    }
    fgp_pointer pointer;
    memset(&pointer, 0, sizeof(pointer));
    pointer.struct_size = sizeof(pointer);
    fgp_get_pointer(gCtx, &pointer);
    if (!pointer.owned) {
        return false;
    }

    if (mouseDeviceUsesRelativeMode()) {
        // The library places absolutely; relative mode wants a delta, without mouse sensitivity.
        int cx;
        int cy;
        mouseGetPosition(&cx, &cy);
        *x = pointer.x - cx;
        *y = pointer.y - cy;
    } else {
        *x = pointer.x;
        *y = pointer.y;
    }
    *buttons = static_cast<int>(pointer.buttons & (FGP_PTR_LEFT | FGP_PTR_RIGHT));
    *wheelX = pointer.wheel_x;
    *wheelY = pointer.wheel_y;
    return true;
}

bool gamepadAdapterPointerOwned()
{
    if (gCtx == nullptr) {
        return false;
    }
    fgp_pointer pointer;
    memset(&pointer, 0, sizeof(pointer));
    pointer.struct_size = sizeof(pointer);
    fgp_get_pointer(gCtx, &pointer);
    return pointer.owned != 0;
}

bool gamepadAdapterPointerPosition(int* x, int* y)
{
    if (gCtx == nullptr) {
        return false;
    }
    fgp_pointer pointer;
    memset(&pointer, 0, sizeof(pointer));
    pointer.struct_size = sizeof(pointer);
    fgp_get_pointer(gCtx, &pointer);
    if (!pointer.owned) {
        return false;
    }
    *x = pointer.x;
    *y = pointer.y;
    return true;
}

void gamepadAdapterRenderOverlay(SDL_Renderer* renderer)
{
    if (gCtx == nullptr || renderer == nullptr) {
        return;
    }
    fgp_sdl2_render_overlay(gCtx, renderer);
    gamepadFulfilCaptures(renderer);
}

void gamepadAdapterSafePoint(int phase)
{
    if (gCtx != nullptr) {
        fgp_safe_point(gCtx, phase);
    }
}

void gamepadAdapterMapChanged()
{
    gamepadNoteMapLoaded();
    if (gCtx != nullptr) {
        fgp_notify(gCtx, FGP_N_MAP_CHANGED, 0, nullptr);
    }
}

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
