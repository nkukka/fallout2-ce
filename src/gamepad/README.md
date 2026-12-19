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
- `GamepadScreenScope` tags: `mainmenu`, `charselect`, `elevator`, `dialogbox`, `credits`, `movie`, `endgame`.
- Debug aid: `FGP_DEBUG_DUMP_UI=/path/ui.json` writes the enumeration as JSON once the screen tag has
  been stable for 1 s (first dump at the path, later ones as `ui.1.json`, `ui.2.json`, ...).
