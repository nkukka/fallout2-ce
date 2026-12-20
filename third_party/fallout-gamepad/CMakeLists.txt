# Vendors the fallout-gamepad library (MPL-2.0) via FetchContent, pinned to a commit.
# Local development: -DFETCHCONTENT_SOURCE_DIR_FALLOUT_GAMEPAD=/path/to/fallout-gamepad
# (see src/gamepad/README.md). Bump the pin in a commit on the dev branch.

set(FGP_BUILD_SDL2 ON CACHE BOOL "" FORCE)
set(FGP_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(FGP_BUILD_TOOLS OFF CACHE BOOL "" FORCE)

include(FetchContent)

FetchContent_Declare(fallout_gamepad
    GIT_REPOSITORY "https://github.com/nkukka/fallout-gamepad.git"
    GIT_TAG "2b0a39be9416ec0be9d2ec3b53b0dde3b1c9a27b"
    GIT_PROGRESS TRUE
    EXCLUDE_FROM_ALL
)

# The library's sdl2 target reuses SDL2_INCLUDE_DIRS / SDL2_LIBRARIES set by the engine.
FetchContent_MakeAvailable(fallout_gamepad)
