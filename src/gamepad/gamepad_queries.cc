/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */

// Host state, logical keys, hotkey host actions and named queries (architecture §4).

#include "gamepad_internal.h"

#if FALLOUT_GAMEPAD

#include <stdio.h>
#include <string.h>

#include <SDL.h>

#include "../character_editor.h"
#include "../color.h"
#include "../combat.h"
#include "../critter.h"
#include "../db.h"
#include "../dbox.h"
#include "../elevator.h"
#include "../debug.h"
#include "../game.h"
#include "../game_mouse.h"
#include "../game_movie.h"
#include "../input.h"
#include "../interface.h"
#include "../inventory.h"
#include "../kb.h"
#include "../map.h"
#include "../proto.h"
#include "../mouse.h"
#include "../worldmap.h"
#include "../svga.h"
#include "gamepad_ui.h"

namespace fallout {

namespace {

    // ---- conditions ----

    // GameMode flags keep their bit positions; adapter-only conditions live above bit 31.
    // Names follow the library's data/contexts.json. Not mapped yet (no engine flag; the screen
    // tasks add tags or bits): death, calledshot, perk, itempicker, townmap.
    struct ConditionName {
        const char* name;
        uint64_t bit;
    };

    constexpr uint64_t kTextInputBit = 1ull << 32;
    constexpr uint64_t kMovieBit = 1ull << 33;

    const ConditionName kConditions[] = {
        { "worldmap", GameMode::kWorldmap },
        { "dialog", GameMode::kDialog },
        { "options", GameMode::kOptions },
        { "save_game", GameMode::kSaveGame },
        { "load_game", GameMode::kLoadGame },
        { "combat", GameMode::kCombat },
        { "preferences", GameMode::kPreferences },
        { "help", GameMode::kHelp },
        { "editor", GameMode::kEditor },
        { "pipboy", GameMode::kPipboy },
        { "player_turn", GameMode::kPlayerTurn },
        { "inventory", GameMode::kInventory },
        { "automap", GameMode::kAutomap },
        { "skilldex", GameMode::kSkilldex },
        { "use_on", GameMode::kUseOn },
        { "loot", GameMode::kLoot },
        { "barter", GameMode::kBarter },
        { "hero", GameMode::kHero },
        { "dialog_review", GameMode::kDialogReview },
        { "counter", GameMode::kCounter },
        { "special", GameMode::kSpecial },
        { "text_input", kTextInputBit },
        { "movie", kMovieBit },
    };

    bool gTextInputActive = false;

    // ---- logical keys ----

    struct KeyName {
        const char* name;
        int key;
    };

    const KeyName kKeys[] = {
        { "escape", KEY_ESCAPE },
        { "enter", KEY_RETURN },
        { "return", KEY_RETURN },
        { "tab", KEY_TAB },
        { "space", KEY_SPACE },
        { "backspace", KEY_BACKSPACE },
        { "home", KEY_HOME },
        { "end", KEY_END },
        { "page_up", KEY_PAGE_UP },
        { "page_down", KEY_PAGE_DOWN },
        { "insert", KEY_INSERT },
        { "delete", KEY_DELETE },
        { "arrow_up", KEY_ARROW_UP },
        { "arrow_down", KEY_ARROW_DOWN },
        { "arrow_left", KEY_ARROW_LEFT },
        { "arrow_right", KEY_ARROW_RIGHT },
        { "minus", KEY_MINUS },
        { "plus", KEY_PLUS },
        { "equal", KEY_EQUAL },
        { "ctrl_s", KEY_CTRL_S },
        { "ctrl_l", KEY_CTRL_L },
        { "ctrl_q", KEY_CTRL_Q },
        { "f1", KEY_F1 },
        { "f2", KEY_F2 },
        { "f3", KEY_F3 },
        { "f4", KEY_F4 },
        { "f5", KEY_F5 },
        { "f6", KEY_F6 },
        { "f7", KEY_F7 },
        { "f8", KEY_F8 },
        { "f9", KEY_F9 },
        { "f10", KEY_F10 },
        { "f11", KEY_F11 },
        { "f12", KEY_F12 },
        // Character editor and perk picker (S-chareditor): see character_editor.h.
        { "editor_toggle", kGamepadEditorToggleKey },
        { "perk_select_only", kGamepadPerkSelectOnlyKey },
        { "editor_folder_prev", kGamepadEditorFolderPrevKey },
        { "editor_folder_next", kGamepadEditorFolderNextKey },
        // Skilldex buttons (skilldex.cc: 500 + 1..8 in skilldex.msg order), so harness scripts
        // can pick a skill before its screen graph exists (U01 live scripts).
        { "skilldex_sneak", 501 },
        { "skilldex_lockpick", 502 },
        { "skilldex_steal", 503 },
        { "skilldex_traps", 504 },
        { "skilldex_first_aid", 505 },
        { "skilldex_doctor", 506 },
        { "skilldex_science", 507 },
        { "skilldex_repair", 508 },
    };

    // ---- hotkey host actions (architecture §4 "Hotkey host actions need zero hooks") ----

    const KeyName kActions[] = {
        { "inventory", KEY_LOWERCASE_I },
        { "skilldex", KEY_LOWERCASE_S },
        { "character", KEY_LOWERCASE_C },
        { "pipboy", KEY_LOWERCASE_P },
        { "automap", KEY_TAB },
        { "swap_hands", KEY_LOWERCASE_B },
        { "attack_mode", KEY_LOWERCASE_N },
        { "combat", KEY_LOWERCASE_A },
        { "center", KEY_HOME },
        { "options", KEY_ESCAPE },
        { "help", KEY_F1 },
        { "save", KEY_CTRL_S },
        { "load", KEY_CTRL_L },
        { "quicksave", KEY_F6 },
        { "quickload", KEY_F7 },
        // Shortcuts wheel (Q01): Rest opens the Pip-Boy alarm clock (the engine refuses it in
        // combat); quickload_ask asks "Load quick save?" first and then takes the F7 path.
        { "rest", KEY_LOWERCASE_Z },
        { "quickload_ask", KEY_F7 },
        { "end_turn", KEY_SPACE },
        { "end_combat", KEY_RETURN },
        // Out of combat: enter combat (a). In combat: end turn (Space). "End combat when no
        // hostiles remain" (UX §2.3) needs an engine check and comes with the combat tasks.
        { "combat_button", KEY_LOWERCASE_A },
        // Host actions without a hotkey of their own (UX A#13, V01). Sneak is the skill hotkey
        // (1); reload runs interfaceGamepadReload at the safe point (key 0 = not a key).
        { "sneak", KEY_1 },
        { "reload", 0 },
        // Use-on targeting (U01): the active hand's item button (a weapon enters the attack
        // cursor, an item used on something the use cursor), and dropping the use cursor.
        { "use_active_item", 0 },
        { "cancel_use", 0 },
    };

    constexpr int kActionCount = static_cast<int>(sizeof(kActions) / sizeof(kActions[0]));

    bool gInterceptActions = false;

    // ---- generations ----

    uint32_t gMapGeneration = 1;
    int gLastMap = -2;
    int gLastElevation = -2;

    uint32_t gPaletteGeneration = 1;
    uint32_t gLastPaletteHash = 0;

    uint32_t paletteHash()
    {
        const unsigned char* palette = gSdlSurface != nullptr ? directDrawGetPalette() : nullptr;
        if (palette == nullptr) {
            return 0;
        }
        uint32_t h = 2166136261u;
        for (int i = 0; i < 256 * 3; i++) {
            h = (h ^ palette[i]) * 16777619u;
        }
        return h;
    }

    int32_t cursorMode()
    {
        switch (gameMouseGetMode()) {
        case GAME_MOUSE_MODE_ARROW:
            return FGP_CURSOR_ARROW;
        case GAME_MOUSE_MODE_MOVE:
            return FGP_CURSOR_MOVE;
        case GAME_MOUSE_MODE_CROSSHAIR:
            return FGP_CURSOR_CROSSHAIR;
        case GAME_MOUSE_MODE_USE_CROSSHAIR:
        case GAME_MOUSE_MODE_USE_FIRST_AID:
        case GAME_MOUSE_MODE_USE_DOCTOR:
        case GAME_MOUSE_MODE_USE_LOCKPICK:
        case GAME_MOUSE_MODE_USE_STEAL:
        case GAME_MOUSE_MODE_USE_TRAPS:
        case GAME_MOUSE_MODE_USE_SCIENCE:
        case GAME_MOUSE_MODE_USE_REPAIR:
            return FGP_CURSOR_USE;
        default:
            return FGP_CURSOR_OTHER;
        }
    }

    bool tagIs(const char* tag, const char* name)
    {
        return tag != nullptr && strcmp(tag, name) == 0;
    }

    void fillOutput(fgp_host_state* out)
    {
        if (gSdlRenderer == nullptr) {
            return;
        }
        int ow = 0;
        int oh = 0;
        if (SDL_GetRendererOutputSize(gSdlRenderer, &ow, &oh) != 0) {
            return;
        }
        float sx = 1.0f;
        float sy = 1.0f;
        SDL_RenderGetScale(gSdlRenderer, &sx, &sy);
        const int vw = static_cast<int>(out->screen_w * sx + 0.5f);
        const int vh = static_cast<int>(out->screen_h * sy + 0.5f);
        out->output_w = ow;
        out->output_h = oh;
        out->output_scale = sx;
        out->output_viewport.x = (ow - vw) / 2;
        out->output_viewport.y = (oh - vh) / 2;
        out->output_viewport.w = vw;
        out->output_viewport.h = vh;
    }

} // namespace

void gamepadRegisterConditions(fgp_ctx* ctx)
{
    for (const ConditionName& c : kConditions) {
        if (fgp_register_condition(ctx, c.name, c.bit) != FGP_OK) {
            debugPrint("[fgp] condition %s not registered: %s\n", c.name, fgp_last_error(ctx));
        }
    }
}

uint32_t gamepadMapGeneration()
{
    const int map = static_cast<int>(mapGetCurrentMap());
    const int elevation = static_cast<int>(gElevation);
    if (map != gLastMap || elevation != gLastElevation) {
        if (gLastMap != -2) {
            gMapGeneration++;
        }
        gLastMap = map;
        gLastElevation = elevation;
    }
    return gMapGeneration;
}

void gamepadNoteMapLoaded()
{
    // A load of the same map (loading a save made there) is a new set of objects too.
    gamepadMapGeneration();
    gMapGeneration++;
    gamepadForgetHighlights();
}

void gamepadSetTextInputActive(bool active)
{
    gTextInputActive = active;
}

void gamepadGetState(void*, fgp_host_state* out)
{
    out->screen_w = screenGetWidth();
    out->screen_h = screenGetHeight();
    fillOutput(out);

    uint64_t conditions = static_cast<uint64_t>(GameMode::getCurrentGameMode());
    if (gTextInputActive) {
        conditions |= kTextInputBit;
    }
    if (gameMovieIsPlaying()) {
        conditions |= kMovieBit;
    }
    out->conditions = conditions;

    const char* tag = gamepadCurrentScreenTag();
    out->screen_tag = tag;

    int x;
    int y;
    mouseGetPosition(&x, &y);
    out->cursor_x = x;
    out->cursor_y = y;
    // Hidden by the engine, or only not drawn because the library asked (set_engine_cursor).
    out->cursor_hidden = (cursorIsHidden() || gamepadAdapterCursorSuppressed()) ? 1 : 0;
    out->cursor_mode = cursorMode();

    out->map_generation = gamepadMapGeneration();

    const uint32_t hash = paletteHash();
    if (hash != gLastPaletteHash) {
        gLastPaletteHash = hash;
        gPaletteGeneration++;
    }
    out->palette_generation = gPaletteGeneration;

    out->overlay_suppressed = (gameMovieIsPlaying() || tagIs(tag, "movie") || tagIs(tag, "credits")
                                  || tagIs(tag, "endgame"))
        ? 1
        : 0;

    gamepadWalkFillState(out);
}

int32_t gamepadResolveKey(void*, const char* name)
{
    if (name == nullptr || name[0] == '\0') {
        return -1;
    }
    // Single printable characters map to themselves ("i", "1", "/").
    if (name[1] == '\0' && name[0] > ' ' && name[0] < 127) {
        return static_cast<unsigned char>(name[0]);
    }
    for (const KeyName& k : kKeys) {
        if (strcmp(k.name, name) == 0) {
            return k.key;
        }
    }
    int32_t screenKey;
    if (gamepadScreensResolveKey(name, &screenKey)) {
        return screenKey;
    }
    return -1;
}

// ---- S-skilldex: harness-only host action "worldmap" ----
// Opens the world map from a map, the way an exit grid does (a map transition to the world map,
// taken at the next main-loop pass). The screen tasks use it to reach the world map's location
// list without a long walk to an exit grid; no binding names it.
constexpr const char* kWorldmapActionName = "worldmap";
constexpr const char* kWorldmapAllActionName = "worldmap_all"; // the same, every place known first
constexpr int kWorldmapActionIndex = kActionCount;
constexpr int kWorldmapAllActionIndex = kActionCount + 1;

static bool gamepadWorldmapAction(int arg)
{
    if (arg != kWorldmapActionIndex && arg != kWorldmapAllActionIndex) {
        return false;
    }
    if (arg == kWorldmapAllActionIndex) {
        wmMarkAllAreasKnown();
    }
    MapTransition transition = {};
    transition.map = static_cast<Map>(MAP_TRANSITION);
    transition.tile = -1;
    mapSetTransition(&transition);
    return true;
}
// ---- end S-skilldex ----

int32_t gamepadResolveAction(void*, const char* name)
{
    if (name == nullptr) {
        return -1;
    }
    if (strcmp(name, kWorldmapActionName) == 0) {
        return kWorldmapActionIndex;
    }
    if (strcmp(name, kWorldmapAllActionName) == 0) {
        return kWorldmapAllActionIndex;
    }
    for (int i = 0; i < kActionCount; i++) {
        if (strcmp(kActions[i].name, name) == 0) {
            return i;
        }
    }
    return -1;
}

void gamepadInjectKey(void*, int32_t key, int32_t down)
{
    // The engine's input queue holds logical key presses only; a release has no equivalent.
    // enqueueInputEvent works while unfocused (SDL keyboard events are ignored then).
    if (down) {
        enqueueInputEvent(key);
    }
}

int gamepadPerform(void*, const fgp_command* cmd)
{
    if (cmd == nullptr) {
        return 0;
    }
    switch (cmd->type) {
    case FGP_CMD_HOST_ACTION:
        if (gamepadWorldmapAction(cmd->arg)) {
            return 1;
        }
        if (cmd->arg < 0 || cmd->arg >= kActionCount) {
            return 0;
        }
        if (gInterceptActions) {
            debugPrint("[fgp] intercepted host action %s\n", kActions[cmd->arg].name);
            return 1;
        }
        if (strcmp(kActions[cmd->arg].name, "quickload_ask") == 0) {
            // A native Yes/No box (dbox.cc; Escape and B answer No), run here at the safe point
            // like the engine's own hotkeys run their screens from gameHandleKey.
            const char* body[] = { "Unsaved progress is lost." };
            if (showDialogBox("Load quick save?", body, 1, 169, 116, COLOR_AMBER, nullptr, COLOR_AMBER, DialogBoxOptions::YesNoButtons) == 1) {
                enqueueInputEvent(KEY_F7);
            }
            return 1;
        }
        if (strcmp(kActions[cmd->arg].name, "reload") == 0) {
            return interfaceGamepadReload() == 0 ? 1 : 0;
        }
        if (strcmp(kActions[cmd->arg].name, "use_active_item") == 0) {
            // The interface bar's item button (interface.cc), run at the safe point.
            _intface_use_item();
            return 1;
        }
        if (strcmp(kActions[cmd->arg].name, "cancel_use") == 0) {
            return gamepadUseCancel() ? 1 : 0;
        }
        if (strcmp(kActions[cmd->arg].name, "end_combat") == 0 && isInCombat()) {
            // X01: end combat when the engine lets it, else end the turn (never nothing).
            combatGamepadEndCombatOrTurn();
            return 1;
        }
        if (strcmp(kActions[cmd->arg].name, "combat_button") == 0 && isInCombat()) {
            enqueueInputEvent(KEY_SPACE);
            return 1;
        }
        enqueueInputEvent(kActions[cmd->arg].key);
        return 1;
    case FGP_CMD_STOP_MOVE:
        // Run at the WORLDMAP safe point, a stop means "stop travelling" (WM1).
        if (gamepadWorldmapUp()) {
            return gamepadWorldmapPerform(cmd);
        }
        return gamepadWalkPerform(cmd);
    case FGP_CMD_MOVE_TO_TILE:
        return gamepadWalkPerform(cmd);
    case FGP_CMD_WORLDMAP_TRAVEL:
        return gamepadWorldmapPerform(cmd);
    case FGP_CMD_INTERACT:
    case FGP_CMD_LOOK:
    case FGP_CMD_RADIAL_PICK:
    case FGP_CMD_USE_SKILL_ON:
    case FGP_CMD_USE_ITEM_ON:
    case FGP_CMD_ATTACK:
    case FGP_CMD_ATTACK_TILE:
        if (gInterceptActions) {
            debugPrint("[fgp] intercepted command %d\n", cmd->type);
            return 1;
        }
        return gamepadWorldPerform(cmd);
    case FGP_CMD_SCROLL_MAP:
    case FGP_CMD_CENTER_ON:
        return gamepadCameraPerform(cmd);
    default:
        // World commands arrive with their tasks (B2+).
        debugPrint("[fgp] command type %d not supported yet\n", cmd->type);
        return 0;
    }
}

void gamepadInterceptActions(void*, int32_t on)
{
    gInterceptActions = on != 0;
}

int gamepadQueryText(void*, const char* name, int32_t arg, char* out, int32_t cap)
{
    (void)arg;
    if (name == nullptr || out == nullptr || cap <= 0) {
        return 0;
    }
    const int use = gamepadUseQueryText(name, out, cap);
    if (use >= 0) {
        return use;
    }
    return 0;
}

int gamepadQueryInt(void*, const char* name, int32_t arg, int32_t* out)
{
    if (name == nullptr || out == nullptr) {
        return 0;
    }
    // X01: hold Y ends combat instead of the turn when nothing would keep combat going.
    if (strcmp(name, "combat.can_end") == 0) {
        *out = combatGamepadCanEnd() ? 1 : 0;
        return 1;
    }
    // X01: never. The engine attacks only an object: _combat_attack() and
    // _combat_check_bad_shot() take a defender object, and the crosshair click
    // (_gmouse_handle_event) picks a critter or a door under the cursor and does nothing on an
    // empty hex; thrown weapons are thrown at a critter too (a miss scatters onto a tile). So no
    // "Ground" target.
    if (strcmp(name, "combat.tile_attack_legal") == 0) {
        *out = 0;
        return 1;
    }
    // X01: the active hand attacks now (a weapon or unarmed in an attack mode, not reloading and
    // not a tool or drug): RT in exploration attacks the focus instead of pressing the item button.
    if (strcmp(name, "player.attack_ready") == 0) {
        HitMode hitMode;
        bool aiming;
        *out = interfaceGetCurrentHitMode(&hitMode, &aiming) == 0 ? 1 : 0;
        return 1;
    }
    if (strcmp(name, "player.level_up") == 0) {
        // The interface bar's LEVEL indicator (interface.cc): skill points or a perk waiting.
        *out = gDude != nullptr && dudeHasState(DUDE_STATE_LEVEL_UP_AVAILABLE) ? 1 : 0;
        return 1;
    }
    // S-inventory block: inventory, item picker and quantity screens.
    if (strcmp(name, "counter.value") == 0) {
        *out = inventoryGamepadCounterValue();
        return 1;
    }
    if (strcmp(name, "elevator.current") == 0) { // S-skilldex: the floor the panel opened on
        *out = elevatorGamepadCurrentLevel();
        return 1;
    }
    if (strcmp(name, "worldmap.row_area") == 0) { // S-skilldex: the location list's item identity
        *out = wmTownListRowArea(arg);
        return 1;
    }
    if (strcmp(name, "inv.pid") == 0) {
        *out = inventoryGamepadItemPid(arg);
        return 1;
    }
    if (strcmp(name, "inv.is_armor") == 0) {
        // V01b: 1 when pid `arg` is an armour item (the inventory's X drags it onto the Armor
        // slot), else 0.
        Proto* proto = nullptr;
        ProtoId pid(arg);
        *out = arg > 0 && pid.objectType() == OBJ_TYPE_ITEM && protoGetProto(pid, &proto) != -1
                && proto != nullptr && proto->item.type == ITEM_TYPE_ARMOR
            ? 1
            : 0;
        return 1;
    }
    if (strcmp(name, "inv.cursor") == 0) {
        // V01: 0 hand (drag), 1 arrow (look / click menu), others while a menu is up.
        *out = inventoryGamepadCursor();
        return 1;
    }
    if (strncmp(name, "icon.", 5) == 0) {
        // Q01: wheel slot art by name (data/wheels icon "game:<name>"), the fetch_icon id.
        const int icon = gamepadIconByName(name + 5);
        if (icon < 0) {
            return 0;
        }
        *out = icon;
        return 1;
    }
    if (strncmp(name, "actmenu.", 8) == 0) {
        // V01: the inventory click menu (count of icons, highlighted icon rect); 0 / -1 when none.
        int x = -1;
        int y = -1;
        int w = -1;
        int h = -1;
        int count = inventoryGamepadActionMenu(&x, &y, &w, &h);
        const char* field = name + 8;
        if (strcmp(field, "count") == 0) {
            *out = count;
        } else if (strcmp(field, "x") == 0) {
            *out = count > 0 ? x : -1;
        } else if (strcmp(field, "y") == 0) {
            *out = count > 0 ? y : -1;
        } else if (strcmp(field, "w") == 0) {
            *out = count > 0 ? w : -1;
        } else if (strcmp(field, "h") == 0) {
            *out = count > 0 ? h : -1;
        } else {
            return 0;
        }
        return 1;
    }
    if (strcmp(name, "inv.in_bag") == 0) {
        *out = inventoryGamepadBagDepth() > 0 ? 1 : 0;
        return 1;
    }
    if (strcmp(name, "saves.exist") == 0) {
        // Same files the Load screen probes (loadsave.cc: 100 pages x 10 slots).
        char path[64];
        for (int slot = 1; slot <= 1000; slot++) {
            snprintf(path, sizeof(path), "SAVEGAME\\SLOT%.2d\\SAVE.DAT", slot);
            int size;
            if (dbGetFileSize(path, &size) == 0) {
                *out = 1;
                return 1;
            }
        }
        *out = 0;
        return 1;
    }
    // Character editor and perk picker (S-chareditor).
    if (strncmp(name, "editor.", 7) == 0 || strncmp(name, "perk.", 5) == 0) {
        int32_t value = 0;
        if (characterEditorQueryInt(name, arg, &value)) {
            *out = value;
            return 1;
        }
    }
    // S-barter: occupied rows of the loot and barter lists (UX 4.8, 4.9), and the other party's id.
    if (strcmp(name, "inv.subject") == 0) {
        const int subject = inventoryGamepadSubject();
        if (subject < 0) {
            return 0;
        }
        *out = subject;
        return 1;
    }
    {
        static const struct {
            const char* name;
            int which;
        } kRows[] = {
            { "inv.rows.yours", 0 },
            { "inv.rows.theirs", 1 },
            { "inv.rows.your_offer", 2 },
            { "inv.rows.their_offer", 3 },
            { "inv.rows.yours.b", 4 },
            { "inv.rows.theirs.b", 5 },
        };
        for (const auto& r : kRows) {
            if (strcmp(name, r.name) == 0) {
                const int rows = inventoryGamepadRows(r.which);
                if (rows < 0) {
                    return 0;
                }
                *out = rows;
                return 1;
            }
        }
    }
    // World map and town map (WM1).
    if (gamepadWorldmapQueryInt(name, arg, out)) {
        return 1;
    }
    // Save/Load and Preferences (S-saveload).
    return gamepadScreensQueryInt(name, arg, out) ? 1 : 0;
}

} // namespace fallout

#endif
