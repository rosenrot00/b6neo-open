#include "program_screen.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    char lines[128][160];
    unsigned used[128];
} Capture;

static void rect(void *context, uint8_t x, uint8_t y,
                 uint8_t width, uint8_t height, uint16_t color)
{
    (void)context; (void)color;
    assert((unsigned)x + width <= 160u);
    assert((unsigned)y + height <= 128u);
}

static void glyph(void *context, uint8_t x, uint8_t y,
                  char ascii, UiFont font, uint16_t color)
{
    (void)font; (void)color;
    Capture *capture = context;
    assert(x < 160u && y < 128u);
    assert(capture->used[y] + 1u < sizeof(capture->lines[y]));
    capture->lines[y][capture->used[y]++] = ascii;
    capture->lines[y][capture->used[y]] = '\0';
}

static bool contains(const ProgramScreen *demo, const char *needle)
{
    Capture capture = {0};
    UiCanvas canvas = {&capture, rect, glyph};
    program_screen_render(demo, &canvas);
    for (unsigned y = 0u; y < 128u; ++y)
        if (strstr(capture.lines[y], needle)) return true;
    return false;
}

static void assert_no_ir_status(const ProgramScreen *demo)
{
    static const char *const labels[] = {
        "IR NOT READY", "IR READY", "IR REQUESTED", "IR FAILED",
        "IR ABORTED", "IR DONE", "PRESS ENTER"
    };
    for (unsigned i = 0u; i < sizeof(labels) / sizeof(labels[0]); ++i)
        assert(!contains(demo, labels[i]));
}

static BatterySample battery(void)
{
    BatterySample sample = {
        .pack_valid = true, .pack_mv = 16000u,
        .cell_valid_mask = 0x0Fu,
        .cell_mv = {4000u, 4000u, 4000u, 4000u}
    };
    return sample;
}

static IrOutput result(void)
{
    IrOutput value = {
        .phase = IR_DONE, .result_valid = true,
        .pack_mohm = 34u, .cell_valid_mask = 0x0Fu,
        .cell_mohm = {7u, 8u, 9u, 10u}
    };
    return value;
}

static void test_auto_request(void)
{
    ProgramScreen demo;
    program_screen_init(&demo);
    demo.page = PROGRAM_SCREEN_CELLS;
    BatterySample sample = battery();
    sample.cell_valid_mask = 0u;
    program_screen_set_battery(&demo, &sample);
    program_screen_set_ir_available(&demo, true);
    program_screen_set_battery(&demo, &sample);
    assert(!program_screen_take_ir_request(&demo));
    assert(!demo.ir_connection_confirmed);
    assert_no_ir_status(&demo);

    sample = battery();
    program_screen_set_battery(&demo, &sample);
    program_screen_set_ir_available(&demo, true);
    assert(!program_screen_take_ir_request(&demo));
    program_screen_set_battery(&demo, &sample);
    assert(demo.ir_request_pending && demo.ir_auto_issued);
    assert(program_screen_take_ir_request(&demo));
    assert(!program_screen_take_ir_request(&demo));
    assert(!demo.ir_request_pending && demo.ir_auto_issued);
    assert_no_ir_status(&demo);
    for (unsigned i = 0u; i < 5u; ++i)
        program_screen_set_battery(&demo, &sample);
    assert(!program_screen_take_ir_request(&demo));
    program_screen_key(&demo, KEY_ENTER);
    program_screen_key(&demo, KEY_ENTER);
    assert(!program_screen_take_ir_request(&demo));

    /* One missing ADC frame is not a confirmed unplug/replug cycle. */
    BatterySample absent = {0};
    program_screen_set_battery(&demo, &absent);
    program_screen_set_battery(&demo, &sample);
    program_screen_set_ir_available(&demo, true);
    assert(!program_screen_take_ir_request(&demo));

    /* Two consecutive absent frames re-arm exactly one later request. */
    program_screen_set_battery(&demo, &absent);
    program_screen_set_battery(&demo, &absent);
    assert(!demo.ir_connection_confirmed && !demo.ir_auto_issued);
    program_screen_set_battery(&demo, &sample);
    program_screen_set_ir_available(&demo, true);
    assert(!program_screen_take_ir_request(&demo));
    program_screen_set_battery(&demo, &sample);
    assert(program_screen_take_ir_request(&demo));
    assert(!program_screen_take_ir_request(&demo));

    /* Repeated ENTER cannot start a second measurement of the same pack. */
    program_screen_key(&demo, KEY_ENTER);
    program_screen_key(&demo, KEY_ENTER);
    assert(!program_screen_take_ir_request(&demo));
    program_screen_set_ir_available(&demo, false);
    program_screen_key(&demo, KEY_ENTER);
    assert(!program_screen_take_ir_request(&demo));

    /* A pending connection request survives navigation away from Cells. */
    program_screen_set_battery(&demo, &absent);
    program_screen_set_battery(&demo, &absent);
    program_screen_set_battery(&demo, &sample);
    program_screen_set_ir_available(&demo, true);
    program_screen_set_battery(&demo, &sample);
    assert(demo.ir_request_pending);
    program_screen_key(&demo, KEY_PLUS);
    assert(demo.page == PROGRAM_SCREEN_ACTIVITY);
    assert(program_screen_take_ir_request(&demo));
    assert(!program_screen_take_ir_request(&demo));
}

static void test_terminal_outcomes(void)
{
    ProgramScreen demo;
    program_screen_init(&demo);
    demo.page = PROGRAM_SCREEN_CELLS;
    BatterySample sample = battery();
    BatterySample absent = {0};
    program_screen_set_battery(&demo, &sample);
    program_screen_set_ir_available(&demo, true);
    program_screen_set_battery(&demo, &sample);
    assert(program_screen_take_ir_request(&demo));

    IrOutput failed = {.phase = IR_FAULT, .fault = IR_NO_CURRENT};
    program_screen_set_ir_result(&demo, &failed);
    assert(demo.ir_outcome == RESISTANCE_RESULT_FAILED);
    assert_no_ir_status(&demo);
    program_screen_set_battery(&demo, &sample);
    assert(!program_screen_take_ir_request(&demo));

    program_screen_set_battery(&demo, &absent);
    program_screen_set_battery(&demo, &absent);
    assert(demo.ir_outcome == RESISTANCE_RESULT_NONE);
    assert_no_ir_status(&demo);
    program_screen_set_battery(&demo, &sample);
    program_screen_set_ir_available(&demo, true);
    program_screen_set_battery(&demo, &sample);
    assert(program_screen_take_ir_request(&demo));

    IrOutput aborted = {.phase = IR_FAULT, .fault = IR_STOPPED};
    program_screen_set_ir_result(&demo, &aborted);
    assert(demo.ir_outcome == RESISTANCE_RESULT_ABORTED);
    assert_no_ir_status(&demo);
    program_screen_set_battery(&demo, &sample);
    assert(!program_screen_take_ir_request(&demo));

    program_screen_set_battery(&demo, &absent);
    program_screen_set_battery(&demo, &absent);
    program_screen_set_battery(&demo, &sample);
    program_screen_set_ir_available(&demo, true);
    program_screen_set_battery(&demo, &sample);
    assert(program_screen_take_ir_request(&demo));
    IrOutput measured = result();
    program_screen_set_ir_result(&demo, &measured);
    assert(demo.ir_outcome == RESISTANCE_RESULT_DONE);
    assert_no_ir_status(&demo);
    assert(!program_screen_take_ir_request(&demo));
}

static void test_one_cell_liion_connection(void)
{
    ProgramScreen demo;
    program_screen_init(&demo);
    demo.chemistry = BATTERY_CHEM_LIION;
    demo.cells = 1u;
    demo.page = PROGRAM_SCREEN_CELLS;
    BatterySample one = {
        .pack_valid = true, .pack_mv = 3800u,
        .cell_valid_mask = 1u, .cell_mv = {3800u}
    };
    program_screen_set_battery(&demo, &one);
    program_screen_set_ir_available(&demo, true);
    assert(!program_screen_take_ir_request(&demo));
    program_screen_set_battery(&demo, &one);
    assert(program_screen_take_ir_request(&demo));
    IrOutput measured = {
        .phase = IR_DONE, .result_valid = true,
        .pack_mohm = 52u, .cell_valid_mask = 1u,
        .cell_mohm = {52u}
    };
    program_screen_set_ir_result(&demo, &measured);
    assert(demo.ir_cell_valid_mask == 1u);
    assert(contains(&demo, "52 m\x7f"));
    assert_no_ir_status(&demo);
}

static void test_ir_survives_output_voltage_recovery(void)
{
    ProgramScreen demo;
    program_screen_init(&demo);
    demo.chemistry = BATTERY_CHEM_LIION;
    demo.cells = 1u;
    BatterySample sample = {
        .pack_valid = true, .pack_mv = 3462u,
        .cell_valid_mask = 1u, .cell_mv = {3921u}
    };
    program_screen_set_battery(&demo, &sample);
    program_screen_set_program_status(&demo, PROGRAM_STATUS_STOPPED);
    IrOutput measured = {
        .phase = IR_DONE, .result_valid = true,
        .pack_mohm = 89u, .pack_reference_mv = 3943u,
        .cell_valid_mask = 1u, .cell_mohm = {89u}
    };
    program_screen_set_ir_result(&demo, &measured);
    sample.pack_mv = 3943u;
    sample.cell_mv[0] = 4037u;
    program_screen_set_battery(&demo, &sample);
    demo.page = PROGRAM_SCREEN_CELLS;
    assert(contains(&demo, "89 m\x7f"));
    sample.cell_valid_mask = 0u;
    program_screen_set_battery(&demo, &sample);
    assert(!contains(&demo, "89 m\x7f"));
}

int main(void)
{
    test_auto_request();
    test_one_cell_liion_connection();
    test_ir_survives_output_voltage_recovery();
    test_terminal_outcomes();
    ProgramScreen demo;
    program_screen_init(&demo);
    demo.page = PROGRAM_SCREEN_CELLS;
    BatterySample sample = battery();
    program_screen_set_battery(&demo, &sample);
    assert(contains(&demo, "--"));
    assert(!contains(&demo, "7 m\x7f"));

    IrOutput measured = result();
    program_screen_set_ir_result(&demo, &measured);
    assert(demo.ir_cell_valid_mask == 0x0Fu);
    assert_no_ir_status(&demo);
    assert(contains(&demo, "7 m\x7f"));
    assert(contains(&demo, "10 m\x7f"));
    sample.pack_mv = 16010u;
    program_screen_set_battery(&demo, &sample);
    assert(contains(&demo, "7 m\x7f"));

    sample.pack_mv = 16400u;
    program_screen_set_battery(&demo, &sample);
    assert(demo.ir_cell_valid_mask == 0u);
    assert(contains(&demo, "--"));

    sample = battery();
    program_screen_set_battery(&demo, &sample);
    measured.phase = IR_COLLECT;
    program_screen_set_ir_result(&demo, &measured);
    assert(!demo.ir_cell_valid_mask);
    measured = result();
    measured.cell_mohm[0] = 1000u;
    program_screen_set_ir_result(&demo, &measured);
    assert(demo.ir_cell_valid_mask == 0u);
    assert(demo.ir_outcome == RESISTANCE_RESULT_FAILED);
    assert(contains(&demo, "--"));
    measured = result();
    measured.cell_valid_mask = 0x07u;
    program_screen_set_ir_result(&demo, &measured);
    assert(demo.ir_cell_valid_mask == 0u);
    assert(demo.ir_outcome == RESISTANCE_RESULT_FAILED);
    measured = result();
    program_screen_set_ir_result(&demo, &measured);
    assert(demo.ir_cell_valid_mask == 0x0Fu);

    sample.cell_valid_mask = 0u;
    program_screen_set_battery(&demo, &sample);
    assert(!demo.ir_cell_valid_mask);
    sample = battery();
    program_screen_set_battery(&demo, &sample);
    program_screen_set_ir_result(&demo, &measured);
    assert(demo.ir_cell_valid_mask == 0x0Fu);
    demo.page = PROGRAM_SCREEN_SETUP;
    demo.focus = PROGRAM_FIELD_CELLS;
    program_screen_key(&demo, KEY_ENTER);
    program_screen_key(&demo, KEY_PLUS);
    program_screen_key(&demo, KEY_ENTER);
    assert(demo.cells == 5u && !demo.ir_cell_valid_mask);

    puts("IR display accepts completed results and invalidates stale values");
    return 0;
}
