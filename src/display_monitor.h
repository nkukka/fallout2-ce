#ifndef DISPLAY_MONITOR_H
#define DISPLAY_MONITOR_H

namespace fallout {

int displayMonitorInit();
int displayMonitorReset();
void displayMonitorExit();
void displayMonitorAddMessage(const char* string);
// Gamepad harness (U01): messages printed so far and the last one.
int displayMonitorGamepadMessages(const char** last);
void displayMonitorDisable();
void displayMonitorEnable();

} // namespace fallout

#endif /* DISPLAY_MONITOR_H */
