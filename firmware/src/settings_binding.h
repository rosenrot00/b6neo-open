#ifndef SETTINGS_BINDING_H
#define SETTINGS_BINDING_H

#include "program_screen.h"
#include "settings_store.h"
#include "../ui/settings_page.h"

#include <stdbool.h>
#include <stdint.h>

/* Keep UI models independent from the on-flash record format. */
void settings_binding_load(const SettingsStoreSnapshot *saved,
                           GlobalSettings *global,
                           ProgramScreenProfiles *profiles);
bool settings_binding_global_change(const GlobalSettings *global,
                                    GlobalSettingId id,
                                    unsigned *key, int32_t *value);
bool settings_binding_profile_change(const ProfileChange *change,
                                     unsigned *key, int32_t *value);

bool settings_binding_save_profile_change(const ProfileChange *change);
/* Save accepted in-session setpoints after the controller has disarmed.
 * A zero leaves the corresponding profile value as it is. */
bool settings_binding_save_run_currents(ProgramScreen *screen,
                                        uint16_t charge_ma, uint16_t discharge_ma);

#endif
