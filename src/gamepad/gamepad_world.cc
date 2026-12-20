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
#include "../color.h"
#include "../combat.h"
#include "../critter.h"
#include "../dbox.h"
#include "../game.h"
#include "../game_mouse.h"
#include "../input.h"
#include "../interface.h"
#include "../inventory.h"
#include "../item.h"
#include "../kb.h"
#include "../map.h"
#include "../object.h"
#include "../party_member.h"
#include "../proto.h"
#include "../proto_instance.h"
#include "../settings.h"
#include "../skill.h"
#include "../skilldex.h"
#include "../stat.h"
#include "../svga.h"
#include "../text_font.h"
#include "../tile.h"
#include "../window_manager.h"
#include "gamepad_ui.h"

namespace fallout {

// The hex cursor's last AP preview (gamepadAdapterNoteHexPreview).
static int gHexPreviewTile = -1;
static char gHexPreviewText[8];
static int gHexPreviews = 0;

// X01: the player's last attack (gamepadAdapterNoteAttack, any input route) and the last
// FGP_CMD_ATTACK the library sent.
static struct {
    int count = 0;
    fgp_handle handle = FGP_HANDLE_NONE;
    int hitLocation = -1;
    int tile = -1;
    int hpBefore = -1;
    int hpFirst = -1; // hit points before the first attack on this target
} gLastAttack;
static struct {
    int count = 0;
    int aimed = 0;
    int confirm = 0; // asked "Attack <name>?"
    int confirmed = -1; // the answer: 1 yes, 0 no, -1 not asked
    int result = 0;
} gLastAttackCmd;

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
        // U01: scenery that is not usable itself but has a script, so an item may still be used
        // on it (use_obj_on_p). Only reported for FGP_Q_SCRIPTED and query_object.
        ScriptedScenery,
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

    // classify(), plus scripted scenery (U01 use-on targets).
    Kind classifyForUse(Object* obj)
    {
        const Kind kind = classify(obj);
        if (kind == Kind::None && ProtoId(obj).objectType() == OBJ_TYPE_SCENERY && obj->sid != -1) {
            return Kind::ScriptedScenery;
        }
        return kind;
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
        case Kind::ScriptedScenery:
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
            // X01: combat's first selection prefers hostiles in line of sight (the engine's
            // own "aim blocked" test from the player's hex).
            if (isInCombat() && obj != gDude && gDude != nullptr && obj->elevation == gDude->elevation
                && !_combat_is_shot_blocked(gDude, gDude->tile, obj->tile, obj, nullptr)) {
                flags |= FGP_OF_IN_LOS;
            }
        }
        if (kind == Kind::Container && obj->data.inventory.length > 0) {
            flags |= FGP_OF_HAS_LOOT;
        }
        if ((kind == Kind::Door || kind == Kind::Container) && objectIsLocked(obj)) {
            flags |= FGP_OF_LOCKED;
        }
        if (kind == Kind::ScriptedScenery) {
            flags |= FGP_OF_SCRIPTED;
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
        case Kind::ScriptedScenery:
            return (filter & FGP_Q_SCRIPTED) != 0;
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
        const Kind kind = (filter & FGP_Q_SCRIPTED) != 0 ? classifyForUse(obj) : classify(obj);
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
    const Kind kind = classifyForUse(obj);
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
        int accuracy = -1;
        // X01: _combat_to_hit leaves accuracy unset when the shot is refused (out of range, no
        // ammo, not enough AP, blocked): the chance is unknown then. "Out of range" is only the
        // engine's own out-of-range refusal.
        out->hit_chance = _combat_to_hit(obj, &accuracy) ? accuracy : -1;
        HitMode hitMode;
        bool aiming;
        if (interfaceGetCurrentHitMode(&hitMode, &aiming) == 0) {
            out->ap_cost = itemGetActionPointCost(gDude, hitMode, aiming);
            out->in_range = _combat_check_bad_shot(gDude, obj, hitMode, aiming) == COMBAT_BAD_SHOT_OUT_OF_RANGE ? 0 : 1;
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
        int arg = 0; // FGP_CMD_RADIAL_PICK: the wheel verb (kWheel* / GAME_MOUSE_ACTION_MENU_ITEM_*)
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
        case Kind::ScriptedScenery:
            return "scenery";
        case Kind::ExitGrid:
            return "exit_grid";
        case Kind::Player:
            return "player";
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

    // ---- action wheel (Q01): the verbs of the engine's own action menu ----
    // game_mouse.cc builds the menu of a long left click per object type; the wheel offers the
    // same verbs. The default action is tap A's (doInteract), so the up wedge and tap A agree.

    constexpr int kWheelInteract = 100; // command of the default-action entry

    // gameMouseLongPressUsesLootActionForCritter (game_mouse.cc, static there) without its check
    // that the engine's menu art has room for seven entries: the wheel always has room.
    bool partyTradeFromMenu(Object* obj)
    {
        return settings.qol.party_trade_from_menu && obj != gDude && !isInCombat()
            && objectIsPartyMember(obj) && _obj_action_can_talk_to(obj);
    }

    // The engine menu entries (GAME_MOUSE_ACTION_MENU_ITEM_*) of a long click on obj, as
    // game_mouse.cc lists them, without Cancel.
    std::vector<int> engineMenu(Object* obj)
    {
        std::vector<int> items;
        switch (FrmId(obj).objectType()) {
        case OBJ_TYPE_ITEM:
            items.push_back(GAME_MOUSE_ACTION_MENU_ITEM_USE);
            items.push_back(GAME_MOUSE_ACTION_MENU_ITEM_LOOK);
            if (itemGetType(obj) == ITEM_TYPE_CONTAINER) {
                items.push_back(GAME_MOUSE_ACTION_MENU_ITEM_INVENTORY);
                items.push_back(GAME_MOUSE_ACTION_MENU_ITEM_USE_SKILL);
            }
            break;
        case OBJ_TYPE_CRITTER:
            if (obj == gDude) {
                items.push_back(GAME_MOUSE_ACTION_MENU_ITEM_ROTATE);
            } else {
                if (_obj_action_can_talk_to(obj)) {
                    if (!isInCombat()) {
                        items.push_back(GAME_MOUSE_ACTION_MENU_ITEM_TALK);
                    }
                    if (partyTradeFromMenu(obj)) {
                        items.push_back(GAME_MOUSE_ACTION_MENU_ITEM_USE);
                    }
                } else if (!critterFlagCheck(ProtoId(obj), CRITTER_NO_STEAL)) {
                    items.push_back(GAME_MOUSE_ACTION_MENU_ITEM_USE);
                }
                if (actionCheckPush(gDude, obj)) {
                    items.push_back(GAME_MOUSE_ACTION_MENU_ITEM_PUSH);
                }
            }
            items.push_back(GAME_MOUSE_ACTION_MENU_ITEM_LOOK);
            items.push_back(GAME_MOUSE_ACTION_MENU_ITEM_INVENTORY);
            items.push_back(GAME_MOUSE_ACTION_MENU_ITEM_USE_SKILL);
            break;
        case OBJ_TYPE_SCENERY:
            if (_obj_action_can_use(obj)) {
                items.push_back(GAME_MOUSE_ACTION_MENU_ITEM_USE);
            }
            items.push_back(GAME_MOUSE_ACTION_MENU_ITEM_LOOK);
            items.push_back(GAME_MOUSE_ACTION_MENU_ITEM_INVENTORY);
            items.push_back(GAME_MOUSE_ACTION_MENU_ITEM_USE_SKILL);
            break;
        case OBJ_TYPE_WALL:
            items.push_back(GAME_MOUSE_ACTION_MENU_ITEM_LOOK);
            if (_obj_action_can_use(obj)) {
                items.push_back(GAME_MOUSE_ACTION_MENU_ITEM_INVENTORY);
            }
            break;
        default:
            break;
        }
        return items;
    }

    // The action-menu art (interface.lst) of a menu entry, normal frame; the wheel's icon id.
    int menuIcon(int item)
    {
        switch (item) {
        case GAME_MOUSE_ACTION_MENU_ITEM_INVENTORY:
            return static_cast<int>(InterfaceFrameId::Inventory);
        case GAME_MOUSE_ACTION_MENU_ITEM_LOOK:
            return static_cast<int>(InterfaceFrameId::Look);
        case GAME_MOUSE_ACTION_MENU_ITEM_ROTATE:
            return static_cast<int>(InterfaceFrameId::Rotate);
        case GAME_MOUSE_ACTION_MENU_ITEM_TALK:
            return static_cast<int>(InterfaceFrameId::Talk);
        case GAME_MOUSE_ACTION_MENU_ITEM_USE:
            return static_cast<int>(InterfaceFrameId::UseGet);
        case GAME_MOUSE_ACTION_MENU_ITEM_USE_SKILL:
            return static_cast<int>(InterfaceFrameId::Skill);
        case GAME_MOUSE_ACTION_MENU_ITEM_PUSH:
            return static_cast<int>(InterfaceFrameId::Push);
        default:
            return -1;
        }
    }

    // Wheel slot art by name (the library's data icons, query icon.<name>): the action menu's
    // icons for the object verbs, the interface bar's buttons and the Pip-Boy alarm clock for the
    // shortcuts. ActionMove (msef003.frm, the engine's move cursor) stands for Approach.
    const struct {
        const char* name;
        InterfaceFrameId frame;
    } kNamedIcons[] = {
        { "use", InterfaceFrameId::UseGet },
        { "talk", InterfaceFrameId::Talk },
        { "use_item_on", InterfaceFrameId::Inventory },
        { "use_skill_on", InterfaceFrameId::Skill },
        { "look", InterfaceFrameId::Look },
        { "push", InterfaceFrameId::Push },
        { "rotate", InterfaceFrameId::Rotate },
        { "approach", InterfaceFrameId::ActionMove },
        { "inventory", InterfaceFrameId::InventoryButtonUp },
        { "skilldex", InterfaceFrameId::Skill },
        { "pipboy", InterfaceFrameId::PipBoyButtonUp },
        { "automap", InterfaceFrameId::AutomapButtonUp },
        { "rest", InterfaceFrameId::PipBoySleepAlarmOut },
        { "character", InterfaceFrameId::CharacterButtonUp },
    };

    bool knownIcon(int icon)
    {
        for (int item = 0; item < GAME_MOUSE_ACTION_MENU_ITEM_COUNT; item++) {
            if (menuIcon(item) == icon) {
                return true;
            }
        }
        for (const auto& named : kNamedIcons) {
            if (static_cast<int>(named.frame) == icon) {
                return true;
            }
        }
        return false;
    }

    void addItem(std::vector<fgp_radial_item>* out, int32_t slot, const char* label, int command, int icon)
    {
        fgp_radial_item it;
        memset(&it, 0, sizeof(it));
        it.slot = slot;
        snprintf(it.label, sizeof(it.label), "%s", label);
        it.icon = icon;
        it.command = command;
        it.arg = 0;
        it.enabled = 1;
        out->push_back(it);
    }

    std::vector<fgp_radial_item> wheelItems(Object* obj, Kind kind)
    {
        std::vector<fgp_radial_item> out;
        const std::vector<int> menu = engineMenu(obj);
        auto has = [&](int item) { return std::find(menu.begin(), menu.end(), item) != menu.end(); };
        // Up: the default action (what tap A does), with the icon of the engine verb behind it.
        const char* verb = kind == Kind::Player ? "" : defaultVerb(obj, kind);
        bool defaultIsTalk = strcmp(verb, "Talk") == 0;
        if (verb[0] != '\0') {
            addItem(&out, FGP_RADIAL_DEFAULT, verb, kWheelInteract,
                menuIcon(defaultIsTalk ? GAME_MOUSE_ACTION_MENU_ITEM_TALK : GAME_MOUSE_ACTION_MENU_ITEM_USE));
        }
        // A second engine verb the default does not cover (party trade, or stealing from a talker).
        if (has(GAME_MOUSE_ACTION_MENU_ITEM_USE) && (defaultIsTalk || verb[0] == '\0')) {
            addItem(&out, defaultIsTalk ? FGP_RADIAL_EXTRA : FGP_RADIAL_DEFAULT, "Use", GAME_MOUSE_ACTION_MENU_ITEM_USE,
                menuIcon(GAME_MOUSE_ACTION_MENU_ITEM_USE));
        }
        if (has(GAME_MOUSE_ACTION_MENU_ITEM_INVENTORY)) {
            addItem(&out, FGP_RADIAL_USE_ITEM_ON, "Use item on", GAME_MOUSE_ACTION_MENU_ITEM_INVENTORY,
                menuIcon(GAME_MOUSE_ACTION_MENU_ITEM_INVENTORY));
        }
        if (has(GAME_MOUSE_ACTION_MENU_ITEM_USE_SKILL)) {
            addItem(&out, FGP_RADIAL_USE_SKILL_ON, "Use skill on", GAME_MOUSE_ACTION_MENU_ITEM_USE_SKILL,
                menuIcon(GAME_MOUSE_ACTION_MENU_ITEM_USE_SKILL));
        }
        // Look: always (the engine examines anything, exit grids included).
        addItem(&out, FGP_RADIAL_LOOK, "Look", GAME_MOUSE_ACTION_MENU_ITEM_LOOK, menuIcon(GAME_MOUSE_ACTION_MENU_ITEM_LOOK));
        if (has(GAME_MOUSE_ACTION_MENU_ITEM_PUSH)) {
            addItem(&out, FGP_RADIAL_PUSH, "Push", GAME_MOUSE_ACTION_MENU_ITEM_PUSH, menuIcon(GAME_MOUSE_ACTION_MENU_ITEM_PUSH));
        }
        if (has(GAME_MOUSE_ACTION_MENU_ITEM_ROTATE)) {
            addItem(&out, FGP_RADIAL_ROTATE, "Rotate", GAME_MOUSE_ACTION_MENU_ITEM_ROTATE,
                menuIcon(GAME_MOUSE_ACTION_MENU_ITEM_ROTATE));
        }
        return out;
    }

    // The engine's own handling of a picked menu entry (game_mouse.cc, _gmouse_handle_event).
    bool doWheelVerb(Object* obj, Kind kind, int verb)
    {
        switch (verb) {
        case kWheelInteract:
            return doInteract(obj, kind);
        case GAME_MOUSE_ACTION_MENU_ITEM_LOOK:
            if (objectExamine(gDude, obj) == -1) {
                objectLookAt(gDude, obj);
            }
            return true;
        case GAME_MOUSE_ACTION_MENU_ITEM_ROTATE: {
            Rect rect;
            if (objectRotateClockwise(obj, &rect) == 0) {
                tileWindowRefreshRect(&rect, obj->elevation);
            }
            return true;
        }
        case GAME_MOUSE_ACTION_MENU_ITEM_TALK:
            return actionTalk(gDude, obj) != -1;
        case GAME_MOUSE_ACTION_MENU_ITEM_USE:
            switch (FrmId(obj).objectType()) {
            case OBJ_TYPE_SCENERY:
                return _action_use_an_object(gDude, obj) != -1;
            case OBJ_TYPE_CRITTER:
                if (partyTradeFromMenu(obj)) {
                    return actionUseSkill(gDude, obj, SKILL_STEAL) != -1;
                }
                return actionLootCritter(gDude, obj) != -1;
            default:
                return actionPickUp(gDude, obj) != -1;
            }
        case GAME_MOUSE_ACTION_MENU_ITEM_INVENTORY:
            // The item picker (the engine's use-item-on inventory), then the use on obj.
            inventoryOpenUseItemOn(obj);
            return true;
        case GAME_MOUSE_ACTION_MENU_ITEM_USE_SKILL: {
            Skill skill = SKILL_INVALID;
            switch (skilldexOpen()) {
            case SKILLDEX_RC_SNEAK:
                _action_skill_use(SKILL_SNEAK);
                return true;
            case SKILLDEX_RC_LOCKPICK:
                skill = SKILL_LOCKPICK;
                break;
            case SKILLDEX_RC_STEAL:
                skill = SKILL_STEAL;
                break;
            case SKILLDEX_RC_TRAPS:
                skill = SKILL_TRAPS;
                break;
            case SKILLDEX_RC_FIRST_AID:
                skill = SKILL_FIRST_AID;
                break;
            case SKILLDEX_RC_DOCTOR:
                skill = SKILL_DOCTOR;
                break;
            case SKILLDEX_RC_SCIENCE:
                skill = SKILL_SCIENCE;
                break;
            case SKILLDEX_RC_REPAIR:
                skill = SKILL_REPAIR;
                break;
            default:
                return true; // closed without a skill: nothing to do
            }
            return actionUseSkill(gDude, obj, skill) != -1;
        }
        case GAME_MOUSE_ACTION_MENU_ITEM_PUSH:
            return actionPush(gDude, obj) != -1;
        default:
            return false;
        }
    }

} // namespace

int gamepadQueryObjectActions(void*, fgp_handle h, fgp_radial_item* out, int cap)
{
    Object* obj = resolve(h);
    if (obj == nullptr) {
        return 0;
    }
    const Kind kind = classify(obj);
    if (kind == Kind::None) {
        return 0;
    }
    const std::vector<fgp_radial_item> items = wheelItems(obj, kind);
    for (int i = 0; out != nullptr && i < cap && i < static_cast<int>(items.size()); i++) {
        out[i] = items[i];
    }
    return static_cast<int>(items.size());
}

int gamepadIconByName(const char* name)
{
    for (const auto& named : kNamedIcons) {
        if (strcmp(named.name, name) == 0) {
            return static_cast<int>(named.frame);
        }
    }
    return -1;
}

int gamepadFetchIcon(void*, int32_t icon, void** px, int32_t* w, int32_t* h)
{
    if (px == nullptr || w == nullptr || h == nullptr || !knownIcon(icon) || gSdlSurface == nullptr
        || gSdlSurface->format->palette == nullptr) {
        return 0;
    }
    CacheEntry* handle;
    Art* art = artLock(InterfaceFrmId(static_cast<InterfaceFrameId>(icon)), &handle);
    if (art == nullptr) {
        return 0;
    }
    int result = 0;
    const int width = artGetWidth(art);
    const int height = artGetHeight(art);
    const unsigned char* data = artGetFrameData(art);
    if (data != nullptr && width > 0 && height > 0) {
        unsigned char* rgba = static_cast<unsigned char*>(malloc(static_cast<size_t>(width) * height * 4));
        if (rgba != nullptr) {
            // The colours the screen shows now (palette, gamma, fades); index 0 is transparent.
            const SDL_Color* colors = gSdlSurface->format->palette->colors;
            for (int i = 0; i < width * height; i++) {
                const unsigned char index = data[i];
                unsigned char* p = rgba + static_cast<size_t>(i) * 4;
                p[0] = colors[index].r;
                p[1] = colors[index].g;
                p[2] = colors[index].b;
                p[3] = index == 0 ? 0 : 255;
            }
            *px = rgba;
            *w = width;
            *h = height;
            result = 1;
        }
    }
    artUnlock(handle);
    return result;
}

int gamepadQueryHandle(void*, const char* name, fgp_handle* out)
{
    if (name == nullptr || out == nullptr) {
        return 0;
    }
    if (strcmp(name, "player") == 0 && worldActive()) {
        *out = handleFor(gDude);
        return 1;
    }
    if (strcmp(name, "combat.last_target") == 0 && worldActive() && gLastAttack.handle != FGP_HANDLE_NONE
        && resolve(gLastAttack.handle) != nullptr) {
        *out = gLastAttack.handle;
        return 1;
    }
    return 0;
}

// U01, below: FGP_CMD_USE_SKILL_ON / FGP_CMD_USE_ITEM_ON with arg -1.
bool gamepadUseOn(Object* obj, int type);

// X01: FGP_CMD_ATTACK (arg 1 = aimed: the body-part screen; arg2 1 = ask "Attack <name>?"
// first, No focused), in combat on the player's turn or in exploration, where it starts combat
// with the attack as the crosshair click does (combatAttackThis). FGP_CMD_ATTACK_TILE is refused:
// the engine attacks only objects (see combat.tile_attack_legal).
static int gamepadAttackPerform(const fgp_command* cmd)
{
    if (cmd->type != FGP_CMD_ATTACK) {
        return 0;
    }
    Object* obj = resolve(cmd->target);
    if (obj == nullptr) {
        return 0;
    }
    gLastAttackCmd.count++;
    gLastAttackCmd.aimed = cmd->arg == 1 ? 1 : 0;
    gLastAttackCmd.confirm = (cmd->arg2 & 1) != 0 ? 1 : 0;
    gLastAttackCmd.confirmed = -1;
    gLastAttackCmd.result = 0;
    if (gLastAttackCmd.confirm) {
        char title[96];
        char name[64];
        objectName(obj, classify(obj), name, sizeof(name));
        snprintf(title, sizeof(title), "Attack %s?", name);
        const char* body[] = { "They are not hostile." };
        // A native Yes/No box (dbox.cc), run at the safe point like quickload_ask; its focus graph
        // enters on No.
        const int answer = showDialogBox(title, body, 1, 169, 116, COLOR_AMBER, nullptr, COLOR_AMBER, DialogBoxOptions::YesNoButtons);
        gLastAttackCmd.confirmed = answer == 1 ? 1 : 0;
        if (answer != 1) {
            return 1;
        }
    }
    // Outside combat the call returns only when the combat it starts is over, so the host JSON
    // shows the attempt meanwhile.
    gLastAttackCmd.result = 1;
    const bool ok = combatGamepadAttack(obj, cmd->arg == 1);
    gLastAttackCmd.result = ok ? 1 : 0;
    return ok ? 1 : 0;
}

int gamepadWorldPerform(const fgp_command* cmd)
{
    if (cmd->type == FGP_CMD_ATTACK || cmd->type == FGP_CMD_ATTACK_TILE) {
        return gamepadAttackPerform(cmd);
    }
    Object* obj = resolve(cmd->target);
    if (obj == nullptr) {
        return 0;
    }
    const bool use = cmd->type == FGP_CMD_USE_SKILL_ON || cmd->type == FGP_CMD_USE_ITEM_ON;
    const Kind kind = use ? classifyForUse(obj) : classify(obj);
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
    } else if (cmd->type == FGP_CMD_RADIAL_PICK) {
        ok = doWheelVerb(obj, kind, cmd->arg);
    } else if (use && cmd->arg == -1) {
        ok = gamepadUseOn(obj, cmd->type);
    } else {
        return 0;
    }
    gLastAct.count++;
    gLastAct.type = cmd->type;
    gLastAct.arg = cmd->type == FGP_CMD_RADIAL_PICK || use ? cmd->arg : 0;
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

// ---- use-on targeting (U01): the engine waits for a target with its use cursor ----
// The library chooses the target (stepping, browsing) and sends FGP_CMD_USE_SKILL_ON /
// FGP_CMD_USE_ITEM_ON with arg -1; gamepadUseOn runs what the engine's own left click in that
// mode runs (game_mouse.cc, _gmouse_handle_event), without the hit test, so a target whose hot
// point is not clickable (the clipped map edge) still works. The queries tell the library the
// mode, and cancel_use drops the mode the way a finished use does.

namespace {

    struct UseMode {
        GameMouseMode mode;
        const char* name;
        Skill skill;
    };

    const UseMode kUseModes[] = {
        { GAME_MOUSE_MODE_USE_CROSSHAIR, "item", SKILL_INVALID },
        { GAME_MOUSE_MODE_USE_FIRST_AID, "first_aid", SKILL_FIRST_AID },
        { GAME_MOUSE_MODE_USE_DOCTOR, "doctor", SKILL_DOCTOR },
        { GAME_MOUSE_MODE_USE_LOCKPICK, "lockpick", SKILL_LOCKPICK },
        { GAME_MOUSE_MODE_USE_STEAL, "steal", SKILL_STEAL },
        { GAME_MOUSE_MODE_USE_TRAPS, "traps", SKILL_TRAPS },
        { GAME_MOUSE_MODE_USE_SCIENCE, "science", SKILL_SCIENCE },
        { GAME_MOUSE_MODE_USE_REPAIR, "repair", SKILL_REPAIR },
    };

    const UseMode* currentUseMode()
    {
        const int mode = gameMouseGetMode();
        for (const UseMode& m : kUseModes) {
            if (m.mode == mode) {
                return &m;
            }
        }
        return nullptr;
    }

} // namespace

int gamepadUseQueryText(const char* name, char* out, int32_t cap)
{
    const bool wantMode = strcmp(name, "use.mode") == 0;
    if (!wantMode && strcmp(name, "use.label") != 0) {
        return -1;
    }
    const UseMode* m = currentUseMode();
    if (m == nullptr || !worldActive()) {
        return 0;
    }
    const char* text = nullptr;
    if (wantMode) {
        text = m->name;
    } else if (m->skill != SKILL_INVALID) {
        text = skillGetName(m->skill);
    } else {
        Object* item;
        if (interfaceGetActiveItem(&item) != -1 && item != nullptr) {
            text = objectGetName(item);
        }
    }
    if (text == nullptr) {
        return 0;
    }
    snprintf(out, cap, "%s", text);
    return 1;
}

bool gamepadUseOn(Object* obj, int type)
{
    const UseMode* m = currentUseMode();
    if (m == nullptr || !worldActive()) {
        return false;
    }
    if (m->skill == SKILL_INVALID) {
        if (type != FGP_CMD_USE_ITEM_ON) {
            return false;
        }
        // GAME_MOUSE_MODE_USE_CROSSHAIR: the active item on the object, AP as the engine's.
        Object* item;
        bool ok = false;
        if (interfaceGetActiveItem(&item) != -1) {
            if (isInCombat()) {
                const HitMode hitMode = interfaceGetCurrentHand() ? HIT_MODE_RIGHT_WEAPON_PRIMARY : HIT_MODE_LEFT_WEAPON_PRIMARY;
                const int actionPointsRequired = itemGetActionPointCost(gDude, hitMode, false);
                if (actionPointsRequired <= gDude->data.critter.combat.ap) {
                    if (_action_use_an_item_on_object(gDude, obj, item) != -1) {
                        const int actionPoints = gDude->data.critter.combat.ap;
                        gDude->data.critter.combat.ap = actionPointsRequired > actionPoints ? 0 : actionPoints - actionPointsRequired;
                        interfaceRenderActionPoints(gDude->data.critter.combat.ap, _combat_free_move);
                        ok = true;
                    }
                }
            } else {
                ok = _action_use_an_item_on_object(gDude, obj, item) != -1;
            }
        }
        gameMouseSetCursor(MOUSE_CURSOR_NONE);
        gameMouseSetMode(GAME_MOUSE_MODE_MOVE);
        return ok;
    }
    if (type != FGP_CMD_USE_SKILL_ON) {
        return false;
    }
    // The skill modes: the engine keeps its cursor when the use is refused (-1).
    if (actionUseSkill(gDude, obj, m->skill) == -1) {
        return false;
    }
    gameMouseSetCursor(MOUSE_CURSOR_NONE);
    gameMouseSetMode(GAME_MOUSE_MODE_MOVE);
    return true;
}

bool gamepadUseCancel()
{
    if (currentUseMode() == nullptr) {
        return false;
    }
    gameMouseSetCursor(MOUSE_CURSOR_NONE);
    gameMouseSetMode(GAME_MOUSE_MODE_MOVE);
    return true;
}

void gamepadWorldHostJson(std::string* s)
{
    char buf[256];
    // The last act and the live state of the thing it acted on; doors report open (walk-through).
    if (gLastAct.count > 0) {
        Object* obj = resolve(gLastAct.handle);
        const Kind kind = obj != nullptr ? classify(obj) : Kind::None;
        snprintf(buf, sizeof(buf), "  \"last_act\": {\"count\": %d, \"type\": %d, \"arg\": %d, \"result\": %d, \"kind\": \"%s\", \"tile\": %d, \"live\": %s, ",
            gLastAct.count, gLastAct.type, gLastAct.arg, gLastAct.result, kindName(static_cast<Kind>(gLastAct.kind)), gLastAct.tile, obj != nullptr ? "true" : "false");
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
    // X01: combat and the player's last attack, its target's live hit points.
    {
        Object* target = gLastAttack.handle != FGP_HANDLE_NONE ? resolve(gLastAttack.handle) : nullptr;
        const bool critter = target != nullptr && ProtoId(target).objectType() == OBJ_TYPE_CRITTER;
        const int hp = critter ? critterGetHitPoints(target) : -1;
        snprintf(buf, sizeof(buf), "  \"combat\": {\"in_combat\": %s, \"rounds\": %d, \"can_end\": %s, \"attacks\": %d, \"target_live\": %s, \"target_tile\": %d, \"target_hp_before\": %d, \"target_hp\": %d, \"target_hp_lost\": %d, \"target_hp_lost_total\": %d, \"target_dead\": %s, \"hit_location\": %d, ",
            isInCombat() ? "true" : "false", _combatNumTurns, combatGamepadCanEnd() ? "true" : "false", gLastAttack.count, target != nullptr ? "true" : "false",
            gLastAttack.tile, gLastAttack.hpBefore, hp, critter && gLastAttack.hpBefore >= 0 ? gLastAttack.hpBefore - hp : 0,
            critter && gLastAttack.hpFirst >= 0 ? gLastAttack.hpFirst - hp : 0,
            critter && critterIsDead(target) ? "true" : "false", gLastAttack.hitLocation);
        s->append(buf);
        snprintf(buf, sizeof(buf), "\"cmd\": {\"count\": %d, \"aimed\": %d, \"confirm\": %d, \"confirmed\": %d, \"result\": %d}},\n",
            gLastAttackCmd.count, gLastAttackCmd.aimed, gLastAttackCmd.confirm, gLastAttackCmd.confirmed, gLastAttackCmd.result);
        s->append(buf);
    }
    const bool active = worldActive();
    snprintf(buf, sizeof(buf), "  \"world_active\": %s,\n  \"cursor_suppressed\": %s,\n", active ? "true" : "false",
        gCursorSuppressed ? "true" : "false");
    s->append(buf);
    if (gGameMouseHexCursor != nullptr) {
        // preview: the AP text the hex cursor drew last and its tile (M02: the destination's AP
        // check compares the spent AP with it).
        snprintf(buf, sizeof(buf), "  \"hex_cursor\": {\"tile\": %d, \"hidden\": %s, \"mode\": %d, \"preview_tile\": %d, \"preview\": \"%s\", \"previews\": %d},\n",
            gGameMouseHexCursor->tile, (gGameMouseHexCursor->flags & OBJECT_HIDDEN) != 0 ? "true" : "false",
            static_cast<int>(gameMouseGetMode()), gHexPreviewTile, gHexPreviewText, gHexPreviews);
        s->append(buf);
    }
}

void gamepadAdapterNoteAttack(Object* defender, int hitLocation)
{
    if (defender == nullptr) {
        return;
    }
    gLastAttack.count++;
    const fgp_handle handle = handleFor(defender);
    const bool same = handle == gLastAttack.handle;
    gLastAttack.handle = handle;
    gLastAttack.hitLocation = hitLocation;
    gLastAttack.tile = defender->tile;
    gLastAttack.hpBefore = ProtoId(defender).objectType() == OBJ_TYPE_CRITTER ? critterGetHitPoints(defender) : -1;
    if (!same) {
        gLastAttack.hpFirst = gLastAttack.hpBefore;
    }
}

void gamepadAdapterNoteHexPreview(int tile, const char* apText)
{
    gHexPreviewTile = tile;
    snprintf(gHexPreviewText, sizeof(gHexPreviewText), "%s", apText != nullptr ? apText : "");
    gHexPreviews++;
}

} // namespace fallout

#endif
