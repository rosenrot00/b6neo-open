#ifndef USB_DIAG_PROTOCOL_H
#define USB_DIAG_PROTOCOL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "battery_log.h"
#include "control_adc.h"

/* USB HID frames use 0F LEN CMD ... SUM. Commands 0x70–0x7B extend the
 * ChargerMaster envelope with device diagnostics and session data. */
#define USB_DIAG_FRAME_MAX 64u
#define USB_DIAG_COMMAND_IDENTITY 0x57u
#define USB_DIAG_COMMAND_SNAPSHOT 0x70u
#define USB_DIAG_COMMAND_BENCH 0x71u
#define USB_DIAG_COMMAND_DISCHARGE_TRACE 0x72u
#define USB_DIAG_COMMAND_CHARGE_TRACE 0x73u
#define USB_DIAG_COMMAND_LOG_STATUS 0x74u
#define USB_DIAG_COMMAND_LOG_POINT 0x75u
#define USB_DIAG_COMMAND_LOG_CELLS 0x76u
#define USB_DIAG_COMMAND_LOG_DETAIL 0x77u
#define USB_DIAG_COMMAND_ADC_BENCHMARK 0x78u
#define USB_DIAG_COMMAND_RESISTANCE 0x79u
#define USB_DIAG_COMMAND_PROGRAM_OPTIONS 0x7Au
#define USB_DIAG_COMMAND_BALANCE_TRACE 0x7Bu
#define USB_DIAG_COMMAND_WIZARD 0x60u
#define USB_DIAG_COMMAND_START 0x05u
#define USB_DIAG_COMMAND_STOP 0xFEu
#define USB_DIAG_COMMAND_SETTING 0x11u

typedef struct {
    uint8_t command, chemistry, cells, mode;
    uint16_t current_ma, target_mv;
    uint16_t storage_discharge_ma; /* Zero keeps the saved discharge current. */
    uint16_t cycle_discharge_target_mv; /* Zero keeps the saved cutoff. */
    uint8_t cycle_count, cycle_rest_min; /* Zero keeps the saved value. */
    bool switch_from_dc;
    uint8_t setting, enabled;
    uint16_t setting_value;
} UsbDiagControl;

typedef struct {
    uint8_t reason, direction, adc_detail, adc_repeats, ir_detail;
    bool charge_available;
    uint32_t elapsed_ms;
    uint16_t input_mv, pack_mv, cell_mv, current_ma;
    uint16_t adc_raw, adc_pack_mv, adc_cell_mv, adc_current_raw[3];
    uint8_t pd_state;
    uint16_t pd_mv, pd_ma, target_mv, target_ma;
    bool idle_zero;
    uint16_t idle_output_mv;
    uint32_t lcd_dma_bytes;
    uint8_t lcd_dma_state;
    const ControlAdcBenchmark *adc_benchmark;
    const ControlAdcBenchmark *adc_samples;
} UsbBenchSnapshot;

enum { USB_DISCHARGE_TRACE_CAPACITY = 384u, USB_BALANCE_TRACE_CAPACITY = 256u };

typedef struct {
    uint32_t time_ms;
    uint16_t input_mv, output_mv, cell_mv;
    int16_t current_ma;
    uint16_t control;
    uint8_t phase, adc_ms;
} UsbDischargeTraceSample;

typedef struct {
    uint16_t cell_mv[6], average_ma;
    uint8_t pulse_mask, selected_mask, pulse_ms, cycle_ms, adc_ms;
} UsbBalanceTraceSample;

typedef struct {
    uint16_t input_mv;
    uint16_t output_mv;
    int16_t output_ma;  /* positive = charger to battery */
    uint16_t cells_mv[6];
    uint8_t valid_cells;
    uint8_t state;
    uint8_t fault;
    bool fault_pending;
    uint32_t uptime_ms;
    uint32_t reset_flags;
    uint32_t fault_pc, exception, cfsr, hfsr;
    uint16_t moved_mah, elapsed_s, pack_ir_mohm;
    uint16_t charge_ma, discharge_ma;
    uint8_t work_state, chemistry, cells, mode;
    uint16_t safety_timer_min, capacity_limit_mah, min_input_mv;
    uint8_t key_sound, cycle_count, cycle_rest_min, max_input_power_w_div10;
    uint16_t dc_voltage_mv, dc_current_ma;
    bool dc_selected, dc_start_ready;
    UsbBenchSnapshot bench;
    const UsbDischargeTraceSample *discharge_trace;
    const UsbBalanceTraceSample *balance_trace;
    uint32_t discharge_trace_total, balance_trace_total;
    bool trace_charge;
    const BatteryLog *battery_log;
    uint16_t resistance_sequence, cell_ir_mohm[6];
    uint8_t resistance_outcome, cell_ir_valid_mask;
    bool resistance_ready, resistance_measuring;
    uint8_t internal_temp_c;
    bool internal_temp_valid;
} UsbDiagSnapshot;

typedef enum {
    USB_DIAG_OK = 0,
    USB_DIAG_BAD_ARGUMENT,
    USB_DIAG_BAD_FRAME,
    USB_DIAG_UNSUPPORTED,
    USB_DIAG_NO_SPACE,
    USB_DIAG_CONTROL_REQUEST
} UsbDiagResult;

/* A HID report ID is separate and must be stripped by the transport. Trailing
 * zero report padding is ignored. The response includes no HID report ID. */
UsbDiagResult usb_diag_handle(const uint8_t *request, size_t request_length,
                              const UsbDiagSnapshot *snapshot,
                              uint8_t *response, size_t response_capacity,
                              size_t *response_length, UsbDiagControl *control);

#endif
