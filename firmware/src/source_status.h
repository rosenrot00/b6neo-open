#ifndef SOURCE_STATUS_H
#define SOURCE_STATUS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "input_limits.h"

/* Negotiated source capabilities are polled about every 300 ms. The contract
 * is a power budget, separate from the measured input voltage and current. */
typedef enum {
    SOURCE_STATUS_NONE,
    SOURCE_STATUS_PD_CONTRACT,
    SOURCE_STATUS_DC_ESTIMATE
} SourceStatusKind;

typedef enum {
    SOURCE_STATUS_OK,
    SOURCE_STATUS_BAD_ARGUMENT,
    SOURCE_STATUS_IO_ERROR,
    SOURCE_STATUS_SLOW_READ,
    SOURCE_STATUS_NO_CONTRACT,
    SOURCE_STATUS_STALE_INPUT,
    SOURCE_STATUS_UNVERIFIED_DC_PATH
} SourceStatusError;

typedef struct {
    SourceStatusKind kind;
    SourceStatusError error;
    InputLimits limits;
    uint32_t sampled_at_ms;  /* Before the I2C read or ADC conversion. */
    bool telemetry_only;     /* Always true in this implementation. */
} SourceStatus;

typedef enum {
    SOURCE_PD_READ_PENDING,
    SOURCE_PD_READ_READY,
    SOURCE_PD_READ_FAILED
} SourceStatusPdRead;

/* Read 33 bytes from register 0 with a repeated start. The callback can set
 * the register pointer but must not write configuration registers. */
typedef struct {
    void *context;
    uint32_t (*now_ms)(void *context);
    bool (*read_register)(void *context, uint8_t address_7bit,
                          uint8_t reg, uint8_t *buffer, size_t length);
    SourceStatusPdRead (*read_step)(void *context, uint8_t buffer[INPUT_PD_STATUS_BYTES]);
    void (*cancel_read)(void *context);
} SourceStatusPdPort;

typedef struct {
    uint32_t started_ms;
    bool reading;
} SourceStatusPdRefresh;

/* A failed poll erases the previous report. A read longer than 20 ms is
 * rejected; it cannot safely serve a 10-ms control loop. No I2C transaction
 * is attempted before the caller supplies an explicit read-only transport. */
SourceStatusError source_status_poll_pd(const SourceStatusPdPort *port,
                                        SourceStatus *status);

/* Refresh the current contract without waiting for the bus. Failure or
 * a change of voltage requires the consumer to stop and reselect its input. */
bool source_status_refresh_pd(const SourceStatusPdPort *port, SourceStatusPdRefresh *refresh,
                              SourceStatus *status, uint32_t now_ms);
void source_status_cancel_pd(const SourceStatusPdPort *port, SourceStatusPdRefresh *refresh);

/* Estimate the DC power budget from its configured ceiling and measured
 * voltage. The caller validates the selected input path. */
SourceStatusError source_status_dc_estimate(
    uint16_t setting_w, bool dc_input_path_verified,
    bool voltage_valid, uint16_t input_voltage_mv,
    uint32_t voltage_sampled_at_ms, uint32_t now_ms,
    SourceStatus *status);

/* Consumers must check age at each use, including between 300-ms polls.
 * PD reports expire after 400 ms; a DC estimate expires after 10 ms. */
bool source_status_is_fresh(const SourceStatus *status, uint32_t now_ms);

#endif
