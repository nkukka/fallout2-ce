#ifndef FALLOUT_PREFERENCES_H_
#define FALLOUT_PREFERENCES_H_

#include "db.h"

namespace fallout {

// Gamepad (S-saveload): input event code kPreferencesGamepadStepKey + 2 * control (+ 1 = up)
// steps that control of the open Preferences screen by one position.
constexpr int kPreferencesGamepadStepKey = 2200;
// ... and kPreferencesGamepadCycleKey + control cycles it (the last position wraps to the first).
constexpr int kPreferencesGamepadCycleKey = 2240;

int preferencesInit();
int doPreferences(bool animated);
int preferencesSave(File* stream);
int preferencesLoad(File* stream);
void brightnessIncrease();
void brightnessDecrease();
int preferencesGamepadValue(int index); // position of control 0..19 of the open screen, else -1
bool preferencesGamepadStep(int index, int delta);

} // namespace fallout

#endif /* FALLOUT_PREFERENCES_H_ */
