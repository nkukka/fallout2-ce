/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */

// World objects for the library (architecture §2.4, §3.7, task C01): enum_objects (hot points,
// on-screen, names, flags, handles), query_object, query_target, set_object_highlight,
// set_engine_cursor and query_tile's occupant. Tiles, screen_to_tile and the player fields of the
// host state are W01's (gamepad_walk.cc).

#include "gamepad_internal.h"

#if FALLOUT_GAMEPAD

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <string>
#include <unordered_map>
#include <vector>

#include "../actions.h"
#include "../animation.h"
#include "../combat.h"
#include "../critter.h"
#include "../game.h"
#include "../game_mouse.h"
#include "../interface.h"
#include "../item.h"
#include "../map.h"
#include "../object.h"
#include "../party_member.h"
#include "../proto.h"
#include "../proto_instance.h"
#include "../stat.h"
#include "../svga.h"
#include "../text_font.h"
#include "../tile.h"
#include "../window_manager.h"
#include "gamepad_ui.h"

namespace fallout {

namespace {

    // ---- handles ----
    // A handle names one object within one map generation. Object ids are not unique on every
    // map (two Arroyo critters share one), so the record keeps the object's address as well,
    // only ever compared, never dereferenced: resolve() looks the object up in the map's own
    // object list and checks address, id, pid and elevation. Handles of an old generation are
    // dropped, so a stale handle resolves to 0.
    struct HandleRecord {
        const Object* address;
        int id;
        int pid;
        int elevation;
        uint32_t generation;
    };

    std::unordered_map<uint64_t, HandleRecord> gHandles;
    std::unordered_map<const Object*, uint64_t> gHandleByAddress;
    uint32_t gHandleGeneration = 0;
    uint64_t gNextHandle = 1;

    void syncHandleGeneration()
    {
        const uint32_t generation = gamepadMapGeneration();
        if (generation != gHandleGeneration) {
            gHandles.clear();
            gHandleByAddress.clear();
            gHandleGeneration = generation;
        }
    }

    fgp_handle handleFor(Object* obj)
    {
        syncHandleGeneration();
        auto it = gHandleByAddress.find(obj);
        if (it != gHandleByAddress.end()) {
            const HandleRecord& rec = gHandles[it->second];
            if (rec.id == obj->id && rec.pid == obj->pid && rec.elevation == static_cast<int>(obj->elevation)) {
                return it->second;
            }
            gHandles.erase(it->second); // the address now holds another object
        }
        const uint64_t handle = gNextHandle++;
        gHandles[handle] = { obj, obj->id, obj->pid, static_cast<int>(obj->elevation), gHandleGeneration };
        gHandleByAddress[obj] = handle;
        return handle;
    }

    // ---- world state ----

    bool worldActive()
    {
        if (gamepadCurrentScreenTag() != nullptr || gDude == nullptr || gDude->tile < 0) {
            return false;
        }
        if ((GameMode::getCurrentGameMode() & GameMode::kWorldmap) != 0) {
            return false;
        }
        Window* iso = gIsoWindow != -1 ? windowGetWindow(gIsoWindow) : nullptr;
        return iso != nullptr && (iso->flags & WINDOW_HIDDEN) == 0;
    }

    // The visible part of the map: the iso window above the interface bar.
    Rect worldView()
    {
        Rect view;
        if (windowGetRect(gIsoWindow, &view) != 0) {
            view = { 0, 0, screenGetWidth() - 1, screenGetHeight() - 1 };
        }
        Window* bar = gInterfaceBarWindow != -1 ? windowGetWindow(gInterfaceBarWindow) : nullptr;
        if (bar != nullptr && (bar->flags & WINDOW_HIDDEN) == 0) {
            Rect barRect;
            if (windowGetRect(gInterfaceBarWindow, &barRect) == 0 && barRect.top - 1 < view.bottom) {
                view.bottom = barRect.top - 1;
            }
        }
        return view;
    }

    bool rectIntersects(const Rect& a, const Rect& b)
    {
        return a.left <= b.right && b.left <= a.right && a.top <= b.bottom && b.top <= a.bottom;
    }

    bool pointIn(const Rect& r, int x, int y)
    {
        return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
    }

    void tileCentre(int tile, int* x, int* y)
    {
        // tileToScreenXY gives the top-left of the tile's 32x16 box (as the engine's grid art and
        // _obj_intersects_with use it); the centre is (16, 8) further.
        tileToScreenXY(tile, x, y);
        *x += 16;
        *y += 8;
    }

    // ---- classification ----

    enum class Kind {
        None,
        Player,
        Critter,
        Item,
        Container,
        Door,
        Scenery,
        ExitGrid,
    };

    bool isExitGrid(Object* obj)
    {
        return ProtoId(obj).objectType() == OBJ_TYPE_MISC && isExitGridProtoId(ProtoId(obj));
    }

    Kind classify(Object* obj)
    {
        const ProtoId pid(obj);
        switch (pid.objectType()) {
        case OBJ_TYPE_CRITTER:
            return obj == gDude ? Kind::Player : Kind::Critter;
        case OBJ_TYPE_ITEM:
            return itemGetType(obj) == ITEM_TYPE_CONTAINER ? Kind::Container : Kind::Item;
        case OBJ_TYPE_SCENERY: {
            Proto* proto;
            if (protoGetProto(pid, &proto) == -1) {
                return Kind::None;
            }
            if (proto->scenery.type == SCENERY_TYPE_DOOR) {
                return Kind::Door;
            }
            return _obj_action_can_use(obj) ? Kind::Scenery : Kind::None;
        }
        case OBJ_TYPE_MISC:
            return isExitGrid(obj) ? Kind::ExitGrid : Kind::None;
        default:
            return Kind::None;
        }
    }

    uint32_t fgpKind(Kind kind)
    {
        switch (kind) {
        case Kind::Player:
            return FGP_OBJ_PLAYER;
        case Kind::Critter:
            return FGP_OBJ_CRITTER;
        case Kind::Item:
            return FGP_OBJ_ITEM;
        case Kind::Container:
            return FGP_OBJ_CONTAINER;
        case Kind::Door:
            return FGP_OBJ_DOOR;
        case Kind::Scenery:
            return FGP_OBJ_SCENERY_USABLE;
        case Kind::ExitGrid:
            return FGP_OBJ_EXIT_GRID;
        default:
            return 0;
        }
    }

    bool critterIsHostile(Object* critter)
    {
        return isInCombat() && !critterIsDead(critter)
            && critter->data.critter.combat.team != gDude->data.critter.combat.team;
    }

    // The verb of the default (left-click) action, as game_mouse.cc picks it; empty = Look only.
    const char* defaultVerb(Object* obj, Kind kind)
    {
        switch (kind) {
        case Kind::Critter:
            if (critterIsDead(obj)) {
                return obj->data.inventory.length > 0 ? "Loot" : "";
            }
            if (_obj_action_can_talk_to(obj)) {
                return isInCombat() ? "" : "Talk";
            }
            return critterFlagCheck(ProtoId(obj), CRITTER_NO_STEAL) ? "" : "Use";
        case Kind::Item:
            return "Get";
        case Kind::Container:
        case Kind::Door:
        case Kind::Scenery:
            return "Use";
        case Kind::ExitGrid:
            return "Exit";
        default:
            return "";
        }
    }

    uint32_t objectFlags(Object* obj, Kind kind, bool onScreen)
    {
        uint32_t flags = 0;
        if (onScreen) {
            flags |= FGP_OF_ON_SCREEN;
        }
        if (kind == Kind::Critter) {
            if (critterIsDead(obj)) {
                flags |= FGP_OF_DEAD;
                if (obj->data.inventory.length > 0) {
                    flags |= FGP_OF_HAS_LOOT;
                }
            } else if ((obj->data.critter.combat.results & DAM_KNOCKED_OUT) != 0) {
                flags |= FGP_OF_KNOCKED_OUT;
            }
            if (objectIsPartyMember(obj)) {
                flags |= FGP_OF_PARTY;
            } else if (critterIsHostile(obj)) {
                flags |= FGP_OF_HOSTILE;
            } else {
                flags |= FGP_OF_NEUTRAL;
            }
            if (_obj_action_can_talk_to(obj)) {
                flags |= FGP_OF_CAN_TALK;
            }
        }
        if (kind == Kind::Container && obj->data.inventory.length > 0) {
            flags |= FGP_OF_HAS_LOOT;
        }
        if ((kind == Kind::Door || kind == Kind::Container) && objectIsLocked(obj)) {
            flags |= FGP_OF_LOCKED;
        }
        if (defaultVerb(obj, kind)[0] != '\0') {
            flags |= FGP_OF_HAS_DEFAULT_ACTION;
        }
        return flags;
    }

    bool matchesFilter(Object* obj, Kind kind, uint32_t objFlags, uint32_t filter)
    {
        switch (kind) {
        case Kind::Player:
            return (filter & FGP_Q_SELF) != 0;
        case Kind::Critter:
            return (filter & FGP_Q_CRITTERS) != 0
                || ((filter & FGP_Q_HOSTILES) != 0 && (objFlags & FGP_OF_HOSTILE) != 0)
                || ((filter & FGP_Q_LOOT) != 0 && (objFlags & FGP_OF_HAS_LOOT) != 0);
        case Kind::Item:
            return (filter & FGP_Q_GROUND_ITEMS) != 0;
        case Kind::Container:
            return (filter & (FGP_Q_LOOT | FGP_Q_USABLE)) != 0;
        case Kind::Door:
            return (filter & FGP_Q_DOORS) != 0;
        case Kind::Scenery:
            return (filter & FGP_Q_USABLE) != 0;
        case Kind::ExitGrid:
            return (filter & FGP_Q_EXITS) != 0;
        default:
            (void)obj;
            return false;
        }
    }

    // The object a left click at (x, y) would hit, as gameMouseGetObjectUnderCursor decides it.
    Object* objectHitAt(int x, int y, bool includeDude)
    {
        ObjectWithFlags* entries;
        const int count = _obj_create_intersect_list(x, y, gElevation, OBJ_TYPE_INVALID, &entries);
        Object* found = nullptr;
        for (int index = count - 1; index >= 0; index--) {
            ObjectWithFlags* entry = &entries[index];
            if (!includeDude && entry->object == gDude) {
                continue;
            }
            found = entry->object;
            if ((entry->flags & OBJECT_HIDDEN) != 0 && (entry->flags & OBJECT_NO_SAVE) == 0) {
                if (ProtoId(entry->object).objectType() != OBJ_TYPE_CRITTER
                    || (entry->object->data.critter.combat.results & (DAM_KNOCKED_OUT | DAM_DEAD)) == 0) {
                    break;
                }
            }
        }
        if (count != 0) {
            _obj_delete_intersect_list(&entries);
        }
        return found;
    }

    // A visible pixel of obj that the engine's hit test resolves to obj. Samples a spiral of
    // points around the sprite's middle; the cheap opacity test runs first, the full hit test
    // only on opaque pixels. Falls back to the clamped middle when the sprite is fully covered.
    void hotPoint(Object* obj, Kind kind, const Rect& sprite, const Rect& view, int* hx, int* hy)
    {
        if (kind == Kind::ExitGrid) {
            tileCentre(obj->tile, hx, hy);
            return;
        }
        Rect r = sprite;
        r.left = std::max(r.left, view.left);
        r.top = std::max(r.top, view.top);
        r.right = std::min(r.right, view.right);
        r.bottom = std::min(r.bottom, view.bottom);
        const int cx = (r.left + r.right) / 2;
        // Lower middle: the body rather than the head or a tall prop's top.
        const int cy = r.top + (r.bottom - r.top) * 3 / 5;
        *hx = cx;
        *hy = cy;
        if (r.left > r.right || r.top > r.bottom) {
            return;
        }
        const int w = r.right - r.left + 1;
        const int h = r.bottom - r.top + 1;
        const int step = std::max(2, std::min(w, h) / 8);
        constexpr int kMaxRings = 10;
        for (int ring = 0; ring <= kMaxRings; ring++) {
            for (int dy = -ring; dy <= ring; dy++) {
                for (int dx = -ring; dx <= ring; dx++) {
                    if (std::max(std::abs(dx), std::abs(dy)) != ring) {
                        continue;
                    }
                    const int x = cx + dx * step;
                    const int y = cy + dy * step;
                    if (!pointIn(r, x, y)) {
                        continue;
                    }
                    if ((_obj_intersects_with(obj, x, y) & OBJECT_HIDDEN) == 0) {
                        continue;
                    }
                    if (objectHitAt(x, y, obj == gDude) == obj) {
                        *hx = x;
                        *hy = y;
                        return;
                    }
                }
            }
        }
    }

    void objectName(Object* obj, Kind kind, char* out, size_t cap)
    {
        const char* base = objectGetName(obj);
        if (base == nullptr) {
            base = "";
        }
        if (kind == Kind::ExitGrid) {
            const char* dest = nullptr;
            if (obj->data.misc.map >= 0) {
                dest = mapGetName(obj->data.misc.map, obj->data.misc.elevation);
            }
            if (dest != nullptr && dest[0] != '\0') {
                snprintf(out, cap, "%s: %s", base, dest);
                return;
            }
        }
        snprintf(out, cap, "%s", base);
    }

    bool fillObject(Object* obj, Kind kind, const Rect& view, fgp_object* out)
    {
        Rect sprite;
        objectGetRect(obj, &sprite);
        bool onScreen;
        if (kind == Kind::ExitGrid) {
            int x;
            int y;
            tileCentre(obj->tile, &x, &y);
            onScreen = pointIn(view, x, y);
        } else {
            onScreen = (obj->flags & OBJECT_HIDDEN) == 0 && rectIntersects(sprite, view);
        }

        memset(out, 0, sizeof(*out));
        out->handle = handleFor(obj);
        out->kind = fgpKind(kind);
        out->flags = objectFlags(obj, kind, onScreen);
        out->sprite_rect.x = sprite.left;
        out->sprite_rect.y = sprite.top;
        out->sprite_rect.w = sprite.right - sprite.left + 1;
        out->sprite_rect.h = sprite.bottom - sprite.top + 1;
        if (onScreen) {
            hotPoint(obj, kind, sprite, view, &out->hot_x, &out->hot_y);
        } else {
            out->hot_x = (sprite.left + sprite.right) / 2;
            out->hot_y = (sprite.top + sprite.bottom) / 2;
        }
        out->tile = obj->tile;
        out->hex_distance = obj->tile >= 0 && gDude->tile >= 0 ? tileDistanceBetween(gDude->tile, obj->tile) : -1;
        objectName(obj, kind, out->name, sizeof(out->name));
        return onScreen;
    }

    // Objects of the engine's own that are never candidates.
    bool isInternalObject(Object* obj)
    {
        return obj == gEgg || obj == gGameMouseBouncingCursor || obj == gGameMouseHexCursor
            || obj == gGameMouseLandingMarker;
    }

    Object* resolve(fgp_handle handle)
    {
        if (handle == FGP_HANDLE_NONE || !worldActive()) {
            return nullptr;
        }
        syncHandleGeneration();
        auto it = gHandles.find(handle);
        if (it == gHandles.end() || it->second.generation != gHandleGeneration) {
            return nullptr;
        }
        const HandleRecord& rec = it->second;
        // Only objects placed on the map's elevation count: a thing picked up or destroyed is gone.
        for (Object* obj = objectFindFirstAtElevation(static_cast<MapElevation>(rec.elevation)); obj != nullptr;
             obj = objectFindNextAtElevation()) {
            if (obj == rec.address) {
                if (obj->id != rec.id || obj->pid != rec.pid || obj->tile < 0) {
                    return nullptr;
                }
                return obj;
            }
        }
        return nullptr;
    }

    // ---- highlight ----
    // Our outline replaces whatever outline the object had; that outline comes back on clear,
    // unless the engine changed the outline in between (then the engine's value stays).
    struct Highlight {
        int previous;
        int ours;
    };
    std::unordered_map<Object*, Highlight> gHighlights;

    int outlineFor(Object* obj, int32_t style)
    {
        const bool critter = ProtoId(obj).objectType() == OBJ_TYPE_CRITTER && !critterIsDead(obj);
        const bool hostile = critter && critterIsHostile(obj);
        const bool party = critter && objectIsPartyMember(obj);
        if (style == FGP_HL_FOCUS) {
            if (hostile) return OUTLINE_TYPE_HOSTILE;
            if (party) return OUTLINE_TYPE_FRIENDLY;
            return OUTLINE_TYPE_ITEM;
        }
        // FGP_HL_FAINT: static, blended colours.
        return (hostile ? OUTLINE_TYPE_SAME_TEAM : OUTLINE_TYPE_BODY) | OUTLINE_PALETTED;
    }

    void refreshObject(Object* obj)
    {
        Rect rect;
        objectGetRect(obj, &rect);
        tileWindowRefreshRect(&rect, obj->elevation);
    }

    void clearHighlight(Object* obj)
    {
        auto it = gHighlights.find(obj);
        if (it == gHighlights.end()) {
            return;
        }
        if (static_cast<int>(obj->outline) == it->second.ours) {
            // The rect is taken while the outline is still on: objectGetRect grows it by the
            // outline's pixel, which would otherwise stay on screen (as objectClearOutline does).
            Rect rect;
            objectGetRect(obj, &rect);
            obj->outline = static_cast<OutlineType>(it->second.previous);
            tileWindowRefreshRect(&rect, obj->elevation);
        }
        gHighlights.erase(it);
    }

    // ---- engine cursor ----
    bool gCursorSuppressed = false;

    GameMouseMode gameMouseModeFor(int32_t mode)
    {
        switch (mode) {
        case FGP_CURSOR_MOVE:
            return GAME_MOUSE_MODE_MOVE;
        case FGP_CURSOR_CROSSHAIR:
            return GAME_MOUSE_MODE_CROSSHAIR;
        case FGP_CURSOR_USE:
            return GAME_MOUSE_MODE_USE_CROSSHAIR;
        default:
            return GAME_MOUSE_MODE_ARROW;
        }
    }

} // namespace

bool gamepadAdapterCursorSuppressed()
{
    return gCursorSuppressed;
}

int gamepadEnumObjects(void*, uint32_t filter, fgp_object* out, int cap)
{
    if (!worldActive()) {
        return 0;
    }
    const Rect view = worldView();
    const bool onScreenOnly = (filter & FGP_Q_ONSCREEN_ONLY) != 0;
    int total = 0;
    for (Object* obj = objectFindFirstAtElevation(gElevation); obj != nullptr; obj = objectFindNextAtElevation()) {
        if (isInternalObject(obj) || obj->tile < 0) {
            continue;
        }
        const Kind kind = classify(obj);
        if (kind == Kind::None) {
            continue;
        }
        if (kind != Kind::ExitGrid && (obj->flags & OBJECT_HIDDEN) != 0) {
            continue;
        }
        // Cheap pre-filter: flags without the hot-point search.
        Rect sprite;
        objectGetRect(obj, &sprite);
        bool onScreen;
        if (kind == Kind::ExitGrid) {
            int x;
            int y;
            tileCentre(obj->tile, &x, &y);
            onScreen = pointIn(view, x, y);
        } else {
            onScreen = rectIntersects(sprite, view);
        }
        if (onScreenOnly && !onScreen) {
            continue;
        }
        if (!matchesFilter(obj, kind, objectFlags(obj, kind, onScreen), filter)) {
            continue;
        }
        if (total < cap && out != nullptr) {
            fillObject(obj, kind, view, &out[total]);
        }
        total++;
    }
    return total;
}

int gamepadQueryObject(void*, fgp_handle h, fgp_object* out)
{
    Object* obj = resolve(h);
    if (obj == nullptr || out == nullptr) {
        return 0;
    }
    const Kind kind = classify(obj);
    if (kind == Kind::None || (kind != Kind::ExitGrid && (obj->flags & OBJECT_HIDDEN) != 0)) {
        return 0;
    }
    fillObject(obj, kind, worldView(), out);
    return 1;
}

int gamepadQueryTarget(void*, fgp_handle h, fgp_target_info* out)
{
    Object* obj = resolve(h);
    if (obj == nullptr || out == nullptr) {
        return 0;
    }
    const Kind kind = classify(obj);
    memset(out, 0, sizeof(*out));
    objectName(obj, kind, out->name, sizeof(out->name));
    snprintf(out->verb, sizeof(out->verb), "%s", defaultVerb(obj, kind));
    out->hit_chance = -1;
    out->ap_cost = -1;
    out->ap_have = isInCombat() ? gDude->data.critter.combat.ap : -1;
    out->in_range = 1;
    out->blocked = 0;
    if (isInCombat() && kind == Kind::Critter && !critterIsDead(obj)) {
        int accuracy;
        out->in_range = _combat_to_hit(obj, &accuracy) ? 1 : 0;
        out->hit_chance = accuracy;
        HitMode hitMode;
        bool aiming;
        if (interfaceGetCurrentHitMode(&hitMode, &aiming) == 0) {
            out->ap_cost = itemGetActionPointCost(gDude, hitMode, aiming);
        }
        out->blocked = _combat_is_shot_blocked(gDude, gDude->tile, obj->tile, obj, nullptr) ? 1 : 0;
    }
    return 1;
}

void gamepadSetObjectHighlight(void*, fgp_handle h, int32_t style)
{
    Object* obj = resolve(h);
    if (obj == nullptr) {
        return;
    }
    if (style == FGP_HL_NONE) {
        clearHighlight(obj);
        return;
    }
    if ((obj->flags & OBJECT_NO_HIGHLIGHT) != 0) {
        return;
    }
    const int outline = outlineFor(obj, style);
    auto it = gHighlights.find(obj);
    if (it == gHighlights.end()) {
        gHighlights[obj] = { static_cast<int>(obj->outline), outline };
    } else {
        if (static_cast<int>(obj->outline) != it->second.ours) {
            it->second.previous = static_cast<int>(obj->outline);
        }
        it->second.ours = outline;
    }
    if ((obj->flags & OBJECT_HIDDEN) != 0) {
        obj->outline = static_cast<OutlineType>(outline | OUTLINE_DISABLED);
        gHighlights[obj].ours = outline | static_cast<int>(OUTLINE_DISABLED);
    } else {
        obj->outline = static_cast<OutlineType>(outline);
    }
    refreshObject(obj);
}

int gamepadRasterizeText(void*, const char* utf8, int32_t font, uint32_t rgba, void** px, int32_t* w, int32_t* h)
{
    if (utf8 == nullptr || px == nullptr || w == nullptr || h == nullptr || utf8[0] == '\0') {
        return 0;
    }
    // The engine's own font, drawn as the engine does into an 8-bit buffer, then turned into
    // RGBA: palette index 1 is the text, 2 its one-pixel black shadow (so it reads on any map).
    const int previous = fontGetCurrent();
    fontSetCurrent(font > 0 ? font : 101);
    const int textW = fontGetStringWidth(utf8);
    const int textH = fontGetLineHeight();
    const int width = textW + 1;
    const int height = textH + 1;
    int result = 0;
    if (textW > 0 && textH > 0) {
        std::vector<unsigned char> index(static_cast<size_t>(width) * height, 0);
        fontDrawText(index.data() + width + 1, utf8, width - 1, width, static_cast<Color>(2));
        fontDrawText(index.data(), utf8, width - 1, width, static_cast<Color>(1));
        unsigned char* out = static_cast<unsigned char*>(malloc(index.size() * 4));
        if (out != nullptr) {
            const unsigned char r = rgba >> 24;
            const unsigned char g = rgba >> 16;
            const unsigned char b = rgba >> 8;
            const unsigned char a = rgba;
            for (size_t i = 0; i < index.size(); i++) {
                unsigned char* p = out + i * 4;
                if (index[i] == 1) {
                    p[0] = r, p[1] = g, p[2] = b, p[3] = a;
                } else if (index[i] == 2) {
                    p[0] = 0, p[1] = 0, p[2] = 0, p[3] = a;
                } else {
                    p[0] = p[1] = p[2] = p[3] = 0;
                }
            }
            *px = out;
            *w = width;
            *h = height;
            result = 1;
        }
    }
    fontSetCurrent(previous);
    return result;
}

void gamepadForgetHighlights()
{
    // Objects of the old map are gone: their outline records point at freed memory.
    gHighlights.clear();
}

void gamepadSetEngineCursor(void*, int32_t visible, int32_t mode)
{
    // Visibility is the adapter's own: mouseHideCursor would also stop the engine reading the
    // pointer, so the pad could no longer click. Only the drawing is suppressed (mouse.cc,
    // game_mouse.cc).
    gCursorSuppressed = visible == 0;
    if (visible != 0 && mode >= FGP_CURSOR_ARROW && mode <= FGP_CURSOR_USE && worldActive()) {
        const GameMouseMode want = gameMouseModeFor(mode);
        if (gameMouseGetMode() != want) {
            gameMouseSetMode(want);
        }
    }
}

fgp_handle gamepadTileOccupant(int tile)
{
    fgp_handle occupant = FGP_HANDLE_NONE;
    if (!worldActive() || !tileIsValid(tile)) {
        return occupant;
    }
    for (Object* obj = objectFindFirstAtLocation(gElevation, tile); obj != nullptr; obj = objectFindNextAtLocation()) {
        if (isInternalObject(obj) || obj == gDude) {
            continue;
        }
        const Kind kind = classify(obj);
        if (kind != Kind::None && (obj->flags & OBJECT_HIDDEN) == 0) {
            occupant = handleFor(obj);
        }
    }
    return occupant;
}

// ---- acts (A01): FGP_CMD_INTERACT / FGP_CMD_LOOK ----
// The native paths a left click takes (game_mouse.cc, _gmouse_handle_event): the engine registers
// the walk to the thing and the action itself, so AP, scripts and XP stay native.

namespace {

    struct LastAct {
        int count = 0;
        int type = 0;
        int result = 0; // 1 = started, 0 = refused
        fgp_handle handle = FGP_HANDLE_NONE;
        std::string name;
        std::string verb;
        int kind = 0;
        int tile = -1;
    } gLastAct;

    const char* kindName(Kind kind)
    {
        switch (kind) {
        case Kind::Critter:
            return "critter";
        case Kind::Item:
            return "item";
        case Kind::Container:
            return "container";
        case Kind::Door:
            return "door";
        case Kind::Scenery:
            return "scenery";
        case Kind::ExitGrid:
            return "exit_grid";
        default:
            return "none";
        }
    }

    bool doInteract(Object* obj, Kind kind)
    {
        switch (kind) {
        case Kind::Critter:
            if (critterIsDead(obj)) {
                return actionLootCritter(gDude, obj) != -1;
            }
            if (_obj_action_can_talk_to(obj)) {
                if (isInCombat()) {
                    return false; // the engine only examines a talker in combat
                }
                return actionTalk(gDude, obj) != -1;
            }
            if (critterFlagCheck(ProtoId(obj), CRITTER_NO_STEAL)) {
                return false;
            }
            return actionLootCritter(gDude, obj) != -1;
        case Kind::Item:
        case Kind::Container:
            return actionPickUp(gDude, obj) != -1;
        case Kind::Door:
        case Kind::Scenery:
            return _action_use_an_object(gDude, obj) != -1;
        case Kind::ExitGrid:
            return dudeMoveToTile(obj->tile, false) == 0;
        default:
            return false;
        }
    }

} // namespace

int gamepadWorldPerform(const fgp_command* cmd)
{
    Object* obj = resolve(cmd->target);
    if (obj == nullptr) {
        return 0;
    }
    const Kind kind = classify(obj);
    if (kind == Kind::None || (kind != Kind::ExitGrid && (obj->flags & OBJECT_HIDDEN) != 0)) {
        return 0;
    }
    bool ok = false;
    if (cmd->type == FGP_CMD_LOOK) {
        if (objectExamine(gDude, obj) == -1) {
            objectLookAt(gDude, obj);
        }
        ok = true; // as the engine's own Look: the text goes to the message window
    } else if (cmd->type == FGP_CMD_INTERACT) {
        ok = doInteract(obj, kind);
    } else {
        return 0;
    }
    gLastAct.count++;
    gLastAct.type = cmd->type;
    gLastAct.result = ok ? 1 : 0;
    gLastAct.handle = cmd->target;
    char name[64];
    objectName(obj, kind, name, sizeof(name));
    gLastAct.name = name;
    gLastAct.verb = defaultVerb(obj, kind);
    gLastAct.kind = static_cast<int>(kind);
    gLastAct.tile = obj->tile;
    return ok ? 1 : 0;
}

void gamepadWorldHostJson(std::string* s)
{
    char buf[256];
    // The last act and the live state of the thing it acted on; doors report open (walk-through).
    if (gLastAct.count > 0) {
        Object* obj = resolve(gLastAct.handle);
        const Kind kind = obj != nullptr ? classify(obj) : Kind::None;
        snprintf(buf, sizeof(buf), "  \"last_act\": {\"count\": %d, \"type\": %d, \"result\": %d, \"kind\": \"%s\", \"tile\": %d, \"live\": %s, ",
            gLastAct.count, gLastAct.type, gLastAct.result, kindName(static_cast<Kind>(gLastAct.kind)), gLastAct.tile, obj != nullptr ? "true" : "false");
        s->append(buf);
        s->append("\"name\": \"");
        for (char c : gLastAct.name) {
            if (c != '"' && c != '\\') {
                s->push_back(c);
            }
        }
        s->append("\"");
        if (kind == Kind::Door) {
            snprintf(buf, sizeof(buf), ", \"open\": %s, \"locked\": %s", (obj->flags & OBJECT_OPEN_DOOR) == OBJECT_OPEN_DOOR ? "true" : "false",
                objectIsLocked(obj) ? "true" : "false");
            s->append(buf);
        }
        s->append("},\n");
    }
    // Doors on the map, for scripts that look one up by tile.
    if (worldActive()) {
        s->append("  \"doors\": [");
        bool first = true;
        for (Object* obj = objectFindFirstAtElevation(gElevation); obj != nullptr; obj = objectFindNextAtElevation()) {
            if (obj->tile < 0 || classify(obj) != Kind::Door) {
                continue;
            }
            snprintf(buf, sizeof(buf), "%s{\"tile\": %d, \"dist\": %d, \"open\": %s, \"locked\": %s}", first ? "" : ", ", obj->tile,
                tileDistanceBetween(gDude->tile, obj->tile), (obj->flags & OBJECT_OPEN_DOOR) == OBJECT_OPEN_DOOR ? "true" : "false",
                objectIsLocked(obj) ? "true" : "false");
            s->append(buf);
            first = false;
        }
        s->append("],\n");
    }
    const bool active = worldActive();
    snprintf(buf, sizeof(buf), "  \"world_active\": %s,\n  \"cursor_suppressed\": %s,\n", active ? "true" : "false",
        gCursorSuppressed ? "true" : "false");
    s->append(buf);
    if (gGameMouseHexCursor != nullptr) {
        snprintf(buf, sizeof(buf), "  \"hex_cursor\": {\"tile\": %d, \"hidden\": %s},\n", gGameMouseHexCursor->tile,
            (gGameMouseHexCursor->flags & OBJECT_HIDDEN) != 0 ? "true" : "false");
        s->append(buf);
    }
}

} // namespace fallout

#endif
