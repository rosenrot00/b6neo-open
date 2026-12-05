#ifndef IR_MEASURE_H
#define IR_MEASURE_H

#include <stdbool.h>
#include <stdint.h>

/* State machine for a resistance pulse. The caller validates the pack's
 * pulse-current limit, measurements and independent output shutoff. This
 * module only requests current. */
typedef enum {
    IR_IDLE, IR_OPEN_SETTLE, IR_WAIT_CURRENT, IR_COLLECT,
    IR_DONE, IR_FAULT
} IrPhase;

typedef enum {
    IR_OK, IR_STOPPED, IR_UNSAFE, IR_NO_PACK,
    IR_NO_CURRENT, IR_MEASUREMENT_LOST, IR_EXCESSIVE_SAG
} IrFault;

typedef struct {
    uint32_t now_ms;       /* Timestamp of a fresh, coherent sample. */
    bool safe_to_load;     /* Independently qualified; never a menu value. */
    bool stop;
    bool pack_valid;
    uint16_t pack_mv;
    uint8_t cell_valid_mask;
    uint16_t cell_mv[6];
    bool current_valid;
    uint16_t current_ma;
} IrInput;

typedef struct {
    IrPhase phase;
    IrFault fault;
    uint16_t load_request_ma;
    bool result_valid;
    uint16_t pack_mohm;
    uint16_t pack_reference_mv; /* Optional unloaded reference for display retention. */
    uint8_t cell_valid_mask;
    uint16_t cell_mohm[6];
} IrOutput;

typedef struct {
    IrOutput output;
    uint32_t started_ms;         /* Start of the current attempt. */
    uint32_t load_started_ms;
    uint32_t last_collect_ms;
    uint32_t last_step_ms;
    bool seen_step;
    uint8_t retries;
    uint8_t baseline_samples;
    uint8_t baseline_cell_mask;
    uint16_t initial_pack_mv;
    uint32_t baseline_pack_total;
    uint32_t baseline_cell_total[6];
    uint16_t open_pack_mv;
    uint16_t open_cell_mv[6];
    uint8_t open_cell_mask;
    uint8_t collected;
    uint32_t loaded_pack_total;
    uint32_t loaded_cell_total[6];
    uint32_t current_total;
} IrMeter;

void ir_start(IrMeter *meter, uint32_t now_ms);
const IrOutput *ir_step(IrMeter *meter, const IrInput *input);

#endif
