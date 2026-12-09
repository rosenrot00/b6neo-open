#include "usb_diag_protocol.h"
#include "usb_diag_service.h"
#include "charger_ui.h"
#include "../../firmware/firmware_version.h"

#include <assert.h>
#include <string.h>

static void identity_and_snapshot(void)
{
    const uint8_t identity_request[] = {0x0f, 3, 0x57, 1, 0x58};
    const uint8_t snapshot_request[] = {0x0f, 2, 0x70, 0x70};
    UsbDiagSnapshot sample = {.input_mv = 20000u, .output_mv = 4000u,
                              .output_ma = -100, .valid_cells = 1u,
                              .state = 2u, .uptime_ms = 123456u};
    sample.cells_mv[0] = 4000u;
    uint8_t response[64];
    size_t length = 0u;
    assert(usb_diag_handle(identity_request, sizeof identity_request,
                           &sample, response, sizeof response, &length, NULL) ==
           USB_DIAG_OK);
    assert(length == 22u && response[0] == 0x0fu && response[1] == 20u);
    static const uint8_t runtime_identity[] = {
        'B', '6', 'O', 'P', 'E', 'N', 1u, 0u, 0u, 0u, 0u,
        USB_VERSION_MAJOR, USB_VERSION_MINOR, 1u, 0u
    };
    unsigned identity_sum = 0u;
    for (size_t i = 0u; i < sizeof runtime_identity; ++i)
        identity_sum += runtime_identity[i];
    const uint8_t identity_check_byte = (uint8_t)(0u - identity_sum);
    assert(memcmp(response + 5u, runtime_identity, sizeof runtime_identity) == 0);
    assert(response[20] == identity_check_byte && response[21] == 0x58u);
    const uint8_t mac_identity_request[21] = {0x0f, 19, 0x57, 1, [20] = 0x58};
    assert(usb_diag_handle(mac_identity_request, sizeof mac_identity_request,
                           &sample, response, sizeof response, &length, NULL) ==
           USB_DIAG_OK);
    assert(length == 22u && memcmp(response + 5u, runtime_identity, sizeof runtime_identity) == 0);
    assert(response[20] == identity_check_byte && response[21] == 0x58u);
    assert(usb_diag_handle(snapshot_request, sizeof snapshot_request,
                           &sample, response, sizeof response, &length, NULL) ==
           USB_DIAG_OK);
    assert(length == 30u && response[1] == 28u && response[2] == 0x70u);
    assert(response[3] == 1u && response[4] == 2u);
    assert(response[7] == 0x20u && response[8] == 0x4eu); /* 20,000 mV */
    assert(response[11] == 0x9cu && response[12] == 0xffu); /* -100 mA */
    assert(response[25] == 0x40u && response[26] == 0xe2u);
}

static void reject_commands_and_bad_frames(void)
{
    const uint8_t start[] = {0x0f, 2, 0x05, 0x05};
    const uint8_t bad_sum[] = {0x0f, 2, 0x70, 0x00};
    const uint8_t too_short[] = {0x0f, 19, 0x57, 1};
    UsbDiagSnapshot sample = {0};
    uint8_t response[64];
    size_t length = 42u;
    assert(usb_diag_handle(start, sizeof start, &sample, response,
                           sizeof response, &length, NULL) == USB_DIAG_UNSUPPORTED);
    assert(length == 0u);
    assert(usb_diag_handle(bad_sum, sizeof bad_sum, &sample, response,
                           sizeof response, &length, NULL) == USB_DIAG_BAD_FRAME);
    assert(usb_diag_handle(too_short, sizeof too_short, &sample, response,
                           sizeof response, &length, NULL) == USB_DIAG_BAD_FRAME);
    assert(usb_diag_handle(start, sizeof start, &sample, response, 3u,
                           &length, NULL) == USB_DIAG_UNSUPPORTED);
}

static void queued_dispatch(void)
{
    usb_hid_device_t device;
    usb_hid_report_t report;
    UsbDiagSnapshot sample = {.input_mv = 12000u};
    const uint8_t request[] = {0x0f, 2, 0x70, 0x70};
    usb_hid_device_init(&device);
    usb_hid_device_set_configured(&device, true);
    assert(usb_hid_device_receive_out(&device, 1u, request,
                                      sizeof request) == USB_HID_OK);
    assert(usb_diag_service_once(&device, &sample, NULL) == USB_HID_OK);
    assert(usb_hid_device_peek_in(&device, &report) == USB_HID_OK);
    assert(report.report_id == 1u && report.length == 30u);
    assert(report.data[7] == 0xe0u && report.data[8] == 0x2eu);
    assert(usb_hid_device_complete_in(&device, true) == USB_HID_OK);
    assert(usb_hid_device_peek_in(&device, &report) == USB_HID_QUEUE_EMPTY);

    const uint8_t wizard[] = {0x0f, 2, 0x60, 0x60};
    assert(usb_hid_device_receive_out(&device, 0u, wizard,
                                      sizeof wizard) == USB_HID_OK);
    UsbDiagControl control = {0};
    assert(usb_diag_service_once(&device, &sample, &control) == USB_HID_OK);
    assert(control.command == USB_DIAG_COMMAND_WIZARD);
    /* A request is an event for the application, not a promise that the
     * missing bootloader entry route worked. */
    assert(usb_hid_device_peek_in(&device, &report) == USB_HID_QUEUE_EMPTY);
}

static void charger_master_requests(void)
{
    UsbDiagSnapshot sample = {.work_state = 2u, .output_mv = 4000u,
                              .valid_cells = 1u, .cells_mv = {4000u},
                              .internal_temp_c = 31u, .internal_temp_valid = true};
    UsbDiagControl control;
    uint8_t response[32];
    size_t length;
    const uint8_t status[] = {0x0f, 3u, 0x55u, 1u, 0x56u};
    assert(usb_diag_handle(status, sizeof status, &sample, response,
                           sizeof response, &length, &control) == USB_DIAG_OK);
    assert(length == 30u && response[4] == 2u && response[9] == 0x0fu &&
           response[10] == 0xa0u && response[17] == 0x0fu && response[18] == 0xa0u);
    assert(response[13] == 0x80u && response[14] == 31u);
    const uint8_t start[] = {0x0fu, 18u, 5u, 1u, 1u, 1u, 2u, 0u, 2u,
                             0x0cu, 0x80u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0x98u};
    assert(usb_diag_handle(start, sizeof start, &sample, response,
                           sizeof response, &length, &control) ==
           USB_DIAG_CONTROL_REQUEST);
    assert(control.command == 5u && control.cells == 1u &&
           control.current_ma == 200u && control.target_mv == 3200u);
    /* Storage START carries both current settings and the same target in
     * the charge and discharge target slots. */
    const uint8_t storage_start[] = {
        0x0fu, 18u, 5u, 1u, 1u, 4u, 3u, 30u, 7u, 0x0eu, 0xd8u,
        0x0eu, 0xd8u, 0u, 0u, 0u, 0u, 0u, 0u, 0xffu
    };
    assert(usb_diag_handle(storage_start, sizeof storage_start, &sample, response,
                           sizeof response, &length, &control) ==
           USB_DIAG_CONTROL_REQUEST);
    assert(control.mode == PROGRAM_MODE_STORAGE && control.target_mv == 3800u &&
           control.current_ma == 3000u && control.storage_discharge_ma == 700u);
    uint8_t nickel_start[sizeof start];
    memcpy(nickel_start, start, sizeof start);
    nickel_start[4] = BATTERY_CHEM_NIMH;
    nickel_start[6] = 4u; /* Charge then discharge cycle. */
    nickel_start[7] = 3u; /* 0.3 A charge. */
    nickel_start[8] = 2u; /* 0.2 A discharge. */
    nickel_start[9] = 3u;
    nickel_start[10] = 0x84u; /* 0.9 V/cell discharge cutoff. */
    nickel_start[11] = 0u;
    nickel_start[12] = 6u; /* -6 mV saved pack threshold. */
    uint8_t sum = 0u;
    for (size_t i = 2u; i + 1u < sizeof nickel_start; ++i)
        sum = (uint8_t)(sum + nickel_start[i]);
    nickel_start[sizeof nickel_start - 1u] = sum;
    assert(usb_diag_handle(nickel_start, sizeof nickel_start, &sample, response,
                           sizeof response, &length, &control) ==
           USB_DIAG_CONTROL_REQUEST);
    assert(control.chemistry == BATTERY_CHEM_NIMH &&
           control.mode == PROGRAM_MODE_CYCLE_CD && control.cells == 1u &&
           control.current_ma == 300u && control.storage_discharge_ma == 200u &&
           control.cycle_discharge_target_mv == 900u &&
           control.target_mv == 6u);
    sample.chemistry = BATTERY_CHEM_NIMH;
    sample.mode = PROGRAM_MODE_CYCLE_DC;
    const uint8_t profile[] = {0x0fu, 3u, 0x5fu, 1u, 0x60u};
    assert(usb_diag_handle(profile, sizeof profile, &sample, response,
                           sizeof response, &length, &control) == USB_DIAG_OK);
    assert(response[7] == 5u);
    uint8_t lead_start[sizeof start];
    memcpy(lead_start, start, sizeof start);
    lead_start[4] = BATTERY_CHEM_PB;
    lead_start[5] = 3u;
    lead_start[6] = 4u; /* Local extension: AGM. */
    lead_start[7] = 2u;
    lead_start[9] = 0u;
    lead_start[10] = 0u;
    lead_start[11] = 9u;
    lead_start[12] = 0x60u; /* 2.40 V/cell. */
    sum = 0u;
    for (size_t i = 2u; i + 1u < sizeof lead_start; ++i)
        sum = (uint8_t)(sum + lead_start[i]);
    lead_start[sizeof lead_start - 1u] = sum;
    assert(usb_diag_handle(lead_start, sizeof lead_start, &sample, response,
                           sizeof response, &length, &control) ==
           USB_DIAG_CONTROL_REQUEST);
    assert(control.chemistry == BATTERY_CHEM_PB &&
           control.mode == PROGRAM_MODE_PB_AGM && control.cells == 3u &&
           control.current_ma == 200u && control.target_mv == 2400u);
    uint8_t sodium_start[sizeof start];
    memcpy(sodium_start, start, sizeof start);
    sodium_start[4] = BATTERY_CHEM_NAION; /* New local chemistry ID 7. */
    sodium_start[6] = 1u; /* Charge. */
    sodium_start[7] = 2u; /* 0.2 A. */
    sodium_start[9] = sodium_start[10] = 0u;
    sodium_start[11] = 0x0du;
    sodium_start[12] = 0x7au; /* 3.45 V/cell. */
    sum = 0u;
    for (size_t i = 2u; i + 1u < sizeof sodium_start; ++i)
        sum = (uint8_t)(sum + sodium_start[i]);
    sodium_start[sizeof sodium_start - 1u] = sum;
    assert(usb_diag_handle(sodium_start, sizeof sodium_start, &sample, response,
                           sizeof response, &length, &control) ==
           USB_DIAG_CONTROL_REQUEST);
    assert(control.chemistry == BATTERY_CHEM_NAION &&
           control.mode == PROGRAM_MODE_CHARGE && control.cells == 1u &&
           control.current_ma == 200u && control.target_mv == 3450u);
    uint8_t balance_only[] = {0x0fu, 18u, 5u, 1u, 0u, 4u, 6u, 0u, 0u,
                              0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 1u, 0u, 0x11u};
    assert(usb_diag_handle(balance_only, sizeof balance_only, &sample, response,
                           sizeof response, &length, &control) == USB_DIAG_CONTROL_REQUEST);
    assert(control.mode == PROGRAM_MODE_BALANCE_ONLY && !control.target_mv && !control.current_ma);
    balance_only[4] = BATTERY_CHEM_NAION;
    balance_only[19] = (uint8_t)(0x11u + BATTERY_CHEM_NAION);
    assert(usb_diag_handle(balance_only, sizeof balance_only, &sample, response,
                           sizeof response, &length, &control) == USB_DIAG_CONTROL_REQUEST);
    assert(control.chemistry == BATTERY_CHEM_NAION && control.mode == PROGRAM_MODE_BALANCE_ONLY);
    balance_only[4] = BATTERY_CHEM_NIMH;
    balance_only[19] = (uint8_t)(0x11u + BATTERY_CHEM_NIMH);
    assert(usb_diag_handle(balance_only, sizeof balance_only, &sample, response,
                           sizeof response, &length, &control) == USB_DIAG_UNSUPPORTED);
    balance_only[4] = BATTERY_CHEM_LIPO;
    balance_only[7] = 1u;
    balance_only[19] = 0x12u;
    assert(usb_diag_handle(balance_only, sizeof balance_only, &sample, response,
                           sizeof response, &length, &control) == USB_DIAG_UNSUPPORTED);
    sample.work_state = 1u;
    assert(usb_diag_handle(start, sizeof start, &sample, response,
                           sizeof response, &length, &control) == USB_DIAG_UNSUPPORTED);
    assert(control.command == 0u);
    sample.work_state = 4u;
    sample.fault = 3u;
    sample.fault_pending = true;
    assert(usb_diag_handle(status, sizeof status, &sample, response,
                           sizeof response, &length, &control) == USB_DIAG_OK);
    assert(response[4] == 4u && response[5] == 0u && response[6] == 3u);
    assert(usb_diag_handle(start, sizeof start, &sample, response,
                           sizeof response, &length, &control) == USB_DIAG_UNSUPPORTED);
    assert(control.command == 0u);
    sample.fault_pending = false;
    assert(usb_diag_handle(start, sizeof start, &sample, response,
                           sizeof response, &length, &control) == USB_DIAG_CONTROL_REQUEST);
    const uint8_t stop[] = {0x0fu, 3u, 0xfeu, 1u, 0xffu};
    assert(usb_diag_handle(stop, sizeof stop, &sample, response,
                           sizeof response, &length, &control) ==
           USB_DIAG_CONTROL_REQUEST);
    assert(control.command == 0xfeu && length == 6u && response[4] == 1u);

    sample.bench.reason = 78u;
    sample.bench.input_mv = 15600u;
    sample.bench.charge_available = true;
    const uint8_t bench[] = {0x0fu, 3u, 0x71u, 1u, 0x72u};
    assert(usb_diag_handle(bench, sizeof bench, &sample, response,
                           sizeof response, &length, &control) == USB_DIAG_OK);
    assert(control.command == 0u && length == 31u && response[6] == 78u);
    assert(response[15] == 0xf0u && response[16] == 0x3cu && response[29] == 1u);
    sample.bench.adc_current_raw[2] = 1532u;
    const uint8_t source[] = {0x0fu, 3u, 0x71u, 2u, 0x73u};
    assert(usb_diag_handle(source, sizeof source, &sample, response,
                           sizeof response, &length, &control) == USB_DIAG_OK);
    assert(length == 23u && response[4] == 2u &&
           response[20] == 0xfcu && response[21] == 0x05u);

    sample.input_mv = 15624u;
    sample.bench.idle_zero = true;
    sample.bench.idle_output_mv = 234u;
    const uint8_t idle[] = {0x0fu, 3u, 0x71u, 3u, 0x74u};
    assert(usb_diag_handle(idle, sizeof idle, &sample, response,
                           sizeof response, &length, &control) == USB_DIAG_OK);
    assert(control.command == 0u && length == 11u && response[4] == 3u &&
           response[5] == 1u && response[6] == 0x08u && response[7] == 0x3du &&
           response[8] == 234u && response[9] == 0u);
    sample.bench.idle_zero = false;
    assert(usb_diag_handle(idle, sizeof idle, &sample, response,
                           sizeof response, &length, &control) == USB_DIAG_OK);
    assert(response[5] == 0u && response[8] == 0u && response[9] == 0u);

    sample.bench.lcd_dma_state = 1u;
    sample.bench.lcd_dma_bytes = 40960u;
    const uint8_t lcd[] = {0x0fu, 3u, 0x71u, 5u, 0x76u};
    assert(usb_diag_handle(lcd, sizeof lcd, &sample, response,
                           sizeof response, &length, &control) == USB_DIAG_OK);
    assert(control.command == 0u && length == 11u && response[4] == 5u &&
           response[5] == 1u && response[6] == 0u && response[7] == 0xA0u);
}

static void discharge_trace_readback(void)
{
    static UsbDischargeTraceSample samples[USB_DISCHARGE_TRACE_CAPACITY];
    samples[1].input_mv = 15624u;
    samples[1].current_ma = -100;
    samples[1].phase = 4u;
    samples[1].adc_ms = 1u;
    UsbDiagSnapshot snapshot = {
        .discharge_trace = samples,
        .discharge_trace_total = USB_DISCHARGE_TRACE_CAPACITY + 1u
    };
    uint8_t response[USB_DIAG_FRAME_MAX];
    size_t length;
    UsbDiagControl control;
    const uint8_t request[] = {0x0fu, 4u, 0x72u, 0u, 0u, 0x72u};
    assert(usb_diag_handle(request, sizeof request, &snapshot, response,
                           sizeof response, &length, &control) == USB_DIAG_OK);
    assert(length == 29u && control.command == 0u && response[6] == 0x80u &&
           response[7] == 1u && response[8] == 1u && response[16] == 0x08u &&
           response[17] == 0x3du && response[22] == 0x9cu && response[23] == 0xffu &&
           response[26] == 4u && response[27] == 1u);
    const uint8_t charge[] = {0x0fu, 4u, 0x73u, 0u, 0u, 0x73u};
    assert(usb_diag_handle(charge, sizeof charge, &snapshot, response,
                           sizeof response, &length, &control) == USB_DIAG_OK);
    assert(length == 13u && response[6] == 0u);
    snapshot.trace_charge = true;
    assert(usb_diag_handle(charge, sizeof charge, &snapshot, response,
                           sizeof response, &length, &control) == USB_DIAG_OK);
    assert(length == 29u && response[2] == 0x73u);
    snapshot.trace_charge = false;
    snapshot.work_state = 1u;
    assert(usb_diag_handle(request, sizeof request, &snapshot, response,
                           sizeof response, &length, &control) == USB_DIAG_UNSUPPORTED);
    snapshot.work_state = 2u;
    snapshot.discharge_trace_total = 0u;
    assert(usb_diag_handle(request, sizeof request, &snapshot, response,
                           sizeof response, &length, &control) == USB_DIAG_OK);
    assert(length == 13u && response[6] == 0u && response[7] == 0u);
}

static void balance_trace_readback(void)
{
    static const UsbBalanceTraceSample samples[USB_BALANCE_TRACE_CAPACITY] = {
        [1] = {.cell_mv = {3300u, 3710u}, .average_ma = 270u,
               .pulse_mask = 2u, .selected_mask = 2u,
               .pulse_ms = 25u, .cycle_ms = 46u, .adc_ms = 15u}
    };
    UsbDiagSnapshot snapshot = {
        .balance_trace = samples,
        .balance_trace_total = USB_BALANCE_TRACE_CAPACITY + 1u
    };
    const uint8_t request[] = {0x0fu, 4u, 0x7bu, 0u, 0u, 0x7bu};
    uint8_t response[32];
    size_t length;
    assert(usb_diag_handle(request, sizeof request, &snapshot, response,
                           sizeof response, &length, NULL) == USB_DIAG_OK);
    assert(length == sizeof response && response[2] == 0x7bu);
    const uint8_t expected[] = {
        1u, 0u, 0u, 0u, 1u, 1u, 0u, 0u, 0u,
        0xe4u, 0x0cu, 0x7eu, 0x0eu, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u,
        0x0eu, 1u, 2u, 2u, 25u, 46u, 15u
    };
    assert(memcmp(response + 3u, expected, sizeof expected) == 0);
    snapshot.work_state = 1u;
    assert(usb_diag_handle(request, sizeof request, &snapshot, response,
                           sizeof response, &length, NULL) == USB_DIAG_UNSUPPORTED);
}

static size_t log_reply(const UsbDiagSnapshot *snapshot, uint8_t command,
                        uint32_t id, uint32_t index, uint8_t reply[32])
{
    uint8_t request[13] = {0x0fu, 3u, command, 1u};
    if (command != USB_DIAG_COMMAND_LOG_STATUS) {
        request[1] = command == USB_DIAG_COMMAND_LOG_DETAIL ? 8u : 11u;
        for (unsigned i = 0u; i < 4u; ++i) {
            request[4u + i] = (uint8_t)(id >> (8u * i));
            request[8u + i] = (uint8_t)(index >> (8u * i));
        }
    }
    const size_t last = request[1] + 1u;
    uint8_t checksum = 0u;
    for (size_t i = 2u; i < last; ++i) checksum = (uint8_t)(checksum + request[i]);
    request[last] = checksum;
    size_t length = 0u;
    UsbDiagControl control = {.command = USB_DIAG_COMMAND_START};
    assert(usb_diag_handle(request, last + 1u, snapshot, reply, 32u,
                           &length, &control) == USB_DIAG_OK);
    assert(control.command == 0u);
    assert(reply[0] == 0x0fu && reply[1] + 2u == length &&
           reply[2] == command && reply[3] == 1u && reply[4] == 1u);
    checksum = 0u;
    for (size_t i = 2u; i < length - 1u; ++i)
        checksum = (uint8_t)(checksum + reply[i]);
    assert(reply[length - 1u] == checksum);
    return length;
}

static void battery_log_session(void)
{
    BatteryLog log = {0};
    UsbDiagSnapshot snapshot = {.battery_log = &log, .work_state = 1u};
    uint8_t reply[32];
    assert(log_reply(&snapshot, USB_DIAG_COMMAND_LOG_STATUS, 0u, 0u, reply) == 32u);
    assert(reply[5] == BATTERY_LOG_EMPTY);
    const BatteryLogConfig config = {
        .chemistry = BATTERY_CHEM_LIION, .cells = 1u, .mode = PROGRAM_MODE_DISCHARGE,
        .target_mv = 3200, .discharge_target_mv = 3200u, .discharge_ma = 500u
    };
    battery_log_begin(&log, &config, 50u);
    log.before = (BatterySample){.pack_valid = true, .pack_mv = 4050u,
        .cell_valid_mask = 1u, .cell_mv = {4054u}};
    log.ir = (BatteryLogIr){.valid = true, .pack_mohm = 31u,
        .reference_mv = 4050u, .cell_mask = 1u, .cell_mohm = {31u}};
    const BatteryLogPoint point = {
        .input_mv = 15600u, .pack_mv = 4000u, .target_ma = 500u, .output_ma = -500,
        .device_temp_decic = 310, .temp_valid = true, .cell_mv = {4000u},
        .cell_mask = 1u, .phase = BATTERY_LOG_PHASE_DISCHARGE, .limit = 1u
    };
    for (uint32_t t = 100u; t <= 5100u; t += 10u)
        battery_log_record(&log, &point, t, 1u, 0u, (t - 100u) / 2000u);
    assert(log.total_points == 6u && battery_log_first_point(&log) == 2u);
    assert(log_reply(&snapshot, USB_DIAG_COMMAND_LOG_STATUS, 0u, 0u, reply) == 32u);
    assert(reply[5] == BATTERY_LOG_ACTIVE && reply[7] == BATTERY_CHEM_LIION &&
           reply[11] == 1u && reply[23] == 6u);
    assert(log_reply(&snapshot, USB_DIAG_COMMAND_LOG_POINT, 1u, 1u, reply) == 15u);
    assert(reply[5] == 3u); /* Overwritten. */
    assert(log_reply(&snapshot, USB_DIAG_COMMAND_LOG_POINT, 1u, 6u, reply) == 15u);
    assert(reply[5] == 4u); /* Future sequence. */
    assert(log_reply(&snapshot, USB_DIAG_COMMAND_LOG_POINT, 1u, 5u, reply) == 32u);
    assert(reply[5] == 0u && reply[22] == 0x0cu && reply[23] == 0xfeu &&
           reply[29] == BATTERY_LOG_PHASE_DISCHARGE && reply[30] == 1u);
    assert(log_reply(&snapshot, USB_DIAG_COMMAND_LOG_CELLS, 1u, 5u, reply) == 32u);
    assert(reply[14] == 1u && reply[15] == 0xa0u && reply[16] == 0x0fu &&
           reply[29] == 2u);

    battery_log_record(&log, &point, 5410u, 1u, 0u, 2u);
    assert(log.discharged_mwh == 2u && log.discharge_mw_ms == 2800000u);
    battery_log_finish(&log, BATTERY_LOG_FAULT, 3u, 5420u, 0u, 3u);
    assert(log.total_points == 7u && log.discharged_mah == 3u);
    assert(log_reply(&snapshot, USB_DIAG_COMMAND_LOG_STATUS, 0u, 0u, reply) == 32u);
    assert(reply[5] == BATTERY_LOG_FAULT && reply[6] == 3u);
    assert(log_reply(&snapshot, USB_DIAG_COMMAND_LOG_DETAIL, 1u, 0u, reply) == 32u);
    assert(reply[15] == 3u && reply[23] == 2u && reply[29] == 0xf4u);
    assert(log_reply(&snapshot, USB_DIAG_COMMAND_LOG_DETAIL, 1u, 1u, reply) == 28u);
    assert(reply[11] == 1u && reply[12] == 1u && reply[13] == 0xd2u);
    assert(log_reply(&snapshot, USB_DIAG_COMMAND_LOG_DETAIL, 1u, 2u, reply) == 32u);
    assert(reply[27] == 0xf0u && reply[28] == 0x14u); /* 5360 ms. */
    assert(log_reply(&snapshot, USB_DIAG_COMMAND_LOG_DETAIL, 1u, 3u, reply) == 29u);
    assert(reply[11] == 1u && reply[12] == 31u && reply[16] == 31u);

    battery_log_begin(&log, &config, 6000u);
    assert(log.id == 2u && log.total_points == 0u && !log.ir.valid);
    assert(log_reply(&snapshot, USB_DIAG_COMMAND_LOG_CELLS, 1u, 5u, reply) == 15u);
    assert(reply[5] == 2u);
    battery_log_finish(&log, BATTERY_LOG_REJECTED, 4u, 6001u, 0u, 0u);
    assert(log_reply(&snapshot, USB_DIAG_COMMAND_LOG_DETAIL, 2u, 2u, reply) == 12u);
    assert(reply[5] == 4u);
}

static void battery_log_charge_and_discharge(void)
{
    BatteryLog log = {0};
    const BatteryLogConfig config = {.mode = PROGRAM_MODE_STORAGE};
    battery_log_begin(&log, &config, UINT32_MAX - 500u);
    BatteryLogPoint sample = {
        .pack_mv = 4000u, .output_ma = 1000, .phase = BATTERY_LOG_PHASE_CHARGE
    };
    for (uint32_t t = 0; t <= 900u; t += 10u)
        battery_log_record(&log, &sample, log.started_ms + t, 1u, 2u, 0u);
    assert(log.charged_mwh == 1u && log.discharged_mwh == 0u);
    sample.output_ma = -1000;
    sample.phase = BATTERY_LOG_PHASE_DISCHARGE;
    for (uint32_t t = 910u; t <= 1810u; t += 10u)
        battery_log_record(&log, &sample, log.started_ms + t, 1u, 2u, 1u);
    assert(log.charged_mwh == 1u && log.discharged_mwh == 1u &&
           log.charge_mw_ms == 0u && log.discharge_mw_ms == 0u);
    assert(log.elapsed_ms == 1810u && log.charged_mah == 2u && log.discharged_mah == 1u);
}

static void adc_benchmark_protocol(void)
{
    const uint8_t start[] = {0x0fu, 3u, 0x78u, 1u, 0x79u};
    const uint8_t read[] = {0x0fu, 3u, 0x71u, 6u, 0x77u};
    const uint8_t read_ranks[] = {0x0fu, 3u, 0x71u, 10u, 0x7bu};
    ControlAdcBenchmark captured = {
        .sequence = 7u, .result = ADC_BENCHMARK_OK,
        .polling_cycles = 1000000u, .dma_cycles = 900000u, .max_raw_difference = 2u,
        .polling_raw = {[15] = 0x0123u}, .dma_raw = {[15] = 0x0125u}
    };
    UsbDiagSnapshot snapshot = {
        .bench = {.adc_benchmark = &captured, .adc_samples = &captured}, .work_state = 2u
    };
    UsbDiagControl control;
    uint8_t response[32];
    size_t length = 0u;
    assert(usb_diag_handle(start, sizeof start, &snapshot, response,
                           sizeof response, &length, &control) == USB_DIAG_CONTROL_REQUEST);
    assert(control.command == 0x78u && length == 0u);
    snapshot.work_state = 1u;
    assert(usb_diag_handle(start, sizeof start, &snapshot, response,
                           sizeof response, &length, &control) == USB_DIAG_UNSUPPORTED);
    assert(control.command == 0u);
    assert(usb_diag_handle(read, sizeof read, &snapshot, response,
                           sizeof response, &length, &control) == USB_DIAG_OK);
    assert(length == 18u && response[5] == 7u && response[6] == ADC_BENCHMARK_OK &&
           response[7] == 0x40u && response[11] == 0xa0u && response[15] == 2u);
    assert(usb_diag_handle(read_ranks, sizeof read_ranks, &snapshot, response,
                           sizeof response, &length, &control) == USB_DIAG_UNSUPPORTED);
    snapshot.work_state = 2u;
    assert(usb_diag_handle(read_ranks, sizeof read_ranks, &snapshot, response,
                           sizeof response, &length, &control) == USB_DIAG_OK);
    assert(length == 30u && response[7] == 15u && response[8] == 5u &&
           response[9] == 0x23u && response[10] == 1u && response[11] == 0x25u &&
           response[12] == 1u);
    captured.result = ADC_TRACE_ACTIVE_DMA;
    assert(usb_diag_handle(read_ranks, sizeof read_ranks, &snapshot, response,
                           sizeof response, &length, &control) == USB_DIAG_OK);
    assert(response[9] == 0xffu && response[10] == 0xffu && response[11] == 0x25u);
}

static void resistance_protocol(void)
{
    const uint8_t request[] = {0x0fu, 3u, 0x79u, 1u, 0x7au};
    const uint8_t trigger[] = {0x0fu, 4u, 0x79u, 1u, 1u, 0x7bu};
    UsbDiagSnapshot snapshot = {.resistance_ready = true,
                                .resistance_sequence = 0x0123u,
                                .cell_ir_valid_mask = 5u,
                                .cell_ir_mohm = {93u, 99u, 300u}};
    UsbDiagControl control;
    uint8_t response[64];
    size_t length = 0u;
    assert(usb_diag_handle(request, sizeof request, &snapshot, response,
                           sizeof response, &length, &control) == USB_DIAG_OK);
    assert(length == 23u && !control.command && response[4] == 1u);
    assert(response[5] == 0x23u && response[6] == 1u && response[9] == 5u);
    assert(response[10] == 93u && response[12] == 0u &&
           response[14] == 44u && response[15] == 1u);

    assert(usb_diag_handle(trigger, sizeof trigger, &snapshot, response,
                           sizeof response, &length, &control) == USB_DIAG_CONTROL_REQUEST);
    assert(control.command == USB_DIAG_COMMAND_RESISTANCE && response[4] == 5u);

    snapshot.resistance_ready = false;
    snapshot.resistance_measuring = true;
    assert(usb_diag_handle(trigger, sizeof trigger, &snapshot, response,
                           sizeof response, &length, &control) == USB_DIAG_OK);
    assert(!control.command && response[4] == 2u);
}

static void program_options_protocol(void)
{
    UsbDiagSnapshot snapshot = {.dc_selected = true, .dc_start_ready = true,
                                .cycle_count = 3u, .cycle_rest_min = 20u,
                                .dc_voltage_mv = 12000u, .dc_current_ma = 1300u};
    UsbDiagControl control;
    uint8_t response[64];
    size_t length = 0u;
    const uint8_t query[] = {0x0f, 3u, 0x7a, 1u, 0x7b};
    const uint8_t dc[] = {0x0f, 8u, 0x7a, 1u, 1u, 0x13, 0x88, 3u, 0xe8, 2u};
    assert(usb_diag_handle(query, sizeof query, &snapshot, response,
                           sizeof response, &length, &control) == USB_DIAG_OK);
    const uint8_t fields[] = {1u, 1u, 3u, 20u, 0x2e, 0xe0, 5u, 0x14};
    assert(length == 12u && memcmp(response + 3, fields, sizeof fields) == 0);
    assert(usb_diag_handle(dc, sizeof dc, &snapshot, response,
                           sizeof response, &length, &control) == USB_DIAG_CONTROL_REQUEST);
    assert(control.command == USB_DIAG_COMMAND_PROGRAM_OPTIONS &&
           control.target_mv == 5000u && control.current_ma == 1000u);
    snapshot.dc_start_ready = false;
    assert(usb_diag_handle(dc, sizeof dc, &snapshot, response,
                           sizeof response, &length, &control) == USB_DIAG_OK);
    assert(length == 6u && response[4] == 1u && control.command == 0u);

    uint8_t cycle[] = {0x0f, 18u, 5u, 1u, 4u, 6u, 4u, 5u, 4u,
                       3u, 132u, 0u, 6u, 3u, 20u, 0u, 0u, 1u, 0u, 0u};
    for (unsigned i = 2u; i < sizeof cycle - 1u; ++i)
        cycle[sizeof cycle - 1u] += cycle[i];
    assert(usb_diag_handle(cycle, sizeof cycle, &snapshot, response,
                           sizeof response, &length, &control) == USB_DIAG_CONTROL_REQUEST);
    assert(control.mode == PROGRAM_MODE_CYCLE_CD && control.cycle_count == 3u &&
           control.cycle_rest_min == 20u && control.cycle_discharge_target_mv == 900u &&
           control.switch_from_dc);
}

int main(void)
{
    identity_and_snapshot();
    reject_commands_and_bad_frames();
    queued_dispatch();
    charger_master_requests();
    discharge_trace_readback();
    balance_trace_readback();
    battery_log_session();
    battery_log_charge_and_discharge();
    adc_benchmark_protocol();
    resistance_protocol();
    program_options_protocol();
    return 0;
}
