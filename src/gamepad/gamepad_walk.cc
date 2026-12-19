/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */

// Walk primitives (W01, architecture §3.8): FGP_CMD_MOVE_TO_TILE, FGP_CMD_STOP_MOVE, query_tile,
// screen_to_tile, query_path and the player fields of the host state.

#include "gamepad_internal.h"

#if FALLOUT_GAMEPAD

#include <string.h>

#include <SDL.h>

#include "../animation.h"
#include "../art.h"
#include "../combat.h"
#include "../critter.h"
#include "../game.h"
#include "../map.h"
#include "../map_defs.h"
#include "../map_edge.h"
#include "../object.h"
#include "../perk.h"
#include "../settings.h"
#include "../stat.h"
#include "../tile.h"
#include "../window_manager.h"

namespace fallout {

namespace {

    GamepadWalkStats gStats;

    // The hex map is up: a map is loaded, the dude exists and the world map is not open.
    bool hexMapActive()
    {
        return gDude != nullptr && static_cast<int>(mapGetCurrentMap()) >= 0 && tileIsValid(gDude->tile)
            && (GameMode::getCurrentGameMode() & GameMode::kWorldmap) == 0;
    }

    // Tile coordinates are relative to the iso window; the host interface uses screen pixels.
    void isoWindowOrigin(int* x, int* y)
    {
        Rect rect;
        if (gIsoWindow != -1 && windowGetRect(gIsoWindow, &rect) == 0) {
            *x = rect.left;
            *y = rect.top;
        } else {
            *x = 0;
            *y = 0;
        }
    }

    bool tileCentre(int tile, int* x, int* y)
    {
        int tx;
        int ty;
        if (tileToScreenXY(tile, &tx, &ty) != 0) {
            return false;
        }
        int ox;
        int oy;
        isoWindowOrigin(&ox, &oy);
        // tileToScreenXY gives the top-left of the hex's 32x16 box.
        *x = ox + tx + 16;
        *y = oy + ty + 8;
        return true;
    }

    bool canRun()
    {
        if ((gDude->data.critter.combat.results & DAM_CRIP_LEG_ANY) != 0) {
            return false;
        }
        if (critterIsEncumbered(gDude)) {
            return false;
        }
        // animationRegisterRunToTile walks while sneaking without Silent Running.
        if (dudeHasState(DUDE_STATE_SNEAKING) && !perkGetRank(gDude, PERK_SILENT_RUNNING)) {
            return false;
        }
        return true;
    }

    uint64_t micros()
    {
        static const Uint64 frequency = SDL_GetPerformanceFrequency();
        const Uint64 ticks = SDL_GetPerformanceCounter();
        return static_cast<uint64_t>(ticks / frequency * 1000000 + (ticks % frequency) * 1000000 / frequency);
    }

} // namespace

const GamepadWalkStats& gamepadWalkStats()
{
    return gStats;
}

void gamepadWalkFillState(fgp_host_state* out)
{
    if (!hexMapActive()) {
        return; // player_tile and the rest stay at the library's -1 / 0
    }
    out->player_tile = gDude->tile;
    int x;
    int y;
    if (tileCentre(gDude->tile, &x, &y)) {
        // Hot point: the hex centre plus the sprite's sub-hex walk offset.
        out->player_x = x + gDude->x;
        out->player_y = y + gDude->y;
    }

    uint32_t flags = 0;
    int steps;
    int length;
    if (animationGetMoveProgress(gDude, &steps, &length)) {
        flags |= FGP_PF_MOVING;
        if (FrmId(gDude).animationType() == ANIM_RUNNING) {
            flags |= FGP_PF_RUNNING;
        }
    }
    if (dudeHasState(DUDE_STATE_SNEAKING)) {
        flags |= FGP_PF_SNEAKING;
    }
    if (canRun()) {
        flags |= FGP_PF_CAN_RUN;
    }
    if (critterIsProne(gDude)) {
        flags |= FGP_PF_KNOCKED_DOWN;
    }
    out->player_flags = flags;

    if (isInCombat()) {
        out->ap = gDude->data.critter.combat.ap;
        out->ap_max = critterGetStat(gDude, STAT_MAXIMUM_ACTION_POINTS);
    }
    out->camera_center_tile = gCenterTile;
}

int gamepadWalkPerform(const fgp_command* cmd)
{
    if (!hexMapActive()) {
        return 0;
    }
    switch (cmd->type) {
    case FGP_CMD_MOVE_TO_TILE: {
        if (!tileIsValid(cmd->arg)) {
            return 0;
        }
        const int rc = dudeMoveToTile(cmd->arg, cmd->arg2 != 0);
        gStats.moves++;
        gStats.lastMoveTile = cmd->arg;
        gStats.lastMoveResult = rc;
        gStats.lastMoveFrom = gDude->tile;
        return rc == 0 ? 1 : 0;
    }
    case FGP_CMD_STOP_MOVE: {
        const int rc = animationStopAtNextTile(gDude);
        gStats.stops++;
        gStats.lastStopResult = rc;
        gStats.lastStopFrom = gDude->tile;
        // Nothing to stop is still a stopped player.
        return 1;
    }
    default:
        return 0;
    }
}

int gamepadQueryTile(void*, int32_t tile, fgp_tile_info* out)
{
    memset(out, 0, sizeof(*out));
    out->occupant = FGP_HANDLE_NONE;
    if (!hexMapActive() || !tileIsValid(tile)) {
        return 0;
    }
    int x;
    int y;
    if (!tileCentre(tile, &x, &y)) {
        return 0;
    }
    out->valid = 1;
    out->x = x;
    out->y = y;
    out->walkable = _obj_blocking_at(gDude, tile, gDude->elevation) == nullptr ? 1 : 0;
    out->in_scroll_bounds = gamepadTileInScrollBounds(tile) ? 1 : 0;
    // occupant: object handles come with C01 (enum_objects / query_object).
    return 1;
}

bool gamepadTileInScrollBounds(int tile)
{
    if (!tileIsValid(tile)) {
        return false;
    }
    // EDG map edges, when the map has them and the zone is known (map_edge.cc).
    if (mapEdgeIsEnabled() && mapEdgeZoneIsSelected()) {
        return mapEdgeTileInBounds(tile);
    }
    // Otherwise the legacy limits tileSetCenter applies to a scroll: the border rectangle and
    // the scroll-blocker objects. Both describe where the camera centre may go.
    if (tileScrollBlockingIsEnabled()) {
        const int tileX = HEX_GRID_WIDTH - 1 - tile % HEX_GRID_WIDTH;
        const int tileY = tile / HEX_GRID_WIDTH;
        if (gTileBorderInitialized
            && (tileX <= gTileBorderMinX || tileX >= gTileBorderMaxX || tileY <= gTileBorderMinY || tileY >= gTileBorderMaxY)) {
            return false;
        }
        if (_obj_scroll_blocking_at(tile, gElevation) == 0) {
            return false;
        }
    }
    return true;
}

int32_t gamepadScreenToTile(void*, int32_t x, int32_t y)
{
    if (!hexMapActive()) {
        return -1;
    }
    int ox;
    int oy;
    isoWindowOrigin(&ox, &oy);
    return tileFromScreenXY(x - ox, y - oy);
}

int gamepadQueryPath(void*, int32_t toTile, fgp_path* out)
{
    memset(out, 0, sizeof(*out));
    out->ap_cost = -1;
    if (!hexMapActive() || !tileIsValid(toTile)) {
        return 0;
    }

    const uint64_t start = micros();
    // Same call as the hex cursor's AP preview (game_mouse.cc): a blocked destination has no
    // path. For a free destination the walk's own _make_path (requireEmptyDest 0) finds the
    // same path: the flag only adds the destination check.
    static unsigned char rotations[kPathfinderMaxPathLength];
    const int length = toTile == gDude->tile ? 0 : _make_path(gDude, gDude->tile, toTile, rotations, 1);
    const uint64_t spent = micros() - start;

    gStats.pathQueries++;
    gStats.lastPathUs = static_cast<uint32_t>(spent);
    if (spent > gStats.maxPathUs) {
        gStats.maxPathUs = static_cast<uint32_t>(spent);
    }
    gStats.totalPathUs += spent;

    out->reachable = length > 0 ? 1 : 0;
    out->length = length;
    int tile = gDude->tile;
    for (int index = 0; index < length; index++) {
        tile = tileGetTileInDirection(tile, static_cast<Rotation>(rotations[index]), 1);
        if (index < FGP_PATH_MAX_TILES) {
            out->tiles[index] = tile;
        }
    }
    out->tile_count = length < FGP_PATH_MAX_TILES ? length : FGP_PATH_MAX_TILES;

    if (isInCombat() && length > 0) {
        // The hex cursor's number: movement cost minus the free move (Bonus Move).
        const int cost = critterGetMovementPointCostAdjustedForCrippledLegs(gDude, length) - _combat_free_move;
        out->ap_cost = cost > 0 ? cost : 0;
    }
    return 1;
}

} // namespace fallout

#endif
