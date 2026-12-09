#ifndef PD_STATUS_PORT_H
#define PD_STATUS_PORT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "source_status.h"

/* I2C0 for the PD sink on PB8 (SCL) and PB9 (SDA). Status reads leave
 * the negotiated configuration unchanged. */
typedef enum {
    PD_STATUS_PORT_OK,
    PD_STATUS_PORT_BAD_ARGUMENT,
    PD_STATUS_PORT_CLOCK_UNAVAILABLE,
    PD_STATUS_PORT_BUS_STUCK,
    PD_STATUS_PORT_NACK,
    PD_STATUS_PORT_TIMEOUT,
    PD_STATUS_PORT_BUS_ERROR
} PdStatusPortError;

typedef struct {
    uint32_t timeout_cycles;
    uint32_t read_started;
    PdStatusPortError error;
    uint8_t apb1_mhz;
    uint8_t read_phase, read_count;
    bool read_receiving;
    uint8_t status_bytes[INPUT_PD_STATUS_BYTES];
} PdStatusBus;

/* Configure I2C0 at 100 kHz with an already running DWT cycle counter and
 * a verified 8- or 72-MHz CPU clock. Does not configure the PD sink. */
bool pd_status_bus_init_device(PdStatusBus *bus, uint16_t cycles_per_us);

/* Compatible with SourceStatusPdPort.read_register. Deliberately rejects
 * every address, register and length except 0x21/0x00/33. At most 20 ms of
 * bus time is allowed. The destination is zeroed on failure. */
bool pd_status_port_read_register(void *context, uint8_t address_7bit,
                                   uint8_t reg, uint8_t *buffer,
                                   size_t length);

/* Advance the same read by one bus event. The caller can run the control
 * loop while the peripheral transfers or waits for a reply. */
SourceStatusPdRead pd_status_port_read_step(void *context, uint8_t buffer[INPUT_PD_STATUS_BYTES]);
void pd_status_port_cancel_read(void *context);

/* Initialize the PD sink using the supported register and length pairs. Call
 * after the clock and bus are ready. The MCU's USB peripheral is initialized
 * separately. */
bool pd_status_port_write_sink_register(void *context, uint8_t address_7bit,
                                         uint8_t reg, const uint8_t *buffer,
                                         size_t length);
bool pd_status_port_configure_sink(
    void *context,
    bool (*write_register)(void *context, uint8_t address_7bit,
                           uint8_t reg, const uint8_t *buffer,
                           size_t length));

#endif
