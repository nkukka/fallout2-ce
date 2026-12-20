/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */

// Log, file access, frame capture, host JSON and process exit for the library (architecture §6.3).

#include "gamepad_internal.h"

#if FALLOUT_GAMEPAD

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <chrono>
#include <string>
#include <thread>
#include <vector>

#include <SDL.h>
#include <lodepng.h>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

#include "../animation.h"
#include "../character_editor.h"
#include "../critter.h"
#include "../debug.h"
#include "../display_monitor.h"
#include "../game.h"
#include "../game_dialog.h"
#include "../game_mouse.h"
#include "../scripts.h"
#include "../inventory.h"
#include "../map.h"
#include "../map_edge.h"
#include "../mouse.h"
#include "../object.h"
#include "../settings.h"
#include "../svga.h"
#include "../tile.h"
#include "../win32.h"
#include "gamepad_ui.h"

namespace fallout {

namespace {

    std::string gUserDir;

    struct Capture {
        std::string path;
        bool composited;
    };

    std::vector<Capture> gCaptures;

    bool gExitRequested = false;
    int gExitCode = 0;
    Uint32 gExitRequestedAt = 0;
    constexpr Uint32 kCaptureWaitMs = 2000;

    // Hard stop if the normal quit hangs (audio threads, a blocking screen).
    constexpr int kExitGraceSeconds = 5;

    std::string resolvePath(const char* path)
    {
        if (path == nullptr) {
            return std::string();
        }
        if (gUserDir.empty() || path[0] == '/' || path[0] == '\\' || (path[0] != '\0' && path[1] == ':')) {
            return path;
        }
        return gUserDir + "/" + path;
    }

    // RGBA8 pixels of the presented output (scene, cursor and overlay), read before present.
    bool readComposited(SDL_Renderer* renderer, std::vector<unsigned char>* pixels, int* w, int* h)
    {
        int lw = 0;
        int lh = 0;
        SDL_RenderGetLogicalSize(renderer, &lw, &lh);
        // Read the whole output, letterbox margins included.
        SDL_RenderSetLogicalSize(renderer, 0, 0);
        SDL_RenderSetViewport(renderer, nullptr);
        bool ok = SDL_GetRendererOutputSize(renderer, w, h) == 0 && *w > 0 && *h > 0;
        if (ok) {
            pixels->resize(static_cast<size_t>(*w) * *h * 4);
            ok = SDL_RenderReadPixels(renderer, nullptr, SDL_PIXELFORMAT_ABGR8888, pixels->data(), *w * 4) == 0;
        }
        if (lw > 0 && lh > 0) {
            SDL_RenderSetLogicalSize(renderer, lw, lh);
        }
        return ok;
    }

    // RGBA8 pixels of the game image alone (logical size, no overlay).
    bool readRaw(std::vector<unsigned char>* pixels, int* w, int* h)
    {
        if (gSdlTextureSurface == nullptr) {
            return false;
        }
        SDL_Surface* rgba = SDL_ConvertSurfaceFormat(gSdlTextureSurface, SDL_PIXELFORMAT_ABGR8888, 0);
        if (rgba == nullptr) {
            return false;
        }
        *w = rgba->w;
        *h = rgba->h;
        pixels->resize(static_cast<size_t>(*w) * *h * 4);
        for (int y = 0; y < *h; y++) {
            memcpy(pixels->data() + static_cast<size_t>(y) * *w * 4,
                static_cast<unsigned char*>(rgba->pixels) + static_cast<size_t>(y) * rgba->pitch, static_cast<size_t>(*w) * 4);
        }
        SDL_FreeSurface(rgba);
        // The texture surface has no alpha channel; make the PNG opaque.
        for (size_t i = 3; i < pixels->size(); i += 4) {
            (*pixels)[i] = 255;
        }
        return true;
    }

    void appendf(std::string* s, const char* format, ...)
    {
        char buffer[512];
        va_list args;
        va_start(args, format);
        vsnprintf(buffer, sizeof(buffer), format, args);
        va_end(args);
        s->append(buffer);
    }

    void appendJsonString(std::string* s, const char* text)
    {
        if (text == nullptr) {
            s->append("null");
            return;
        }
        s->push_back('"');
        for (const char* p = text; *p != '\0'; p++) {
            const unsigned char c = static_cast<unsigned char>(*p);
            if (c == '"' || c == '\\') {
                s->push_back('\\');
                s->push_back(static_cast<char>(c));
            } else if (c < 0x20) {
                appendf(s, "\\u%04x", c);
            } else {
                s->push_back(static_cast<char>(c));
            }
        }
        s->push_back('"');
    }

} // namespace

void gamepadSetUserDir(const char* dir)
{
    gUserDir = dir != nullptr ? dir : "";
}

void gamepadLog(void*, int level, const char* msg)
{
    static const char* const kLevels[] = { "debug", "info", "warn", "error" };
    const char* name = level >= 0 && level <= 3 ? kLevels[level] : "?";
    debugPrint("[fgp %s] %s\n", name, msg != nullptr ? msg : "");
}

void gamepadFreeBuffer(void*, void* p)
{
    free(p);
}

int gamepadReadFile(void*, const char* path, char** data, size_t* len)
{
    const std::string full = resolvePath(path);
    FILE* f = fopen(full.c_str(), "rb");
    if (f == nullptr) {
        return 0;
    }
    std::string content;
    char buffer[8192];
    size_t n;
    while ((n = fread(buffer, 1, sizeof(buffer), f)) > 0) {
        content.append(buffer, n);
    }
    const bool failed = ferror(f) != 0;
    fclose(f);
    if (failed) {
        return 0;
    }
    char* out = static_cast<char*>(malloc(content.size() + 1));
    if (out == nullptr) {
        return 0;
    }
    memcpy(out, content.data(), content.size());
    out[content.size()] = '\0';
    *data = out;
    *len = content.size();
    return 1;
}

int gamepadWriteFile(void*, const char* path, const char* data, size_t len)
{
    const std::string full = resolvePath(path);
    FILE* f = fopen(full.c_str(), "wb");
    if (f == nullptr) {
        return 0;
    }
    const bool ok = fwrite(data, 1, len, f) == len;
    return fclose(f) == 0 && ok ? 1 : 0;
}

int64_t gamepadFileMtime(void*, const char* path)
{
    const std::string full = resolvePath(path);
    struct stat st;
    if (stat(full.c_str(), &st) != 0) {
        return -1;
    }
#if defined(__linux__)
    return static_cast<int64_t>(st.st_mtim.tv_sec) * 1000000000 + st.st_mtim.tv_nsec;
#else
    return static_cast<int64_t>(st.st_mtime) * 1000000000;
#endif
}

int gamepadCaptureFrame(void*, const char* pngPath, int32_t composited)
{
    if (pngPath == nullptr || pngPath[0] == '\0') {
        return 0;
    }
    gCaptures.push_back({ resolvePath(pngPath), composited != 0 });
    return 1;
}

void gamepadFulfilCaptures(SDL_Renderer* renderer)
{
    if (gCaptures.empty()) {
        return;
    }
    std::vector<Capture> captures;
    captures.swap(gCaptures);
    for (const Capture& capture : captures) {
        std::vector<unsigned char> pixels;
        int w = 0;
        int h = 0;
        const bool ok = capture.composited ? readComposited(renderer, &pixels, &w, &h) : readRaw(&pixels, &w, &h);
        if (!ok) {
            debugPrint("[fgp] capture %s failed: %s\n", capture.path.c_str(), SDL_GetError());
            continue;
        }
        const unsigned error = lodepng::encode(capture.path, pixels, w, h, LCT_RGBA, 8);
        if (error != 0) {
            debugPrint("[fgp] capture %s: %s\n", capture.path.c_str(), lodepng_error_text(error));
        }
    }
}

int gamepadDumpHostJson(void*, char** json)
{
    std::string s = "{\n";
    appendf(&s, "  \"game_mode\": %u,\n", static_cast<unsigned>(GameMode::getCurrentGameMode()));
    appendf(&s, "  \"focused\": %s,\n", gProgramIsActive ? "true" : "false");
    s.append("  \"screen_tag\": ");
    appendJsonString(&s, gamepadCurrentScreenTag());
    s.append(",\n");
    appendf(&s, "  \"screen\": {\"w\": %d, \"h\": %d},\n", screenGetWidth(), screenGetHeight());

    fgp_ui_window top;
    memset(&top, 0, sizeof(top));
    if (gamepadUiEnumWindows(nullptr, &top, 1) > 0) {
        appendf(&s, "  \"top_window\": {\"id\": %d, \"tag\": ", top.window_id);
        appendJsonString(&s, top.tag);
        s.append("},\n");
    } else {
        s.append("  \"top_window\": null,\n");
    }

    int cx;
    int cy;
    mouseGetPosition(&cx, &cy);
    appendf(&s, "  \"cursor\": {\"x\": %d, \"y\": %d, \"hidden\": %s, \"game_mode\": %d},\n", cx, cy,
        cursorIsHidden() ? "true" : "false", static_cast<int>(gameMouseGetMode()));

    gamepadWorldHostJson(&s);
    // U01: game time (a skill used by the player passes time) and the message window's last line.
    {
        const char* last = nullptr;
        const int count = displayMonitorGamepadMessages(&last);
        appendf(&s, "  \"game_time\": %u,\n  \"messages\": {\"count\": %d, \"last\": ", gameTimeGetTime(), count);
        appendJsonString(&s, last);
        s.append("},\n");
    }
    gamepadWorldmapHostJson(&s);
    inventoryGamepadHostJson(&s);
    gameDialogGamepadHostJson(&s);
    appendf(&s, "  \"map\": %d,\n  \"elevation\": %d,\n", static_cast<int>(mapGetCurrentMap()), static_cast<int>(gElevation));
    if (gDude != nullptr) {
        appendf(&s, "  \"player\": {\"tile\": %d, \"hp\": %d, \"ap\": %d},\n", gDude->tile,
            critterGetHitPoints(gDude), gDude->data.critter.combat.ap);
    } else {
        s.append("  \"player\": null,\n");
    }
    // S-chareditor: level-up perks still owed (a perk taken in the picker lowers it).
    appendf(&s, "  \"perk_owed\": %d,\n", characterEditorGetPerkOwed());

    // Walk primitives (W01): move progress, settings that change the move path, counters.
    const GamepadWalkStats& walk = gamepadWalkStats();
    int steps = 0;
    int length = 0;
    const bool moving = gDude != nullptr && animationGetMoveProgress(gDude, &steps, &length);
    appendf(&s, "  \"walk\": {\"moving\": %s, \"steps_taken\": %d, \"path_length\": %d, ", moving ? "true" : "false",
        moving ? steps : -1, moving ? length : -1);
    appendf(&s, "\"pref_running\": %s, \"interrupt_walk\": %s, \"walk_when_sneaking\": %s, ",
        settings.preferences.running ? "true" : "false", settings.system.interrupt_walk ? "true" : "false",
        settings.qol.walk_when_sneaking ? "true" : "false");
    appendf(&s, "\"map_edges\": {\"loaded\": %s, \"enabled\": %s, \"zone\": %s}, ", mapEdgeIsLoaded() ? "true" : "false",
        mapEdgeIsEnabled() ? "true" : "false", mapEdgeZoneIsSelected() ? "true" : "false");
    appendf(&s, "\"player_in_scroll_bounds\": %s, ", gDude != nullptr && gamepadTileInScrollBounds(gDude->tile) ? "true" : "false");
    appendf(&s, "\"moves\": %d, \"last_move\": {\"from\": %d, \"to\": %d, \"result\": %d}, ", walk.moves,
        walk.lastMoveFrom, walk.lastMoveTile, walk.lastMoveResult);
    appendf(&s, "\"stops\": %d, \"last_stop\": {\"from\": %d, \"result\": %d}, ", walk.stops, walk.lastStopFrom,
        walk.lastStopResult);
    appendf(&s, "\"path_queries\": %d, \"path_us\": {\"last\": %u, \"max\": %u, \"mean\": %.1f}},\n",
        walk.pathQueries, walk.lastPathUs, walk.maxPathUs,
        walk.pathQueries > 0 ? static_cast<double>(walk.totalPathUs) / walk.pathQueries : 0.0);

    // Camera commands (K01).
    const GamepadCameraStats& cam = gamepadCameraStats();
    appendf(&s, "  \"camera\": {\"center_tile\": %d, \"scrolls\": %d, \"refused\": %d, ", gCenterTile, cam.scrolls,
        cam.refused);
    appendf(&s, "\"last_scroll\": {\"dx\": %d, \"dy\": %d, \"done_x\": %d, \"done_y\": %d}, ", cam.lastDx,
        cam.lastDy, cam.lastDoneX, cam.lastDoneY);
    appendf(&s, "\"centers\": %d, \"last_center\": {\"tile\": %d, \"result\": %d}, \"last_from\": %d}\n",
        cam.centers, cam.lastCenterTile, cam.lastCenterResult, cam.lastFrom);
    s.append("}\n");

    char* out = static_cast<char*>(malloc(s.size() + 1));
    if (out == nullptr) {
        return 0;
    }
    memcpy(out, s.c_str(), s.size() + 1);
    *json = out;
    return 1;
}

void gamepadRequestExit(void*, int32_t code)
{
    // Called from inside fgp_tick; the quit happens after it returns (gamepadHandlePendingExit).
    gExitRequested = true;
    gExitCode = code;
    gExitRequestedAt = SDL_GetTicks();
}

void gamepadHandlePendingExit()
{
    if (!gExitRequested) {
        return;
    }
    // A dump right before the end still needs its PNG: wait for the next present (bounded).
    if (!gCaptures.empty() && SDL_GetTicks() - gExitRequestedAt < kCaptureWaitMs) {
        return;
    }
    gExitRequested = false;
    const int code = gExitCode;
    debugPrint("[fgp] harness requested exit %d\n", code);

    std::thread([code]() {
        std::this_thread::sleep_for(std::chrono::seconds(kExitGraceSeconds));
        _exit(code);
    }).detach();

    gamepadAdapterExit();
    // Same path as the engine's SDL_QUIT handling, with the harness exit code.
    exit(code);
}

} // namespace fallout

#endif
