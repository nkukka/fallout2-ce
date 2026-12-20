/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */

#include "gamepad_ui.h"

#if FALLOUT_GAMEPAD

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL.h>

#include "../game_dialog.h"
#include "../interface.h"
#include "../mainmenu.h"
#include "../svga.h"
#include "../worldmap.h"
#include "../window_manager.h"

namespace fallout {

namespace {

constexpr int kMaxWindows = 64;
constexpr int kMaxElements = 256;
constexpr Uint32 kDumpSettleMs = 1000;

const char* windowTag(const Window* window)
{
    if (window->id == mainMenuGetWindow()) {
        return "mainmenu";
    }
    if (window->id == gInterfaceBarWindow) {
        return "ifacebar";
    }
    // S-dialog: the dialogue control window (Review and Barter buttons; also the barter window).
    // The same window id holds a party member's Combat Control panel and its Custom panel
    // (Fallout 2 party), tagged apart so the dialogue graph does not match them.
    if (window->id == gameDialogGetWindow()) {
        const char* panel = gameDialogGamepadPanel();
        if (strcmp(panel, "partycontrol") == 0 || strcmp(panel, "partycustom") == 0) {
            return panel;
        }
        return "dialog";
    }
    // S-dialog: windows made by scripts (Fallout 1in2's "Tell Me About" button is one).
    if ((window->flags & WINDOW_MANAGED) != 0) {
        return "script";
    }
    return nullptr;
}

uint32_t windowFlags(const Window* window)
{
    uint32_t flags = 0;
    if ((window->flags & WINDOW_MODAL) != 0) flags |= FGP_WIN_MODAL;
    if ((window->flags & WINDOW_HIDDEN) != 0) flags |= FGP_WIN_HIDDEN;
    if ((window->flags & WINDOW_TRANSPARENT) != 0) flags |= FGP_WIN_TRANSPARENT;
    return flags;
}

uint32_t elementFlags(const Window* window, const Button* button)
{
    uint32_t flags = 0;
    if ((button->flags & BUTTON_FLAG_DISABLED) != 0) flags |= FGP_EL_DISABLED;
    if ((button->flags & BUTTON_FLAG_CHECKABLE) != 0) flags |= FGP_EL_CHECKABLE;
    if ((button->flags & BUTTON_FLAG_CHECKED) != 0) flags |= FGP_EL_CHECKED;
    if ((button->flags & BUTTON_FLAG_RADIO) != 0) flags |= FGP_EL_RADIO;
    if ((button->flags & BUTTON_FLAG_TRANSPARENT) != 0) flags |= FGP_EL_TRANSPARENT;
    if ((button->flags & BUTTON_FLAG_RIGHT_MOUSE_BUTTON_CONFIGURED) != 0
        || button->rightMouseDownEventCode != -1 || button->rightMouseUpEventCode != -1) {
        flags |= FGP_EL_RIGHT_CLICK;
    }
    if (window->hoveredButton == button) flags |= FGP_EL_HOVERED;
    // S-skilldex: a world-map list row with no place on it is not a control.
    if (wmTownListRowIsEmpty(button->id)) flags |= FGP_EL_DISABLED;
    return flags;
}

struct WindowEnum {
    fgp_ui_window* out;
    int cap;
    int count;
};

bool collectWindow(Window* window, Button* button, void* user)
{
    if (button != nullptr) {
        return true;
    }
    WindowEnum* e = static_cast<WindowEnum*>(user);
    // The library grows its buffer when the count returned exceeds its capacity, so keep
    // counting past the cap and store only what fits.
    if (e->count >= e->cap) {
        e->count++;
        return true;
    }
    fgp_ui_window* w = &e->out[e->count];
    memset(w, 0, sizeof(*w));
    w->window_id = window->id;
    w->flags = windowFlags(window);
    w->rect.x = window->rect.left;
    w->rect.y = window->rect.top;
    w->rect.w = window->rect.right - window->rect.left + 1;
    w->rect.h = window->rect.bottom - window->rect.top + 1;
    w->z = e->count;
    w->tag = windowTag(window);
    e->count++;
    return true;
}

struct ElementEnum {
    int windowId;
    fgp_ui_element* out;
    int cap;
    int count;
};

bool collectElement(Window* window, Button* button, void* user)
{
    ElementEnum* e = static_cast<ElementEnum*>(user);
    if (button == nullptr || window->id != e->windowId) {
        return true;
    }
    if (e->count >= e->cap) {
        e->count++;
        return true;
    }
    fgp_ui_element* el = &e->out[e->count++];
    memset(el, 0, sizeof(*el));
    el->window_id = window->id;
    el->element_id = button->id;
    el->rect.x = window->rect.left + button->rect.left;
    el->rect.y = window->rect.top + button->rect.top;
    el->rect.w = button->rect.right - button->rect.left + 1;
    el->rect.h = button->rect.bottom - button->rect.top + 1;
    el->code_enter = button->mouseEnterEventCode;
    el->code_exit = button->mouseExitEventCode;
    el->code_down = button->leftMouseDownEventCode;
    el->code_up = button->leftMouseUpEventCode;
    el->code_rdown = button->rightMouseDownEventCode;
    el->code_rup = button->rightMouseUpEventCode;
    el->flags = elementFlags(window, button);
    return true;
}

// ---- FGP_DEBUG_DUMP_UI ----

const char* gLastTag = nullptr;
bool gTagInitialized = false;
Uint32 gTagChangedAt = 0;
bool gDumpPending = false;
int gDumpCount = 0;

void writeDump(const char* basePath)
{
    // First dump goes to the path as given, later ones to <stem>.<n><ext>.
    char path[1024];
    if (gDumpCount == 0) {
        snprintf(path, sizeof(path), "%s", basePath);
    } else {
        const char* dot = strrchr(basePath, '.');
        const char* slash = strrchr(basePath, '/');
        if (dot != nullptr && (slash == nullptr || dot > slash)) {
            snprintf(path, sizeof(path), "%.*s.%d%s", static_cast<int>(dot - basePath), basePath, gDumpCount, dot);
        } else {
            snprintf(path, sizeof(path), "%s.%d", basePath, gDumpCount);
        }
    }
    gDumpCount++;

    FILE* f = fopen(path, "w");
    if (f == nullptr) {
        return;
    }

    fgp_ui_window windows[kMaxWindows];
    int windowCount = gamepadUiEnumWindows(nullptr, windows, kMaxWindows);
    if (windowCount > kMaxWindows) windowCount = kMaxWindows;

    const char* tag = gamepadCurrentScreenTag();
    fprintf(f, "{\n  \"screen_tag\": ");
    if (tag != nullptr) fprintf(f, "\"%s\"", tag);
    else fprintf(f, "null");
    fprintf(f, ",\n  \"screen\": {\"w\": %d, \"h\": %d},\n  \"windows\": [", screenGetWidth(), screenGetHeight());

    static fgp_ui_element elements[kMaxElements];
    for (int i = 0; i < windowCount; i++) {
        const fgp_ui_window& w = windows[i];
        fprintf(f, "%s\n    {\"id\": %d, \"z\": %d, \"flags\": %u, \"tag\": ", i ? "," : "", w.window_id, w.z, w.flags);
        if (w.tag != nullptr) fprintf(f, "\"%s\"", w.tag);
        else fprintf(f, "null");
        fprintf(f, ", \"rect\": [%d, %d, %d, %d], \"elements\": [", w.rect.x, w.rect.y, w.rect.w, w.rect.h);
        int n = gamepadUiEnumElements(nullptr, w.window_id, elements, kMaxElements);
        if (n > kMaxElements) n = kMaxElements;
        for (int j = 0; j < n; j++) {
            const fgp_ui_element& el = elements[j];
            fprintf(f, "%s\n      {\"id\": %d, \"rect\": [%d, %d, %d, %d], \"flags\": %u, \"codes\": {\"enter\": %d, \"exit\": %d, \"down\": %d, \"up\": %d, \"rdown\": %d, \"rup\": %d}}",
                j ? "," : "", el.element_id, el.rect.x, el.rect.y, el.rect.w, el.rect.h, el.flags,
                el.code_enter, el.code_exit, el.code_down, el.code_up, el.code_rdown, el.code_rup);
        }
        fprintf(f, "%s]}", n ? "\n    " : "");
    }
    fprintf(f, "\n  ]\n}\n");
    fclose(f);
}

} // namespace

int gamepadUiEnumWindows(void*, fgp_ui_window* out, int cap)
{
    WindowEnum e = { out, cap, 0 };
    windowManagerVisit(collectWindow, &e);
    return e.count;
}

int gamepadUiEnumElements(void*, int32_t windowId, fgp_ui_element* out, int cap)
{
    ElementEnum e = { windowId, out, cap, 0 };
    windowManagerVisit(collectElement, &e);
    return e.count;
}

void gamepadUiDebugDumpTick()
{
    static const char* path = getenv("FGP_DEBUG_DUMP_UI");
    if (path == nullptr || path[0] == '\0') {
        return;
    }

    const char* tag = gamepadCurrentScreenTag();
    if (!gTagInitialized || tag != gLastTag) {
        gTagInitialized = true;
        gLastTag = tag;
        gTagChangedAt = SDL_GetTicks();
        // Only screens with a tag are interesting; windows appear shortly after the scope opens.
        gDumpPending = tag != nullptr;
        return;
    }

    if (gDumpPending && SDL_GetTicks() - gTagChangedAt >= kDumpSettleMs) {
        gDumpPending = false;
        writeDump(path);
    }
}

} // namespace fallout

#endif
