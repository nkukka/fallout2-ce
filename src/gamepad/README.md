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
