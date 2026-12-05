#include "program_screen.h"

#include <assert.h>
#include <stdint.h>
#include <string.h>

typedef struct {
    char row[96];
    unsigned used;
} OverlayCapture;

static void fill(void *ctx, uint8_t x, uint8_t y,
                 uint8_t w, uint8_t h, uint16_t color)
{
    (void)ctx; (void)color;
    assert((unsigned)x + w <= 160u && (unsigned)y + h <= 128u);
}

static void glyph(void *ctx, uint8_t x, uint8_t y,
                  char ascii, UiFont font, uint16_t color)
{
    (void)x; (void)font; (void)color;
    OverlayCapture *capture = ctx;
    if (y >= 58u && y <= 62u && capture->used + 1u < sizeof(capture->row)) {
        capture->row[capture->used++] = ascii;
        capture->row[capture->used] = '\0';
    }
}

static ProfileChange event(ProgramScreen *demo, ProfileField field,
                               BatteryChemistry chemistry, int32_t value)
{
    ProfileChange changed;
    assert(program_screen_take_profile_change(demo, &changed));
    assert(changed.field == field);
    assert(changed.chemistry == chemistry);
    assert(changed.value == value);
    assert(!program_screen_take_profile_change(demo, &changed));
    return changed;
}

int main(void)
{
    ProgramScreen demo;
    program_screen_init(&demo);
    ProgramScreenProfiles defaults;
    program_screen_get_profiles(&demo, &defaults);
    assert(defaults.selected_chemistry == BATTERY_CHEM_LIPO);
    assert(defaults.chemistry[BATTERY_CHEM_LIPO].cells == 4u);
    assert(defaults.chemistry[BATTERY_CHEM_LIPO].charge_current_ma == 4600u);
    assert(defaults.chemistry[BATTERY_CHEM_NIMH].mode == PROGRAM_MODE_CHARGE);
    assert(defaults.chemistry[BATTERY_CHEM_NAION].mode == PROGRAM_MODE_BALANCE);
    assert(defaults.chemistry[BATTERY_CHEM_NAION].charge_target_mv == 3450);
    assert(defaults.chemistry[BATTERY_CHEM_NAION].storage_target_mv == 3200);
    assert(defaults.chemistry[BATTERY_CHEM_NAION].discharge_target_mv == 2700);
    assert(defaults.chemistry[BATTERY_CHEM_NAION].charge_current_ma == 100u);
    assert(defaults.chemistry[BATTERY_CHEM_NAION].discharge_current_ma == 100u);

    demo.focus = PROGRAM_FIELD_CELLS;
    program_screen_key(&demo, KEY_ENTER);
    ProfileChange changed;
    assert(!program_screen_take_profile_change(&demo, &changed));
    program_screen_key(&demo, KEY_PLUS);
    assert(demo.draft == 5 && demo.cells == 4u);
    assert(!program_screen_take_profile_change(&demo, &changed));
    program_screen_key(&demo, KEY_ENTER);
    (void)event(&demo, PROFILE_CELLS, BATTERY_CHEM_LIPO, 5);

    demo.focus = PROGRAM_FIELD_TARGET;
    program_screen_key(&demo, KEY_ENTER);
    program_screen_key(&demo, KEY_PLUS);
    program_screen_key(&demo, KEY_ENTER);
    (void)event(&demo, PROFILE_CHARGE_TARGET, BATTERY_CHEM_LIPO, 4210);

    demo.focus = PROGRAM_FIELD_CURRENT;
    program_screen_key(&demo, KEY_ENTER);
    program_screen_key(&demo, KEY_PLUS);  /* 4.6 -> 5.0 A */
    program_screen_key(&demo, KEY_ENTER); /* Switch to decimal digit. */
    program_screen_key(&demo, KEY_PLUS);  /* 5.0 -> 5.1 A */
    program_screen_key(&demo, KEY_ENTER);
    (void)event(&demo, PROFILE_CHARGE_CURRENT, BATTERY_CHEM_LIPO, 5100);

    demo.focus = PROGRAM_FIELD_MODE;
    program_screen_key(&demo, KEY_ENTER);
    program_screen_key(&demo, KEY_MINUS);
    program_screen_key(&demo, KEY_MINUS);
    program_screen_key(&demo, KEY_ENTER);
    (void)event(&demo, PROFILE_MODE, BATTERY_CHEM_LIPO,
                PROGRAM_MODE_STORAGE);
    assert(demo.target_mv == 3850 && demo.current_ma == 5100u);
    demo.focus = PROGRAM_FIELD_TARGET;
    program_screen_key(&demo, KEY_ENTER);
    program_screen_key(&demo, KEY_PLUS);
    program_screen_key(&demo, KEY_ENTER);
    (void)event(&demo, PROFILE_STORAGE_TARGET, BATTERY_CHEM_LIPO, 3860);

    demo.focus = PROGRAM_FIELD_CHEMISTRY;
    program_screen_key(&demo, KEY_ENTER);
    for (unsigned i = 0u; i < 4u; ++i) program_screen_key(&demo, KEY_MINUS);
    assert(demo.chemistry == BATTERY_CHEM_LIPO);
    program_screen_key(&demo, KEY_ENTER);
    (void)event(&demo, PROFILE_SELECTED_CHEMISTRY,
                BATTERY_CHEM_NIMH, BATTERY_CHEM_NIMH);
    assert(demo.cells == 4u && demo.mode == PROGRAM_MODE_CHARGE);
    assert(demo.target_mv == -6);

    demo.focus = PROGRAM_FIELD_CELLS;
    program_screen_key(&demo, KEY_ENTER);
    for (unsigned i = 0u; i < 11u; ++i) program_screen_key(&demo, KEY_PLUS);
    program_screen_key(&demo, KEY_ENTER);
    (void)event(&demo, PROFILE_CELLS, BATTERY_CHEM_NIMH, 15);

    demo.focus = PROGRAM_FIELD_CHEMISTRY;
    program_screen_key(&demo, KEY_ENTER);
    for (unsigned i = 0u; i < 4u; ++i) program_screen_key(&demo, KEY_PLUS);
    program_screen_key(&demo, KEY_ENTER);
    (void)event(&demo, PROFILE_SELECTED_CHEMISTRY,
                BATTERY_CHEM_LIPO, BATTERY_CHEM_LIPO);
    assert(demo.cells == 5u && demo.mode == PROGRAM_MODE_STORAGE);
    assert(demo.target_mv == 3860 && demo.current_ma == 5100u);

    ProgramScreenProfiles saved;
    program_screen_get_profiles(&demo, &saved);
    assert(saved.chemistry[BATTERY_CHEM_NIMH].cells == 15u);
    assert(saved.chemistry[BATTERY_CHEM_LIPO].storage_target_mv == 3860);
    ProgramScreen restored;
    program_screen_init(&restored);
    assert(program_screen_apply_profiles(&restored, &saved));
    assert(restored.chemistry == BATTERY_CHEM_LIPO && restored.cells == 5u);
    assert(restored.mode == PROGRAM_MODE_STORAGE && restored.target_mv == 3860);
    assert(restored.current_ma == 5100u);
    assert(!program_screen_take_profile_change(&restored, &changed));

    ProgramScreenProfiles invalid = saved;
    invalid.chemistry[BATTERY_CHEM_NIMH].cells = 16u;
    assert(!program_screen_apply_profiles(&restored, &invalid));
    assert(restored.cells == 5u && restored.target_mv == 3860);
    invalid = saved;
    invalid.chemistry[BATTERY_CHEM_LIPO].storage_target_mv = 3999;
    assert(!program_screen_apply_profiles(&restored, &invalid));
    assert(restored.target_mv == 3860);
    invalid = saved;
    invalid.chemistry[BATTERY_CHEM_PB].mode = PROGRAM_MODE_BALANCE;
    assert(!program_screen_apply_profiles(&restored, &invalid));
    restored.running = true;
    assert(!program_screen_apply_profiles(&restored, &saved));
    restored.running = false;

    restored.focus = PROGRAM_FIELD_MODE;
    program_screen_key(&restored, KEY_ENTER);
    program_screen_key(&restored, KEY_MINUS); /* Storage -> Discharge. */
    program_screen_key(&restored, KEY_ENTER);
    (void)event(&restored, PROFILE_MODE, BATTERY_CHEM_LIPO,
                PROGRAM_MODE_DISCHARGE);
    assert(restored.target_mv == 3300 && restored.current_ma == 2000u);
    restored.focus = PROGRAM_FIELD_TARGET;
    program_screen_key(&restored, KEY_ENTER);
    program_screen_key(&restored, KEY_PLUS);
    program_screen_key(&restored, KEY_ENTER);
    (void)event(&restored, PROFILE_DISCHARGE_TARGET,
                BATTERY_CHEM_LIPO, 3400);
    restored.focus = PROGRAM_FIELD_CURRENT;
    program_screen_key(&restored, KEY_ENTER);
    program_screen_key(&restored, KEY_MINUS); /* 2.0 -> 1.0 A */
    program_screen_key(&restored, KEY_ENTER);
    program_screen_key(&restored, KEY_PLUS); /* 1.0 -> 1.1 A */
    program_screen_key(&restored, KEY_ENTER);
    (void)event(&restored, PROFILE_DISCHARGE_CURRENT,
                BATTERY_CHEM_LIPO, 1100);
    assert(restored.target_mv == 3400 && restored.current_ma == 1100u);

    restored.focus = PROGRAM_FIELD_CHEMISTRY;
    program_screen_key(&restored, KEY_ENTER);
    for (unsigned i = 0u; i < 4u; ++i)
        program_screen_key(&restored, KEY_MINUS);
    program_screen_key(&restored, KEY_ENTER);
    (void)event(&restored, PROFILE_SELECTED_CHEMISTRY,
                BATTERY_CHEM_NIMH, BATTERY_CHEM_NIMH);
    assert(restored.cells == 15u && restored.mode == PROGRAM_MODE_CHARGE);
    restored.focus = PROGRAM_FIELD_CHEMISTRY;
    program_screen_key(&restored, KEY_ENTER);
    for (unsigned i = 0u; i < 4u; ++i)
        program_screen_key(&restored, KEY_PLUS);
    program_screen_key(&restored, KEY_ENTER);
    (void)event(&restored, PROFILE_SELECTED_CHEMISTRY,
                BATTERY_CHEM_LIPO, BATTERY_CHEM_LIPO);
    assert(restored.mode == PROGRAM_MODE_DISCHARGE && restored.cells == 5u);
    assert(restored.target_mv == 3400 && restored.current_ma == 1100u);

    restored.focus = PROGRAM_FIELD_CURRENT;
    program_screen_key(&restored, KEY_ENTER);
    assert(!program_screen_apply_profiles(&restored, &saved));
    restored.editing = false;

    program_screen_set_storage_error(&restored, true);
    OverlayCapture overlay = {{0}, 0u};
    UiCanvas canvas = {&overlay, fill, glyph};
    program_screen_render(&restored, &canvas);
    assert(strstr(overlay.row, "SAVE FAILED"));
    program_screen_key(&restored, KEY_PLUS);
    assert(!restored.storage_error);
    return 0;
}
