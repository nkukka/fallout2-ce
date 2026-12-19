/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */

// Camera commands (K01, architecture §3.9): FGP_CMD_SCROLL_MAP and FGP_CMD_CENTER_ON. The engine
// does not follow the player by itself; the library decides when to scroll and these move the
// view centre with the engine's own limits.

#include "gamepad_internal.h"

#if FALLOUT_GAMEPAD

#include <stdlib.h>

#include "../game_mouse.h"
#include "../map.h"
#include "../object.h"
#include "../tile.h"

namespace fallout {

namespace {

    GamepadCameraStats gStats;

    // One scroll step: the screen offset of mapScroll (32 px per x step, 24 px per y step).
    bool scrollStep(int sx, int sy)
    {
        int cx;
        int cy;
        if (tileToScreenXY(gCenterTile, &cx, &cy) != 0) {
            return false;
        }
        const int tile = tileFromScreenXY(cx + sx * 32 + 16, cy + sy * 24 + 8);
        if (tile == -1) {
            return false;
        }
        // flags 0 = a scroll: the same limits mapScroll obeys (scroll limiting around the dude,
        // EDG zone bounds, scroll blockers, the legacy border). tileSetCenter also returns -1
        // after an EDG boundary redraw that did move the centre, so compare the centre.
        const int before = gCenterTile;
        tileSetCenter(tile, 0);
        return gCenterTile != before;
    }

} // namespace

const GamepadCameraStats& gamepadCameraStats()
{
    return gStats;
}

int gamepadCameraPerform(const fgp_command* cmd)
{
    if (gDude == nullptr || static_cast<int>(mapGetCurrentMap()) < 0 || !tileIsValid(gDude->tile)) {
        return 0;
    }
    switch (cmd->type) {
    case FGP_CMD_SCROLL_MAP: {
        // mapScroll does one step at a time and rate-limits itself to one per 33 ms, so a
        // multi-step request steps the centre here and redraws once. Per step: both axes, else
        // the free one alone (sliding along a limit), else stop.
        const int dx = cmd->arg;
        const int dy = cmd->arg2;
        const int n = abs(dx) > abs(dy) ? abs(dx) : abs(dy);
        if (n == 0 || n > 64) {
            return 0;
        }
        gStats.scrolls++;
        gStats.lastFrom = gCenterTile;
        int doneX = 0;
        int doneY = 0;
        for (int i = 0; i < n; i++) {
            const int sx = i < abs(dx) ? (dx > 0 ? 1 : -1) : 0;
            const int sy = i < abs(dy) ? (dy > 0 ? 1 : -1) : 0;
            if ((sx != 0 || sy != 0) && scrollStep(sx, sy)) {
                doneX += sx;
                doneY += sy;
            } else if (sx != 0 && sy != 0 && scrollStep(sx, 0)) {
                doneX += sx;
            } else if (sx != 0 && sy != 0 && scrollStep(0, sy)) {
                doneY += sy;
            } else {
                break;
            }
        }
        gStats.lastDx = dx;
        gStats.lastDy = dy;
        gStats.lastDoneX = doneX;
        gStats.lastDoneY = doneY;
        if (doneX == 0 && doneY == 0) {
            gStats.refused++;
            return 0;
        }
        gameMouseObjectsHide(); // as mapScroll; the game mouse shows them again on its next update
        tileWindowRefresh();
        return 1;
    }
    case FGP_CMD_CENTER_ON: {
        const int tile = cmd->arg == -1 ? gDude->tile : cmd->arg;
        if (!tileIsValid(tile)) {
            return 0;
        }
        gStats.centers++;
        gStats.lastFrom = gCenterTile;
        // A forced centre (flags != 0): EDG clamps instead of refusing, as on map load.
        const int rc = tileSetCenter(tile, TILE_SET_CENTER_REFRESH_WINDOW);
        gStats.lastCenterTile = tile;
        gStats.lastCenterResult = rc;
        // tileSetCenter returns -1 after an EDG boundary redraw that did move the centre.
        return gCenterTile != gStats.lastFrom || gCenterTile == tile ? 1 : 0;
    }
    default:
        return 0;
    }
}

} // namespace fallout

#endif
