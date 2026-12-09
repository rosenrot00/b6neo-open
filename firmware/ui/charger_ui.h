#ifndef UI_H
#define UI_H

/* Portable UI model. This module never touches charger outputs or flash. */
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    BATTERY_CHEM_LIPO, BATTERY_CHEM_LIION, BATTERY_CHEM_LIFE, BATTERY_CHEM_LIHV,
    BATTERY_CHEM_NIMH, BATTERY_CHEM_NICD, BATTERY_CHEM_PB, BATTERY_CHEM_NAION,
    BATTERY_CHEM_COUNT
} BatteryChemistry;

typedef enum {
    PROGRAM_MODE_BALANCE, PROGRAM_MODE_CHARGE, PROGRAM_MODE_STORAGE, PROGRAM_MODE_DISCHARGE,
    PROGRAM_MODE_REPEAK, PROGRAM_MODE_CYCLE_CD, PROGRAM_MODE_CYCLE_DC,
    PROGRAM_MODE_PB_NORMAL, PROGRAM_MODE_PB_AGM, PROGRAM_MODE_PB_COLD,
    PROGRAM_MODE_BALANCE_ONLY
} ProgramMode;

typedef enum {
    PROGRAM_FIELD_CHEMISTRY, PROGRAM_FIELD_CELLS, PROGRAM_FIELD_MODE,
    PROGRAM_FIELD_TARGET, PROGRAM_FIELD_CURRENT, PROGRAM_FIELD_ACTION, PROGRAM_FIELD_COUNT
} ProgramField;

typedef enum { KEY_PLUS, KEY_MINUS, KEY_ENTER } Key;
typedef enum { INTENT_NONE, INTENT_START, INTENT_STOP, INTENT_SET_CURRENT } IntentKind;
typedef enum { INPUT_NONE, INPUT_DC, INPUT_USB_PD } UiInputSource;
typedef enum {
    PHASE_IDLE, PHASE_CHARGE_CC, PHASE_CHARGE_CV,
    PHASE_BALANCE, PHASE_STORAGE, PHASE_DISCHARGE,
    PHASE_CYCLE, PHASE_COMPLETE, PHASE_FAULT
} ProgramPhase;

typedef struct {
    BatteryChemistry chemistry;
    uint8_t cells;
    ProgramMode mode;
    /* mV per cell, except NiMH/NiCd charging: negative delta-V in mV. */
    int16_t target;
    uint16_t current_ma;
} UiSettings;

typedef struct {
    bool running;
    bool pack_present;
    bool balance_present;
    bool start_ready;       /* Independent charger controller's preflight result. */
    bool current_adjustable;/* Controller permits changing current in this phase. */
    bool fault;
    uint8_t detected_cells; /* Zero means unknown. */
    UiInputSource input_source;
    ProgramPhase phase;
    /* Set only when an independent controller has a defensible completion
     * estimate. The UI never infers state of charge from voltage or mAh. */
    bool completion_percent_valid;
    uint8_t completion_percent;
    uint16_t input_mv, input_ma, input_limit_ma;
    uint16_t input_limit_w, pack_mv, output_ma;
    uint16_t current_limit_ma; /* Zero means use the UI range; controller still validates. */
    uint8_t cell_voltage_valid_mask, cell_ir_valid_mask;
    uint16_t cell_mv[6], cell_ir_mohm[6];
    uint32_t elapsed_s, capacity_mah;
} UiTelemetry;

typedef struct {
    IntentKind kind;
    UiSettings settings; /* Snapshot for START; ignored for STOP. */
    uint16_t requested_current_ma;
    uint32_t request_id; /* Nonzero for SET_CURRENT; echo in the result. */
} UiIntent;

typedef enum { NOTICE_NONE, NOTICE_NOT_READY, NOTICE_CELL_MISMATCH,
               NOTICE_BALANCE_REQUIRED, NOTICE_CURRENT_PENDING,
               NOTICE_CURRENT_REJECTED } UiNotice;

typedef struct {
    UiSettings settings;
    UiTelemetry telemetry;
    /* Profiles are UI preferences, not charging safety limits. */
    int16_t target_profile[BATTERY_CHEM_COUNT][3];
    uint16_t charge_current_profile[BATTERY_CHEM_COUNT];
    uint16_t discharge_current_profile[BATTERY_CHEM_COUNT];
    ProgramField focus;
    bool editing, confirming, pending_current;
    int32_t draft;
    uint8_t confirm_choice;
    uint16_t pending_current_ma;
    uint32_t current_request_sequence, pending_current_request_id;
    bool cells_focused; /* Virtual focus after ACTION for cells 5 and 6. */
    uint8_t activity_frame; /* 0..15, incremented by ui_tick. */
    UiNotice notice;
} UiState;

typedef struct {
    char text[26];
    bool focused, disabled, factory_default, stop_action;
} UiCard;

typedef struct {
    UiCard cards[PROGRAM_FIELD_COUNT];
    char description[48];
    bool submenu_open, numeric_editor;
    char submenu_title[32], option[BATTERY_CHEM_COUNT][25], previous[25], selected[25], next[25];
    uint8_t option_count, selected_option;
    bool has_previous, has_next;
    bool previous_is_factory_default, selected_is_factory_default, next_is_factory_default;
    char range_min[25], range_max[25], step[25];
    char input_source[12], input_voltage[16], input_detail[32];
    char output_phase[16], pack_voltage[16], output_current[16], output_detail[32];
    char cell_voltage[6][16], cell_ir[6][14];
    uint8_t displayed_cells;
    uint8_t cell_page; /* 0: cells 1-4; 1: cells 5-6. */
    bool cells_focused, has_more_cells;
    char cell_page_label[20];
    bool progress_valid, activity_active;
    uint8_t progress_percent, activity_frame;
    char progress_text[8];
    char status[48], totals[48];
} UiView;

void ui_init(UiState *ui);
void ui_set_telemetry(UiState *ui, const UiTelemetry *telemetry);
/* Call once per display refresh (for example every 250 ms) for animation. */
void ui_tick(UiState *ui);
UiIntent ui_key(UiState *ui, Key key);
void ui_current_result(UiState *ui, uint32_t request_id,
                          bool accepted, uint16_t applied_ma);
void ui_build_view(const UiState *ui, UiView *view);

#endif
