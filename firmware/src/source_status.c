#include "source_status.h"

#include <stddef.h>

enum {
    PD_READ_MAX_MS = 20u,
    PD_REPORT_MAX_AGE_MS = 400u,
    DC_VOLTAGE_MAX_AGE_MS = 10u
};

static void zero_bytes(void *target, size_t length)
{
    volatile uint8_t *bytes = (volatile uint8_t *)target;
    for (size_t i = 0u; i < length; ++i) bytes[i] = 0u;
}

static SourceStatusError clear(SourceStatus *status, SourceStatusError error)
{
    if (status) {
        zero_bytes(status, sizeof(*status));
        status->error = error;
        status->telemetry_only = true;
    }
    return error;
}

SourceStatusError source_status_poll_pd(const SourceStatusPdPort *port,
                                        SourceStatus *status)
{
    if (!status) return SOURCE_STATUS_BAD_ARGUMENT;
    clear(status, SOURCE_STATUS_BAD_ARGUMENT);
    if (!port || !port->now_ms || !port->read_register)
        return SOURCE_STATUS_BAD_ARGUMENT;
    uint8_t bytes[INPUT_PD_STATUS_BYTES];
    zero_bytes(bytes, sizeof(bytes));
    uint32_t began = port->now_ms(port->context);
    bool read_ok = port->read_register(port->context,
                                      INPUT_PD_I2C_ADDRESS_7BIT,
                                      INPUT_PD_STATUS_REGISTER,
                                      bytes, sizeof bytes);
    uint32_t ended = port->now_ms(port->context);
    if ((uint32_t)(ended - began) > PD_READ_MAX_MS)
        return clear(status, SOURCE_STATUS_SLOW_READ);
    if (!read_ok) return clear(status, SOURCE_STATUS_IO_ERROR);
    InputLimits limits;
    if (!input_limits_pd_parse(bytes, sizeof bytes, &limits))
        return clear(status, SOURCE_STATUS_NO_CONTRACT);
    status->kind = SOURCE_STATUS_PD_CONTRACT;
    status->error = SOURCE_STATUS_OK;
    status->limits = limits;
    status->sampled_at_ms = began;
    return SOURCE_STATUS_OK;
}

SourceStatusError source_status_dc_estimate(
    uint16_t setting_w, bool dc_input_path_verified,
    bool voltage_valid, uint16_t input_voltage_mv,
    uint32_t voltage_sampled_at_ms, uint32_t now_ms,
    SourceStatus *status)
{
    if (!status) return SOURCE_STATUS_BAD_ARGUMENT;
    clear(status, SOURCE_STATUS_BAD_ARGUMENT);
    if (!dc_input_path_verified)
        return clear(status, SOURCE_STATUS_UNVERIFIED_DC_PATH);
    if (!voltage_valid ||
        (uint32_t)(now_ms - voltage_sampled_at_ms) >
            DC_VOLTAGE_MAX_AGE_MS)
        return clear(status, SOURCE_STATUS_STALE_INPUT);
    /* Reject input above the 28 V DC rating. */
    if (input_voltage_mv > 28000u)
        return clear(status, SOURCE_STATUS_BAD_ARGUMENT);
    InputLimits limits;
    if (!input_limits_dc_calculate(setting_w, voltage_valid,
                                   input_voltage_mv, &limits))
        return clear(status, SOURCE_STATUS_BAD_ARGUMENT);
    status->kind = SOURCE_STATUS_DC_ESTIMATE;
    status->error = SOURCE_STATUS_OK;
    status->limits = limits;
    status->sampled_at_ms = voltage_sampled_at_ms;
    return SOURCE_STATUS_OK;
}

bool source_status_is_fresh(const SourceStatus *status, uint32_t now_ms)
{
    if (!status || status->error != SOURCE_STATUS_OK ||
        status->kind == SOURCE_STATUS_NONE ||
        !status->telemetry_only) return false;
    uint32_t age = now_ms - status->sampled_at_ms;
    if (status->kind == SOURCE_STATUS_PD_CONTRACT)
        return age <= PD_REPORT_MAX_AGE_MS;
    if (status->kind == SOURCE_STATUS_DC_ESTIMATE)
        return age <= DC_VOLTAGE_MAX_AGE_MS;
    return false;
}
