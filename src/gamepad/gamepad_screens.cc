/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */

// Keys and named queries of the Save/Load and Preferences focus graphs
// (S-saveload): the library's graphs ask for them by name.

#include "gamepad_internal.h"

#if FALLOUT_GAMEPAD

#include <stdlib.h>
#include <string.h>

#include "../loadsave.h"
#include "../pipboy.h"
#include "../preferences.h"

namespace fallout {

namespace {

    // "<prefix><n>" with n in 0..max; false when the name does not have that shape.
    bool numbered(const char* name, const char* prefix, int max, int* n)
    {
        size_t len = strlen(prefix);
        if (strncmp(name, prefix, len) != 0 || name[len] == '\0') {
            return false;
        }
        char* end = nullptr;
        long v = strtol(name + len, &end, 10);
        if (*end != '\0' || v < 0 || v > max) {
            return false;
        }
        *n = static_cast<int>(v);
        return true;
    }

} // namespace

// Logical keys: "ls_slot_N" selects row N (0..9) of the Save/Load page, "pref_dec_N" and
// "pref_inc_N" step Preferences control N (0..19), "pref_cycle_N" cycles it. Each is an input event code of its own.
bool gamepadScreensResolveKey(const char* name, int32_t* key)
{
    int n;
    if (numbered(name, "ls_slot_", 9, &n)) {
        *key = kLoadSaveGamepadSlotKey + n;
        return true;
    }
    if (numbered(name, "pref_dec_", 19, &n)) {
        *key = kPreferencesGamepadStepKey + 2 * n;
        return true;
    }
    if (numbered(name, "pref_cycle_", 19, &n)) {
        *key = kPreferencesGamepadCycleKey + n;
        return true;
    }
    if (numbered(name, "pref_inc_", 19, &n)) {
        *key = kPreferencesGamepadStepKey + 2 * n + 1;
        return true;
    }
    return false;
}

// Named queries: "saveload.row" (selected row 0..9, -1 when no Save/Load screen is open),
// "prefs.value" (arg = control 0..19, see preferencesGamepadValue).
bool gamepadScreensQueryInt(const char* name, int32_t arg, int32_t* out)
{
    if (strcmp(name, "saveload.row") == 0) {
        *out = loadSaveGamepadRow();
        return true;
    }
    if (strcmp(name, "prefs.value") == 0) {
        int v = preferencesGamepadValue(arg);
        if (v < 0) {
            return false;
        }
        *out = v;
        return true;
    }
    // Pip-Boy rows (S-pipboy): the graph's region lists ask for their row counts, see pipboyGamepadRows.
    static const struct {
        const char* name;
        int kind;
    } kPipboyRows[] = {
        { "pipboy.qloc_rows", 0 },
        { "pipboy.disk_rows", 1 },
        { "pipboy.rows0", 2 },
        { "pipboy.rows2", 3 },
        { "pipboy.rows5", 4 },
        { "pipboy.nav_rows", 5 },
        { "pipboy.sublevel", 6 },
    };
    for (const auto& row : kPipboyRows) {
        if (strcmp(name, row.name) == 0) {
            *out = pipboyGamepadRows(row.kind);
            return true;
        }
    }
    return false;
}

} // namespace fallout

#endif
