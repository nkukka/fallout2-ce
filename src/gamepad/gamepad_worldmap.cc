/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */

// World map (WM1, architecture §3.12): query_worldmap, enum_map_points, FGP_CMD_WORLDMAP_TRAVEL,
// FGP_CMD_STOP_MOVE while the world map is up (stop travelling), the "worldmap.list_index"
// query, and the harness-only host actions that open the world map from a map. The engine side
// is the accessor block at the end of worldmap.cc (hook 17).

#include "gamepad_internal.h"

#if FALLOUT_GAMEPAD

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../worldmap.h"

namespace fallout {

namespace {

    struct Stats {
        int travels = 0;
        int enters = 0;
        int stops = 0;
        int lastTravelX = -1;
        int lastTravelY = -1;
    };
    Stats gStats;

} // namespace

int gamepadQueryWorldmap(void*, fgp_worldmap_info* out)
{
    memset(out, 0, sizeof(*out));
    WorldmapGamepadView view;
    if (!wmGamepadView(&view)) {
        return 0;
    }
    out->active = view.active ? 1 : 0;
    out->traveling = view.traveling ? 1 : 0;
    out->view_screen.x = view.viewX;
    out->view_screen.y = view.viewY;
    out->view_screen.w = view.viewWidth;
    out->view_screen.h = view.viewHeight;
    out->view_origin_x = view.originX;
    out->view_origin_y = view.originY;
    out->world_w = view.worldWidth;
    out->world_h = view.worldHeight;
    out->party_x = view.partyX;
    out->party_y = view.partyY;
    return 1;
}

int gamepadEnumMapPoints(void*, fgp_map_point* out, int cap)
{
    WorldmapGamepadView view;
    if (!wmGamepadView(&view)) {
        return 0;
    }
    WorldmapGamepadPlace places[64];
    const int total = wmGamepadPlaces(places, 64);
    const int n = total < 64 ? total : 64;
    for (int i = 0; i < n && i < cap; i++) {
        fgp_map_point* p = &out[i];
        memset(p, 0, sizeof(*p));
        p->id = places[i].area;
        p->x = places[i].x;
        p->y = places[i].y;
        snprintf(p->name, sizeof(p->name), "%s", places[i].name);
        p->flags = (places[i].visited ? FGP_MP_VISITED : 0u) | (places[i].current ? FGP_MP_CURRENT : 0u);
    }
    return n;
}

bool gamepadWorldmapUp()
{
    WorldmapGamepadView view;
    return wmGamepadView(&view) && view.active;
}

int gamepadWorldmapPerform(const fgp_command* cmd)
{
    switch (cmd->type) {
    case FGP_CMD_WORLDMAP_TRAVEL: {
        WorldmapGamepadView view;
        const bool onParty = wmGamepadView(&view) && abs(view.partyX - cmd->arg) < 5 && abs(view.partyY - cmd->arg2) < 5;
        if (!wmGamepadTravel(cmd->arg, cmd->arg2)) {
            return 0;
        }
        if (onParty) {
            gStats.enters++;
        } else {
            gStats.travels++;
            gStats.lastTravelX = cmd->arg;
            gStats.lastTravelY = cmd->arg2;
        }
        return 1;
    }
    case FGP_CMD_STOP_MOVE:
        gStats.stops++;
        return wmGamepadStopTravel() ? 1 : 0;
    default:
        return 0;
    }
}

bool gamepadWorldmapQueryInt(const char* name, int32_t arg, int32_t* out)
{
    if (strcmp(name, "worldmap.list_index") == 0) {
        *out = wmGamepadListIndex(arg);
        return true;
    }
    if (strcmp(name, "townmap.area") == 0) { // the town whose map is up (focus memory key), or -1
        WorldmapGamepadView view;
        *out = wmGamepadView(&view) && view.townMap ? view.currentArea : -1;
        return true;
    }
    return false;
}

void gamepadWorldmapHostJson(std::string* s)
{
    WorldmapGamepadView view;
    if (!wmGamepadView(&view)) {
        s->append("  \"worldmap\": null,\n");
        return;
    }
    char buf[512];
    snprintf(buf, sizeof(buf),
        "  \"worldmap\": {\"active\": %s, \"town_map\": %s, \"traveling\": %s, \"party_x\": %d, \"party_y\": %d, "
        "\"area\": %d, \"travels\": %d, \"enters\": %d, \"stops\": %d, \"last_travel_x\": %d, \"last_travel_y\": %d},\n",
        view.active ? "true" : "false", view.townMap ? "true" : "false", view.traveling ? "true" : "false",
        view.partyX, view.partyY, view.currentArea, gStats.travels, gStats.enters, gStats.stops,
        gStats.lastTravelX, gStats.lastTravelY);
    s->append(buf);
}

} // namespace fallout

#endif
