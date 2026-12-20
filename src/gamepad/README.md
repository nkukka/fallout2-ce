# Gamepad adapter

Engine-side glue for the [fallout-gamepad](https://github.com/nkukka/fallout-gamepad) library.
New files here are MPL-2.0; edits inside existing engine files stay under the engine's license.

- `FALLOUT_GAMEPAD=ON` (default) fetches the library (`third_party/fallout-gamepad/CMakeLists.txt`,
  pinned to a commit) and links `fallout_gamepad::sdl2`. `OFF` compiles the entry points in
  `gamepad_adapter.h` as empty inline functions and does not fetch or link anything.
- Bump the library pin by editing `GIT_TAG` in `third_party/fallout-gamepad/CMakeLists.txt`.

## Local development against a library checkout

```sh
WS=~/workspace/FO-1-2-controller
cmake -B build -DCMAKE_BUILD_TYPE=Release \
  -DFETCHCONTENT_SOURCE_DIR_FALLOUT_GAMEPAD=$WS/fallout-gamepad
cmake --build build -j$(nproc)
```

## UI enumeration and screen tags (E03)

- `windowManagerVisit()` (window_manager.cc) walks the window list top-down; `gamepad_ui.cc` builds
  the library's `enum_windows`/`enum_elements` callbacks on it (absolute logical rects, `FGP_EL_*`
  flags, hovered button, tags `mainmenu` and `ifacebar`).
- `GamepadScreenScope` tags: `mainmenu`, `charselect`, `elevator`, `dialogbox`, `credits`, `movie`, `endgame`, `calledshot`, `death`, `editor` (creation mode), `editorplay`, `editorage`, `editorsex`, `editoropts`, `perk`.
- Window tags of the dialogue (S-dialog): the control window `gameDialogWindow` is `dialog`, except
  while it holds a party member's Combat Control panel (`partycontrol`) or Custom panel
  (`partycustom`): `gameDialogGamepadPanel()` reads `dialogMode`. Script-made windows are `script`.
  Host JSON block `dialog`: `open`, `panel`, `party_member`, and the speech's paging
  `reply_too_big`, `reply_page`, `reply_pages` (mirrored from `_gdProcess`'s locals).
- Debug aid: `FGP_DEBUG_DUMP_UI=/path/ui.json` writes the enumeration as JSON once the screen tag has
  been stable for 1 s (first dump at the path, later ones as `ui.1.json`, `ui.2.json`, ...).

## Adapter core and hooks (E02)

| Hook | Engine file / function | Adapter entry |
|---|---|---|
| 3 | `input.cc` `inputInit()` / `inputExit()` | `gamepadAdapterInit` / `Exit` |
| 4, 5 | `input.cc` `_GNW95_process_message()`, top of the event loop | `gamepadAdapterHandleEvent` (pad events are consumed; mouse, key, touch and focus events are reported to the library and still reach the engine) |
| 6 | `input.cc` after `touch_process_gesture()` | `gamepadAdapterTick` |
| 7 | `input.cc` `beginTextInput()` / `endTextInput()` | `gamepadAdapterTextInput` |
| 8 | `dbox.cc` `runTextInput()` | `gamepadAdapterTextField` |
| 9 | `mouse.cc` `_mouse_info()` before `_mouse_simulate_input` | `gamepadAdapterFilterMouse` |
| 10 | `mouse.cc` `mouseSampleCursorDrawPosition()` | `gamepadAdapterPointerPosition` |
| 11 | `svga.cc` `renderFrame()` before `SDL_RenderPresent` | `gamepadAdapterRenderOverlay` (overlay + PNG captures) |
| 12-14 | `main.cc` game loop, `combat.cc` `_combat_input()`, `worldmap.cc` `wmWorldMapFunc()` | `gamepadAdapterSafePoint(kGamepadPhase*)` |

Files: `gamepad_adapter.cc` (lifecycle, hooks), `gamepad_queries.cc` (host state, keys, hotkey
actions, named queries), `gamepad_harness.cc` (log, files, capture, host JSON, exit),
`gamepad_world.cc` (world candidates, C01).

## World candidates (C01)

`gamepad_world.cc` implements `enum_objects`, `query_object`, `query_target`,
`set_object_highlight`, `set_engine_cursor`, and `query_tile.occupant` (`gamepadTileOccupant`;
the rest of `query_tile` and `screen_to_tile` are W01's, in `gamepad_walk.cc`).

- Handles: adapter table entries for one object within one map generation (object address, id,
  pid, elevation; the address is only compared). Object ids repeat on some maps, so the id alone
  is not enough. `resolve()` looks the address up in the elevation's object list; a handle from an
  older generation, or an object picked up or destroyed, resolves to nothing (`query_object` → 0).
- `map_generation` bumps on map/elevation change and on every map load, a loaded save included
  (hook 18: `map.cc` `mapLoad()` → `gamepadAdapterMapChanged`). Highlights are forgotten then.
- Hot point: the first sample, spiralling out from the lower middle of the object's rect, that is
  opaque and that the same hit test as `gameMouseGetObjectUnderCursor` gives back to this object.
  Exit grids use their tile centre and are named "<grid name>: <destination map>".
- Highlights use the engine's outline field (FOCUS: hostile / friendly / item colours, FAINT: the
  paletted variants); the old outline is restored when cleared.
- `query_tile.x/y` is the tile centre: `tileToScreenXY` + (16, 8) (+ iso window origin).
- Engine cursor (hook 19): `set_engine_cursor(0, …)` sets a suppression flag that
  `mouseGetCursorDrawBounds()` (no cursor drawn) and `gameMouseRefresh()` (hex cursor objects kept
  hidden) read. `mouseHideCursor` is not used: it makes `_mouse_info` return early, and pad clicks
  would stop working. Host JSON: `world_active`, `cursor_suppressed`, `hex_cursor{tile,hidden,mode,preview_tile,preview,previews}`.

Environment:

- `FGP_SCRIPT`, `FGP_DUMP_DIR`: harness script and output dir (set by `fo-dev-run -x/-o`). With a
  script the adapter sets `FGP_IF_HARNESS_EXIT | FGP_IF_DISABLE_REAL_DEVICES`; the game exits with
  the script's code (normal `exit()`, `_exit` after 5 s if that hangs; a pending PNG gets up to 2 s).
- `FGP_PRESET`: read by the library. `FGP_DEBUG_OVERLAY`: a `FGP_DBG_*` mask or names
  `focus_graph,candidates,path,state_text,all`.
- `FGP_PROFILE`: overrides the profile; default `fo1in2` when `mods/fo1_base/` exists, else `fo2`.
- `FGP_USER_DIR`: user files (`fallout-gamepad.json`, tuning); default the game dir.

Conditions: every GameMode flag under the names in the library's `data/contexts.json`
(`worldmap`, `dialog`, `options`, `save_game`, `load_game`, `combat`, `preferences`, `help`,
`editor`, `pipboy`, `player_turn`, `inventory`, `automap`, `skilldex`, `use_on`, `loot`, `barter`,
`hero`, `dialog_review`, `counter`, `special`) plus `text_input` and `movie`. Not mapped yet:
`death`, `calledshot`, `perk`, `itempicker`, `townmap`.

Host actions (`resolve_action`) are the hotkeys: `inventory skilldex character pipboy automap
swap_hands attack_mode combat center options help save load quicksave quickload end_turn
end_combat combat_button`. Logical key names: single printable characters, `escape enter tab
space backspace home end page_up page_down insert delete arrow_* minus plus equal ctrl_s ctrl_l
ctrl_q f1..f12`. Named queries: `saves.exist`.

Unfocused input: `inject_key` uses `enqueueInputEvent` and the pointer goes through hook 9; both
were verified with X focus held away from the game window inside Xephyr (host JSON
`"focused": false`).

## Walk primitives (W01)

`gamepad_walk.cc`: `FGP_CMD_MOVE_TO_TILE` / `FGP_CMD_STOP_MOVE` (in `gamepadPerform`), `query_tile`
(centre = `tileToScreenXY` + (16, 8), `walkable` = no `_obj_blocking_at`, `in_scroll_bounds` = EDG
zone when loaded, else the legacy border and scroll blockers), `screen_to_tile`, `query_path`
(`_make_path` with requireEmptyDest, as the hex cursor; `ap_cost` as the cursor's number) and the
player fields of `get_state`. Engine accessors in `animation.cc`: `dudeMoveToTile(tile, run)` (the
move-click path without the mouse), `animationStopAtNextTile(obj)`, `animationGetMoveProgress()`.
Host JSON `walk` adds move progress, the settings that change moves, counters and path query
timings. Findings: library `docs/plan/spikes/W01.md`.

## Camera commands (K01)

`gamepad_camera.cc`: `FGP_CMD_SCROLL_MAP` (arg/arg2 = x/y steps of `mapScroll`'s size, 32 px and
24 px; at most 64) moves the view centre one step at a time with `tileSetCenter(tile, 0)`, the
same limits as `mapScroll` (scroll limiting around the dude, EDG zone bounds, scroll blockers, the
legacy border). A diagonal step blocked on one axis slides along the other. Unlike `mapScroll` it
has no 33 ms rate limit and redraws the iso window once per command. Returns 1 when any step
moved. `FGP_CMD_CENTER_ON` (arg = tile, -1 = the player) is `tileSetCenter(tile,
TILE_SET_CENTER_REFRESH_WINDOW)` (EDG clamps instead of refusing, as on map load). Host JSON
`camera`: centre tile, scroll/centre counters, the last request and how many steps it took.

## Combat destination hex (M02)

No new command: the library's destination places the pointer on the hex and calls
`set_engine_cursor(1, FGP_CURSOR_MOVE)`, and A sends `FGP_CMD_MOVE_TO_TILE` at the
`COMBAT_TURN` safe point (`dudeMoveToTile` applies the combat AP rules). For the harness,
`game_mouse.cc` reports the AP text the hex cursor draws (`gamepadAdapterNoteHexPreview`: the
tile and "3" / "X" / ""), shown in the host JSON as `hex_cursor.preview` and `preview_tile`, so a
script can compare the AP a walk spends with the engine's own preview.

## Action wheel and shortcuts (Q01)

`gamepad_world.cc`: `query_object_actions` lists the verbs of the engine's long-click action menu
(`game_mouse.cc`, `_gmouse_handle_event`) for the object, as `fgp_radial_item`s with the library's
`FGP_RADIAL_*` verb in `slot`: the default action (tap A's, `command` 100, label = the hint verb),
Use item on (`INVENTORY`), Use skill on (`USE_SKILL`), Look, Push, Rotate (the player only), and a
second engine "Use" on a talker (party trade with `party_trade_from_menu`, or loot) as
`FGP_RADIAL_EXTRA`. `command` is the `GAME_MOUSE_ACTION_MENU_ITEM_*` value; `FGP_CMD_RADIAL_PICK`
runs the engine's own handling of that entry on the target (Use item on opens
`inventoryOpenUseItemOn`, Use skill on opens `skilldexOpen` and then `actionUseSkill`). `icon` is
the entry's menu art (`InterfaceFrameId`, normal frame); `fetch_icon` returns it as RGBA in the
screen's current palette (index 0 transparent). `query_int("icon.<name>")` answers the
library's data icons (`data/wheels/*.json` `game:<name>`) with an `InterfaceFrameId` that
`fetch_icon` also serves (`kNamedIcons` in `gamepad_world.cc`: menu icons for the verbs, `msef003`
for approach, the INV/CHA/PIP/MAP buttons, the Skill icon for skilldex, `alarmout` for rest).
Host JSON `perk_owed` is `characterEditorGetPerkOwed()`. `query_handle("player")` is the dude's handle (the
wheel with no focus). Host JSON `last_act.arg` is the picked verb.

Host actions added for the shortcuts wheel: `rest` (Z, the Pip-Boy alarm clock) and
`quickload_ask` (a native Yes/No box "Load quick save?", then F7). Named query `player.level_up`
(`DUDE_STATE_LEVEL_UP_AVAILABLE`, the interface bar's LEVEL light) drives Character's badge.

## Use-on targeting (U01)

When the engine waits for a use target (`gameMouseGetMode()` is `USE_CROSSHAIR` or a
`USE_<skill>` mode) the library's `targeting.use` context chooses the target and sends
`FGP_CMD_USE_SKILL_ON` / `FGP_CMD_USE_ITEM_ON` with `arg = -1`. `gamepadUseOn` runs the branch of
`_gmouse_handle_event` for that mode on the object (`actionUseSkill`, or
`_action_use_an_item_on_object` with the combat AP charge), then drops the cursor as the engine
does; a refused skill keeps the mode, as a click does. No hit test, so a target whose hot point
lies in the clipped map-edge area still works (a click there hits nothing). `last_act` in the host
JSON records it (type 6 / 7, arg -1).

- `query_text "use.mode"`: `item` (`USE_CROSSHAIR`), `first_aid`, `doctor`, `lockpick`, `steal`,
  `traps`, `science`, `repair`; `"use.label"`: the skill's name (`skillGetName`) or the active
  item's. Both 0 outside a use mode.
- Host actions `use_active_item` (`_intface_use_item`, the item button: RT) and `cancel_use` (the
  cursor back to `GAME_MOUSE_MODE_MOVE`, as after a use).
- `FGP_Q_SCRIPTED`: scenery that is not usable but has a script (`sid != -1`) is reported as
  `FGP_OBJ_SCENERY_USABLE` with `FGP_OF_SCRIPTED` and no default action (`Kind::ScriptedScenery`),
  only for that filter and `query_object`; `classify()` and everything else are unchanged.
- Harness keys `skilldex_sneak` ... `skilldex_repair` (the Skilldex button codes 501-508) and host
  JSON `game_time` and `messages` {count, last} (`displayMonitorGamepadMessages`, a counter in
  `display_monitor.cc`).

## World map and town map (WM1)

`gamepad_worldmap.cc` over the hook-17 accessor block at the end of `worldmap.cc`
(`wmGamepadView`, `wmGamepadPlaces`, `wmGamepadTravel`, `wmGamepadStopTravel`,
`wmGamepadListIndex`): `query_worldmap` (active = the world map's own loop,
not the town map; view rect, origin, world size, party, travelling), `enum_map_points` (known
areas; x, y = where the place's list button sends the party; `FGP_MP_CURRENT` = the party is on
it). `FGP_CMD_WORLDMAP_TRAVEL` is a map click: travel there (clamped to the world), or, within 5 px
of the party, a pad "enter" that `wmWorldMapFunc` takes like the mouse-up on the party (town map
when visited, else the first map). `FGP_CMD_STOP_MOVE` while the world map is up stops travelling
where the party is. Queries `worldmap.list_index` (position of an area in the location list) and
`townmap.area` (the town whose map is up). The town map is tagged `townmap` (`GamepadScreenScope`
in `wmTownMapFunc`). The harness reaches the world map with S-skilldex's host action `worldmap`.
Host JSON `worldmap`: active, town map, travelling, party, area and the command counters.

## Combat targeting (X01)

`combat.cc` entry points: `combatGamepadAttack(target, forceAim)` (the engine's
`_combat_attack_this`; `forceAim` opens the body-part screen, or shows "You cannot aim this
attack." when the mode cannot aim), `combatGamepadCanEnd()` (the active-combatant check of
`combatAttemptEnd`, no message, no join scripts) and `combatGamepadEndCombatOrTurn()`
(`combatAttemptEnd`; when the engine refuses, a Space ends the turn instead, so hold Y never does
nothing). Hook `gamepadAdapterNoteAttack(defender, hitLocation)` in `_combat_attack` for the
player's attacks.

- `FGP_CMD_ATTACK` (arg 1 aimed; arg2 1: a Yes/No box "Attack <name>?" first, entry No), in
  combat or in exploration: there `combatAttackThis` starts combat (`_combat` with the player as
  attacker) and the player's first turn makes the attack; aimed sets `gGamepadOpeningAim`, so that
  opening attack opens the body-part screen. The perform returns when that combat is over.
  `FGP_CMD_ATTACK_TILE` is refused (0).
- `query_int "combat.can_end"`, `"combat.tile_attack_legal"` (always 0: `_combat_attack` and
  `_combat_check_bad_shot` need a defender object, the crosshair click picks only a critter or a
  door, a thrown grenade goes at a critter), `"player.attack_ready"` (`interfaceGetCurrentHitMode`
  succeeds: the active hand is in an attack mode, not reload, not a tool or drug);
  `query_handle "combat.last_target"`.
- Critters in combat carry `FGP_OF_IN_LOS` when the shot is not blocked
  (`_combat_is_shot_blocked`). `query_target`: hit chance -1 when `_combat_to_hit` refuses;
  in range unless `_combat_check_bad_shot` says out of range.
- Host action `end_combat` in combat → `combatGamepadEndCombatOrTurn`.
- Host JSON `combat`: in_combat, rounds (`_combatNumTurns`, 0 after a load), can_end, attacks,
  target_live, target_tile, target_hp_before, target_hp, target_hp_lost, target_hp_lost_total,
  target_dead, hit_location, cmd {count, aimed, confirm, confirmed, result}.
