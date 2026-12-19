#ifndef WIN32_H
#define WIN32_H

#include "platform_compat.h"

#ifdef _WIN32
#include <windows.h>
#endif

namespace fallout {

#ifdef _WIN32
extern bool gProgramIsActive;
extern HANDLE GNW95_mutex;
#else
extern bool gProgramIsActive;
#endif

// True if the game should keep running: the window has focus, or
// [screen] run_in_background / F2CE_RUN_IN_BACKGROUND=1 is set.
// gProgramIsActive keeps meaning "window has focus" (used for input gating).
bool gameShouldRun();

#if __APPLE__
const char* getMacOsBundleResourcesPath();
#endif

} // namespace fallout

#endif /* WIN32_H */
