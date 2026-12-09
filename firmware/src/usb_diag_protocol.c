#include "usb_diag_protocol.h"
#include "../firmware_version.h"
#include "../ui/charger_ui.h"

static void put16(uint8_t *out, uint16_t value)
{
    out[0] = (uint8_t)value;
    out[1] = (uint8_t)(value >> 8);
}

static void put32(uint8_t *out, uint32_t value)
{
    put16(out, (uint16_t)value);
    put16(out + 2, (uint16_t)(value >> 16));
}

static uint32_t get32(const uint8_t *in)
{
    return (uint32_t)in[0] | (uint32_t)in[1] << 8 |
           (uint32_t)in[2] << 16 | (uint32_t)in[3] << 24;
}

static void put_be(uint8_t *out, uint16_t value)
{
    out[0] = (uint8_t)(value >> 8);
    out[1] = (uint8_t)value;
}

static uint16_t get_be(const uint8_t *in)
{ return (uint16_t)((uint16_t)in[0] << 8 | in[1]); }

enum { BALANCE_ONLY_PROGRAM = 6u, PROGRAM_FEATURE_BALANCE_ONLY = 1u,
       PROGRAM_FEATURE_BALANCE_ONLY_ALL_CHEMISTRIES = 2u };

static uint8_t program_code(const UsbDiagSnapshot *s)
{
    if (s->chemistry == BATTERY_CHEM_PB) {
        if (s->mode == PROGRAM_MODE_DISCHARGE) return 1u;
        if (s->mode == PROGRAM_MODE_PB_AGM) return 4u;
        if (s->mode == PROGRAM_MODE_PB_COLD) return 5u;
        return 0u;
    }
    switch (s->mode) {
    case PROGRAM_MODE_BALANCE_ONLY: return BALANCE_ONLY_PROGRAM;
    case PROGRAM_MODE_CHARGE:
        return (s->chemistry <= BATTERY_CHEM_LIHV ||
                s->chemistry == BATTERY_CHEM_NAION) ? 1u : 0u;
    case PROGRAM_MODE_DISCHARGE: return 2u;
    case PROGRAM_MODE_STORAGE:
    case PROGRAM_MODE_REPEAK: return 3u;
    case PROGRAM_MODE_CYCLE_CD: return 4u;
    case PROGRAM_MODE_CYCLE_DC: return 5u;
    default: return 0u;
    }
}

static bool decode_start(const uint8_t *body, UsbDiagControl *control)
{
    static const ProgramMode lithium_modes[] = {
        PROGRAM_MODE_BALANCE, PROGRAM_MODE_CHARGE, PROGRAM_MODE_DISCHARGE, PROGRAM_MODE_STORAGE
    };
    const uint8_t chemistry = body[1], program = body[3];
    if (chemistry >= BATTERY_CHEM_COUNT || body[2] == 0u ||
        body[14] > 1u || body[15] != 0u) return false;
    const bool lithium = chemistry <= BATTERY_CHEM_LIHV || chemistry == BATTERY_CHEM_NAION;
    ProgramMode mode;
    if (program == BALANCE_ONLY_PROGRAM) {
        if (!lithium || body[2] < 2u || body[2] > 6u ||
            get_be(body + 4) || get_be(body + 6) || get_be(body + 8)) return false;
        mode = PROGRAM_MODE_BALANCE_ONLY;
    } else if (lithium) {
        if (program >= sizeof(lithium_modes) / sizeof(lithium_modes[0]))
            return false;
        mode = lithium_modes[program];
        if (mode == PROGRAM_MODE_STORAGE && get_be(body + 6) != get_be(body + 8))
            return false;
    } else if (chemistry == BATTERY_CHEM_PB &&
               (program <= 1u || program == 4u || program == 5u)) {
        mode = program == 0u ? PROGRAM_MODE_PB_NORMAL :
               program == 1u ? PROGRAM_MODE_DISCHARGE :
               program == 4u ? PROGRAM_MODE_PB_AGM : PROGRAM_MODE_PB_COLD;
    } else if (chemistry != BATTERY_CHEM_PB) {
        switch (program) {
        case 0u: mode = PROGRAM_MODE_CHARGE; break;
        case 2u: mode = PROGRAM_MODE_DISCHARGE; break;
        case 3u: mode = PROGRAM_MODE_REPEAK; break;
        case 4u: mode = PROGRAM_MODE_CYCLE_CD; break;
        case 5u: mode = PROGRAM_MODE_CYCLE_DC; break;
        default: return false;
        }
    } else {
        return false;
    }
    const bool cycle = mode == PROGRAM_MODE_CYCLE_CD || mode == PROGRAM_MODE_CYCLE_DC;
    if ((body[10] && (!cycle || body[10] > 5u)) ||
        (body[11] && ((!cycle && mode != PROGRAM_MODE_REPEAK) ||
                      body[11] < 10u || body[11] > 120u)) ||
        body[12] || body[13]) return false;
    const bool discharge = mode == PROGRAM_MODE_DISCHARGE;
    *control = (UsbDiagControl) {
        .command = USB_DIAG_COMMAND_START, .chemistry = chemistry,
        .cells = body[2], .mode = (uint8_t)mode,
        .current_ma = (uint16_t)(100u * body[discharge ? 5 : 4]),
        .storage_discharge_ma = (mode == PROGRAM_MODE_STORAGE ||
            mode == PROGRAM_MODE_CYCLE_CD || mode == PROGRAM_MODE_CYCLE_DC) ?
            (uint16_t)(100u * body[5]) : 0u,
        .cycle_discharge_target_mv =
            mode == PROGRAM_MODE_CYCLE_CD || mode == PROGRAM_MODE_CYCLE_DC ?
            get_be(body + 6) : 0u,
        .target_mv = get_be(body + (discharge ? 6 : 8)),
        .cycle_count = body[10], .cycle_rest_min = body[11],
        .switch_from_dc = body[14] == 1u
    };
    return true;
}

static uint8_t checksum(const uint8_t *payload, size_t length)
{
    uint8_t sum = 0u;
    for (size_t i = 0u; i < length; ++i)
        sum = (uint8_t)(sum + payload[i]);
    return sum;
}

static UsbDiagResult make_response(uint8_t command, const uint8_t *body,
                                    size_t body_length, uint8_t *response,
                                    size_t capacity, size_t *length)
{
    const size_t total = body_length + 4u;
    if (capacity < total || total > USB_DIAG_FRAME_MAX || body_length > 61u)
        return USB_DIAG_NO_SPACE;
    response[0] = 0x0Fu;
    response[1] = (uint8_t)(body_length + 2u);
    response[2] = command;
    for (size_t i = 0u; i < body_length; ++i)
        response[3u + i] = body[i];
    response[3u + body_length] = checksum(response + 2u, body_length + 1u);
    *length = total;
    return USB_DIAG_OK;
}

enum {
    LOG_READ_OK, LOG_READ_EMPTY, LOG_READ_DIFFERENT_SESSION,
    LOG_READ_OVERWRITTEN, LOG_READ_UNAVAILABLE
};

static size_t encode_battery_log(uint8_t command, const uint8_t *payload,
                                 const BatteryLog *log, uint8_t body[28])
{
    body[0] = 1u; /* Channel A, as with the Neo commands. */
    body[1] = 1u; /* Layout version. */
    if (command == USB_DIAG_COMMAND_LOG_STATUS) {
        body[2] = log->state;
        body[3] = log->fault;
        body[4] = log->config.chemistry;
        body[5] = log->config.mode;
        body[6] = log->config.cells;
        body[7] = log->source;
        put32(body + 8, log->id);
        put32(body + 12, log->started_ms);
        put32(body + 16, log->elapsed_ms);
        put32(body + 20, log->total_points);
        put16(body + 24, (uint16_t)log->config.target_mv);
        put16(body + 26, log->config.discharge_target_mv);
        return 28u;
    }
    body[2] = !log->id ? LOG_READ_EMPTY :
        get32(payload) != log->id ? LOG_READ_DIFFERENT_SESSION : LOG_READ_OK;
    put32(body + 3, log->id);
    if (command == USB_DIAG_COMMAND_LOG_DETAIL) {
        const uint8_t page = payload[4];
        body[7] = page;
        if (body[2] != LOG_READ_OK) return 8u;
        if (page == 0u) {
            put32(body + 8, log->charged_mah);
            put32(body + 12, log->discharged_mah);
            put32(body + 16, log->charged_mwh);
            put32(body + 20, log->discharged_mwh);
            put16(body + 24, log->config.charge_ma);
            put16(body + 26, log->config.discharge_ma);
            return 28u;
        }
        if (page == 3u) {
            if (!log->ir.valid) {
                body[2] = LOG_READ_UNAVAILABLE;
                return 8u;
            }
            body[8] = log->ir.cell_mask;
            put16(body + 9, log->ir.pack_mohm);
            put16(body + 11, log->ir.reference_mv);
            for (unsigned i = 0u; i < 6u; ++i)
                put16(body + 13u + 2u * i, log->ir.cell_mohm[i]);
            return 25u;
        }
        const bool before = page == 1u;
        const bool pack_valid = before ? log->before.pack_valid : log->total_points != 0u;
        const uint8_t mask = before ? log->before.cell_valid_mask : log->latest.cell_mask;
        if (!pack_valid && !mask) {
            body[2] = LOG_READ_UNAVAILABLE;
            return 8u;
        }
        body[8] = pack_valid;
        body[9] = mask;
        if (pack_valid) put16(body + 10, before ? log->before.pack_mv : log->latest.pack_mv);
        const uint16_t *cells = before ? log->before.cell_mv : log->latest.cell_mv;
        for (unsigned i = 0u; i < 6u; ++i)
            if (mask & (1u << i)) put16(body + 12u + 2u * i, cells[i]);
        if (!before) {
            put32(body + 24, log->latest.elapsed_ms);
            return 28u;
        }
        return 24u;
    }

    const uint32_t index = get32(payload + 4);
    put32(body + 7, index);
    if (body[2] != LOG_READ_OK) return 11u;
    const BatteryLogPoint *point = battery_log_point(log, index);
    if (!point) {
        body[2] = index < battery_log_first_point(log) ?
                  LOG_READ_OVERWRITTEN : LOG_READ_UNAVAILABLE;
        return 11u;
    }
    if (command == USB_DIAG_COMMAND_LOG_CELLS) {
        body[11] = point->cell_mask;
        for (unsigned i = 0u; i < 6u; ++i)
            put16(body + 12u + 2u * i, point->cell_mv[i]);
        put16(body + 24, point->charged_mah);
        put16(body + 26, point->discharged_mah);
    } else {
        put32(body + 11, point->elapsed_ms);
        put16(body + 15, point->input_mv);
        put16(body + 17, point->pack_mv);
        put16(body + 19, (uint16_t)point->output_ma);
        put16(body + 21, point->target_ma);
        if (point->temp_valid) put16(body + 23, (uint16_t)point->device_temp_decic);
        body[25] = point->temp_valid;
        body[26] = point->phase;
        body[27] = point->limit;
    }
    return 28u;
}

UsbDiagResult usb_diag_handle(const uint8_t *request, size_t request_length,
                              const UsbDiagSnapshot *snapshot,
                              uint8_t *response, size_t response_capacity,
                              size_t *response_length, UsbDiagControl *control)
{
    if (!request || !snapshot || !response || !response_length)
        return USB_DIAG_BAD_ARGUMENT;
    *response_length = 0u;
    if (control) *control = (UsbDiagControl){0};
    if (request_length < 4u || request_length > USB_DIAG_FRAME_MAX ||
        request[0] != 0x0Fu || request[1] < 2u ||
        (size_t)request[1] + 2u > request_length)
        return USB_DIAG_BAD_FRAME;
    const size_t end = (size_t)request[1] + 1u;
    if (request[end] != checksum(request + 2u, end - 2u))
        return USB_DIAG_BAD_FRAME;
    const uint8_t command = request[2];
    const uint8_t len = request[1];
    if (command >= USB_DIAG_COMMAND_LOG_STATUS &&
        command <= USB_DIAG_COMMAND_LOG_DETAIL) {
        const uint8_t expected = command == USB_DIAG_COMMAND_LOG_STATUS ? 3u :
                                 command == USB_DIAG_COMMAND_LOG_DETAIL ? 8u : 11u;
        if (len != expected || request[3] != 1u || !snapshot->battery_log ||
            (command == USB_DIAG_COMMAND_LOG_DETAIL && request[8] > 3u))
            return USB_DIAG_UNSUPPORTED;
        uint8_t body[28] = {0};
        const size_t length = encode_battery_log(command, request + 4,
                                                 snapshot->battery_log, body);
        return make_response(command, body, length, response,
                             response_capacity, response_length);
    }
    if (command == USB_DIAG_COMMAND_PROGRAM_OPTIONS) {
        if (len == 3u && request[3] == 1u) {
            uint8_t body[8] = {1u, snapshot->dc_selected, snapshot->cycle_count,
                               snapshot->cycle_rest_min};
            put_be(body + 4, snapshot->dc_voltage_mv);
            put_be(body + 6, snapshot->dc_current_ma);
            return make_response(command, body, sizeof body, response,
                                 response_capacity, response_length);
        }
        if (len != 8u || request[3] != 1u || request[4] != 1u || !control)
            return USB_DIAG_UNSUPPORTED;
        const uint8_t ack[] = {1u, snapshot->dc_start_ready ? 0u : 1u};
        const UsbDiagResult result = make_response(command, ack, sizeof ack,
            response, response_capacity, response_length);
        if (result != USB_DIAG_OK || !snapshot->dc_start_ready) return result;
        *control = (UsbDiagControl){.command = command,
            .target_mv = get_be(request + 5), .current_ma = get_be(request + 7)};
        return USB_DIAG_CONTROL_REQUEST;
    }
    if (command == USB_DIAG_COMMAND_RESISTANCE) {
        if ((len != 3u && len != 4u) || request[3] != 1u ||
            (len == 4u && request[4] != 1u)) return USB_DIAG_UNSUPPORTED;
        const bool requested = len == 4u && control && snapshot->resistance_ready;
        const uint8_t flags = (snapshot->resistance_ready ? 1u : 0u) |
                              (snapshot->resistance_measuring ? 2u : 0u) |
                              (requested ? 4u : 0u);
        uint8_t body[19] = {1u, flags, 0u, 0u, snapshot->resistance_outcome,
                           snapshot->fault, snapshot->cell_ir_valid_mask};
        put16(body + 2, snapshot->resistance_sequence);
        for (unsigned cell = 0u; cell < 6u; ++cell)
            if (snapshot->cell_ir_valid_mask & (1u << cell))
                put16(body + 7u + 2u * cell, snapshot->cell_ir_mohm[cell]);
        const UsbDiagResult result = make_response(command, body, sizeof body,
                                                  response, response_capacity, response_length);
        if (result != USB_DIAG_OK || !requested) return result;
        control->command = command;
        return USB_DIAG_CONTROL_REQUEST;
    }
    if (command == USB_DIAG_COMMAND_WIZARD) {
        if (!control || len != 2u) return USB_DIAG_UNSUPPORTED;
        control->command = command;
        return USB_DIAG_CONTROL_REQUEST;
    }
    if (command == USB_DIAG_COMMAND_ADC_BENCHMARK) {
        if (!control || len != 3u || request[3] != 1u ||
            !snapshot->bench.adc_benchmark || snapshot->work_state == 1u)
            return USB_DIAG_UNSUPPORTED;
        control->command = command;
        return USB_DIAG_CONTROL_REQUEST;
    }
    if (command == USB_DIAG_COMMAND_IDENTITY) {
        /* Mac ChargerMaster's 0x57 request has 16 zero bytes after selector;
         * the compact request has only selector. Both are read-only. */
        if (request[3] != 1u || (request[1] != 3u && request[1] != 19u))
            return USB_DIAG_UNSUPPORTED;
        for (size_t i = 4u; i < end; ++i)
            if (request[i] != 0u) return USB_DIAG_BAD_FRAME;
        enum { model_offset = 2u };
        uint8_t identity[] = {
            1u, 0u,
            'B', '6', 'O', 'P', 'E', 'N',
            1u, 0u, 0u, 0u, 0u,
            USB_VERSION_MAJOR, USB_VERSION_MINOR,
            1u, 0u, 0u
        };
        /* The identity record has its own zero-sum check byte. */
        identity[sizeof identity - 1u] = (uint8_t)(0u - checksum(
            identity + model_offset, sizeof identity - model_offset - 1u));
        return make_response(command, identity, sizeof identity,
                             response, response_capacity, response_length);
    }
    if (command == USB_DIAG_COMMAND_SNAPSHOT) {
        if (request[1] != 2u) return USB_DIAG_UNSUPPORTED;
        uint8_t body[26] = {1u, snapshot->state, snapshot->fault,
                            snapshot->valid_cells};
        put16(body + 4u, snapshot->input_mv);
        put16(body + 6u, snapshot->output_mv);
        put16(body + 8u, (uint16_t)snapshot->output_ma);
        for (unsigned i = 0u; i < 6u; ++i)
            put16(body + 10u + i * 2u, snapshot->cells_mv[i]);
        put32(body + 22u, snapshot->uptime_ms);
        return make_response(command, body, 26u,
                             response, response_capacity, response_length);
    }
    if (command == USB_DIAG_COMMAND_BENCH && len == 3u) {
        const UsbBenchSnapshot *bench = &snapshot->bench;
        if (request[3] == 1u) {
            uint8_t body[27] = {1u, 1u, snapshot->state, bench->reason,
                               bench->direction, bench->adc_detail,
                               bench->adc_repeats, bench->ir_detail};
            put32(body + 8, bench->elapsed_ms);
            put16(body + 12, bench->input_mv);
            put16(body + 14, bench->pack_mv);
            put16(body + 16, bench->cell_mv);
            put16(body + 18, bench->current_ma);
            put16(body + 20, bench->adc_raw);
            put16(body + 22, bench->adc_pack_mv);
            put16(body + 24, bench->adc_cell_mv);
            body[26] = bench->charge_available;
            return make_response(command, body, sizeof body,
                                 response, response_capacity, response_length);
        }
        if (request[3] == 2u) {
            uint8_t body[19] = {1u, 2u, bench->pd_state};
            put16(body + 3, snapshot->input_mv);
            put16(body + 5, bench->pd_mv);
            put16(body + 7, bench->pd_ma);
            put16(body + 9, bench->target_mv);
            put16(body + 11, bench->target_ma);
            for (unsigned i = 0; i < 3; ++i)
                put16(body + 13 + 2 * i, bench->adc_current_raw[i]);
            return make_response(command, body, sizeof body,
                                 response, response_capacity, response_length);
        }
        if (request[3] == 4u) {
            uint8_t body[22] = {1u, 4u};
            put32(body + 2, snapshot->reset_flags);
            put32(body + 6, snapshot->exception);
            put32(body + 10, snapshot->fault_pc);
            put32(body + 14, snapshot->cfsr);
            put32(body + 18, snapshot->hfsr);
            return make_response(command, body, sizeof body,
                                 response, response_capacity, response_length);
        }
        if (request[3] == 3u) {
            uint8_t body[7] = {1u, 3u, bench->idle_zero};
            put16(body + 3, snapshot->input_mv);
            put16(body + 5, bench->idle_zero ? bench->idle_output_mv : 0u);
            return make_response(command, body, sizeof body,
                                 response, response_capacity, response_length);
        }
        if (request[3] == 5u) {
            uint8_t body[7] = {1u, 5u, bench->lcd_dma_state};
            put32(body + 3, bench->lcd_dma_bytes);
            return make_response(command, body, sizeof body,
                                 response, response_capacity, response_length);
        }
        if (request[3] == 6u && bench->adc_benchmark) {
            const ControlAdcBenchmark *result = bench->adc_benchmark;
            uint8_t body[14] = {1u, 6u, result->sequence, result->result};
            put32(body + 4, result->polling_cycles);
            put32(body + 8, result->dma_cycles);
            put16(body + 12, result->max_raw_difference);
            return make_response(command, body, sizeof body, response,
                                 response_capacity, response_length);
        }
        enum { FIRST_ADC_PAGE = 7u, RANKS_PER_PAGE = 5u };
        const unsigned page = request[3];
        const ControlAdcBenchmark *sample = bench->adc_samples;
        if (sample && snapshot->work_state != 1u && page >= FIRST_ADC_PAGE &&
            page < FIRST_ADC_PAGE + CONTROL_ADC_SCAN_RANKS / RANKS_PER_PAGE) {
            const unsigned first = (page - FIRST_ADC_PAGE) * RANKS_PER_PAGE;
            uint8_t body[6u + RANKS_PER_PAGE * 4u] = {
                1u, (uint8_t)page, sample->sequence, sample->result,
                (uint8_t)first, RANKS_PER_PAGE
            };
            const bool paired = sample->result == ADC_BENCHMARK_OK;
            for (unsigned i = 0u; i < RANKS_PER_PAGE; ++i) {
                put16(body + 6u + 4u * i,
                    paired || sample->result == ADC_TRACE_ACTIVE_POLLING ?
                        sample->polling_raw[first + i] : UINT16_MAX);
                put16(body + 8u + 4u * i,
                    paired || sample->result == ADC_TRACE_ACTIVE_DMA ?
                        sample->dma_raw[first + i] : UINT16_MAX);
            }
            return make_response(command, body, sizeof body, response,
                                 response_capacity, response_length);
        }
    }
    if ((command == USB_DIAG_COMMAND_DISCHARGE_TRACE ||
         command == USB_DIAG_COMMAND_CHARGE_TRACE) && len == 4u &&
        snapshot->discharge_trace && snapshot->work_state != 1u) {
        const uint16_t index = (uint16_t)(request[3] | request[4] << 8u);
        const uint32_t total = snapshot->trace_charge ==
            (command == USB_DIAG_COMMAND_CHARGE_TRACE) ?
            snapshot->discharge_trace_total : 0u;
        const uint16_t count = total < USB_DISCHARGE_TRACE_CAPACITY ?
            (uint16_t)total : USB_DISCHARGE_TRACE_CAPACITY;
        const uint32_t dropped = total - count;
        uint8_t body[25] = {1u};
        put16(body + 1, index);
        put16(body + 3, count);
        put32(body + 5, dropped);
        if (index >= count)
            return make_response(command, body, 9u, response,
                                 response_capacity, response_length);
        const UsbDischargeTraceSample *sample = snapshot->discharge_trace +
            (dropped + index) % USB_DISCHARGE_TRACE_CAPACITY;
        put32(body + 9, sample->time_ms);
        put16(body + 13, sample->input_mv);
        put16(body + 15, sample->output_mv);
        put16(body + 17, sample->cell_mv);
        put16(body + 19, (uint16_t)sample->current_ma);
        put16(body + 21, sample->control);
        body[23] = sample->phase;
        body[24] = sample->adc_ms;
        return make_response(command, body, sizeof body, response,
                             response_capacity, response_length);
    }
    if (command == USB_DIAG_COMMAND_BALANCE_TRACE && len == 4u &&
        snapshot->work_state != 1u) {
        const uint16_t index = (uint16_t)(request[3] | request[4] << 8u);
        const uint32_t total = snapshot->balance_trace ? snapshot->balance_trace_total : 0u;
        const uint16_t count = total < USB_BALANCE_TRACE_CAPACITY ?
            (uint16_t)total : USB_BALANCE_TRACE_CAPACITY;
        const uint32_t dropped = total - count;
        uint8_t body[28] = {1u};
        put16(body + 1u, index);
        put16(body + 3u, count);
        put32(body + 5u, dropped);
        if (index >= count)
            return make_response(command, body, 9u, response,
                                 response_capacity, response_length);
        const UsbBalanceTraceSample *sample = snapshot->balance_trace +
            (dropped + index) % USB_BALANCE_TRACE_CAPACITY;
        for (unsigned cell = 0u; cell < 6u; ++cell)
            put16(body + 9u + 2u * cell, sample->cell_mv[cell]);
        put16(body + 21u, sample->average_ma);
        body[23] = sample->pulse_mask;
        body[24] = sample->selected_mask;
        body[25] = sample->pulse_ms;
        body[26] = sample->cycle_ms;
        body[27] = sample->adc_ms;
        return make_response(command, body, sizeof body, response,
                             response_capacity, response_length);
    }
    /* ChargerMaster's neo channel mask. This charger exposes channel A. */
    if (len < 3u || request[3] != 1u) return USB_DIAG_UNSUPPORTED;
    if (command == 0x55u && len == 3u) {
        uint8_t body[26] = {1u, snapshot->work_state};
        put_be(body + 2, snapshot->work_state == 4u ? snapshot->fault :
                                                      snapshot->moved_mah);
        put_be(body + 4, snapshot->elapsed_s);
        put_be(body + 6, snapshot->output_mv);
        const int32_t current = snapshot->output_ma;
        put_be(body + 8, (uint16_t)(current < 0 ? -current : current));
        body[10] = 0x80u; /* No external battery temperature sensor. */
        body[11] = snapshot->internal_temp_valid ? snapshot->internal_temp_c : 0x80u;
        put_be(body + 12, snapshot->pack_ir_mohm);
        for (unsigned i = 0; i < 6; ++i)
            if (snapshot->valid_cells & (1u << i))
                put_be(body + 14 + 2 * i, snapshot->cells_mv[i]);
        return make_response(command, body, sizeof body,
                             response, response_capacity, response_length);
    }
    if (command == 0x5Fu && (len == 3u || len == 7u)) {
        uint8_t body[] = {1u, snapshot->work_state, snapshot->chemistry,
                          snapshot->cells, program_code(snapshot),
                          (uint8_t)(snapshot->charge_ma / 100u),
                          (uint8_t)(snapshot->discharge_ma / 100u),
                          PROGRAM_FEATURE_BALANCE_ONLY | PROGRAM_FEATURE_BALANCE_ONLY_ALL_CHEMISTRIES,
                          1u, 1u};
        if (len == 7u)
            for (unsigned i = 4; i < 8; ++i)
                if (request[i] != 0u) body[9] = 0u;
        return make_response(command, body, sizeof body,
                             response, response_capacity, response_length);
    }
    if (command == 0x5Au && len == 3u) {
        uint8_t body[14] = {1u, snapshot->cycle_rest_min,
                           snapshot->safety_timer_min != 0u};
        put_be(body + 3, snapshot->safety_timer_min);
        body[5] = snapshot->capacity_limit_mah != 0u;
        put_be(body + 6, snapshot->capacity_limit_mah);
        body[8] = snapshot->key_sound != 0u;
        put_be(body + 10, snapshot->min_input_mv);
        body[13] = snapshot->max_input_power_w_div10;
        return make_response(command, body, sizeof body,
                             response, response_capacity, response_length);
    }
    if (!control) return USB_DIAG_UNSUPPORTED;
    if (command == USB_DIAG_COMMAND_START && len == 18u) {
        if (snapshot->work_state == 1u || snapshot->fault_pending ||
            !decode_start(request + 3, control))
            return USB_DIAG_UNSUPPORTED;
    } else if (command == USB_DIAG_COMMAND_STOP && len == 3u) {
        control->command = command;
    } else if (command == USB_DIAG_COMMAND_SETTING && len == 7u) {
        *control = (UsbDiagControl){.command = command, .setting = request[4],
                                    .enabled = request[5],
                                    .setting_value = get_be(request + 6)};
        return USB_DIAG_CONTROL_REQUEST;
    } else return USB_DIAG_UNSUPPORTED;

    uint8_t ack[] = {1u, command == USB_DIAG_COMMAND_STOP ? 1u : 0u};
    if (make_response(command, ack, sizeof ack, response,
                      response_capacity, response_length) != USB_DIAG_OK)
        return USB_DIAG_NO_SPACE;
    return USB_DIAG_CONTROL_REQUEST;
}
