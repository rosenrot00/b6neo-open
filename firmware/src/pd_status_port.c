#include "pd_status_port.h"

enum {
    RCU_CFG0 = 0x40021004u,
    RCU_APB1RST = 0x40021010u,
    RCU_APB2EN = 0x40021018u,
    RCU_APB1EN = 0x4002101Cu,
    AFIO_PCF0 = 0x40010004u,
    GPIOB_CTL1 = 0x40010C04u,
    GPIOB_ISTAT = 0x40010C08u,
    GPIOB_BOP = 0x40010C10u,
    I2C_GPIOB_MASK = (1u << 8u) | (1u << 9u),
    I2C0_REMAP = 1u << 1u,
    SWJ_MASK = 7u << 24u,
    SWD_ONLY = 2u << 24u,
    I2C0_CLOCK = 1u << 21u,

    I2C_CTL0 = 0x40005400u,
    I2C_CTL1 = 0x40005404u,
    I2C_DATA = 0x40005410u,
    I2C_STAT0 = 0x40005414u,
    I2C_STAT1 = 0x40005418u,
    I2C_CKCFG = 0x4000541Cu,
    I2C_RT = 0x40005420u,
    I2C_ENABLE = 1u,
    I2C_START = 1u << 8u,
    I2C_STOP = 1u << 9u,
    I2C_ACK = 1u << 10u,
    START_SENT = 1u << 0u,
    ADDRESS_SENT = 1u << 1u,
    BYTE_COMPLETE = 1u << 2u,
    RECEIVE_READY = 1u << 6u,
    SEND_READY = 1u << 7u,
    BUS_ERROR = 1u << 8u,
    LOST_ARBITRATION = 1u << 9u,
    ACK_ERROR = 1u << 10u,
    OVERRUN = 1u << 11u,
    TRANSFER_ERRORS = BUS_ERROR | LOST_ARBITRATION | ACK_ERROR | OVERRUN,
    BUS_MASTER = 1u << 0u,
    BUS_BUSY = 1u << 1u,
    BUS_LIMIT_US = 20000u,
    POLL_LIMIT = 200000u
};

enum {
    READ_IDLE, READ_WAIT_IDLE, READ_START, READ_ADDRESS, READ_REGISTER,
    READ_RESTART, READ_RECEIVE, READ_STOP, READ_NACK_STOP
};

#define DEMCR UINT32_C(0xE000EDFC)
#define DWT_CTRL UINT32_C(0xE0001000)
#define DWT_CYCCNT UINT32_C(0xE0001004)

#ifdef PD_STATUS_PORT_TEST
extern uint32_t pd_status_test_read(uint32_t address);
extern void pd_status_test_write(uint32_t address, uint32_t value);
#define read32 pd_status_test_read
#define write32 pd_status_test_write
#else
static inline uint32_t read32(uint32_t address)
{ return *(volatile const uint32_t *)(uintptr_t)address; }

static inline void write32(uint32_t address, uint32_t value)
{ *(volatile uint32_t *)(uintptr_t)address = value; }
#endif

static void configure_controller(unsigned apb1_mhz)
{
    const uint32_t reset = read32(RCU_APB1RST);
    write32(RCU_APB1RST, reset | I2C0_CLOCK);
    (void)read32(RCU_APB1RST);
    write32(RCU_APB1RST, reset & ~I2C0_CLOCK);
    /* Standard mode at 100 kHz. Preserve DMA0 channel 5 for the LCD. */
    write32(I2C_CTL1, apb1_mhz);
    write32(I2C_CKCFG, apb1_mhz * 5u);
    write32(I2C_RT, apb1_mhz + 1u);
}

bool pd_status_bus_init_device(PdStatusBus *bus, uint16_t cycles_per_us)
{
    if (!bus) return false;
    *bus = (PdStatusBus){.error = PD_STATUS_PORT_BAD_ARGUMENT};
    if (cycles_per_us != 8u && cycles_per_us != 72u) return false;
    bus->error = PD_STATUS_PORT_CLOCK_UNAVAILABLE;
    if (!(read32(DEMCR) & (1u << 24u)) || !(read32(DWT_CTRL) & 1u))
        return false;
    const uint32_t before = read32(DWT_CYCCNT);
    if (read32(DWT_CYCCNT) == before) return false;

    const unsigned apb_div = (read32(RCU_CFG0) >> 8u) & 7u;
    const unsigned apb1_mhz = cycles_per_us >> (apb_div < 4u ? 0u : apb_div - 3u);
    if (apb1_mhz < 2u || apb1_mhz > 36u) return false;
    write32(RCU_APB2EN, read32(RCU_APB2EN) | (1u << 0u) | (1u << 3u));
    (void)read32(RCU_APB2EN);
    write32(RCU_APB1EN, read32(RCU_APB1EN) | I2C0_CLOCK);
    (void)read32(RCU_APB1EN);
    configure_controller(apb1_mhz);

    /* PB8 is SCL and PB9 is SDA. PB6/PB7 serve the backlight and fan. */
    write32(GPIOB_BOP, I2C_GPIOB_MASK);
    /* SWJ is write-only. Keep the LCD and USB GPIOs released from JTAG. */
    write32(AFIO_PCF0, (read32(AFIO_PCF0) & ~SWJ_MASK) | SWD_ONLY | I2C0_REMAP);
    write32(GPIOB_CTL1, (read32(GPIOB_CTL1) & ~0xFFu) | 0xEEu);
    write32(I2C_CTL0, I2C_ENABLE);
    bus->apb1_mhz = (uint8_t)apb1_mhz;
    bus->timeout_cycles = BUS_LIMIT_US * cycles_per_us;
    bus->error = PD_STATUS_PORT_OK;
    return true;
}

static bool deadline_reached(const PdStatusBus *bus, uint32_t began)
{
    return (uint32_t)(read32(DWT_CYCCNT) - began) >= bus->timeout_cycles;
}

static bool transfer_status_ok(PdStatusBus *bus, uint32_t status)
{
    if (!(status & TRANSFER_ERRORS)) return true;
    bus->error = (status & (TRANSFER_ERRORS & ~ACK_ERROR)) ?
        PD_STATUS_PORT_BUS_ERROR : PD_STATUS_PORT_NACK;
    return false;
}

static bool wait_event(PdStatusBus *bus, uint32_t began, uint32_t wanted)
{
    for (unsigned poll = 0u; poll < POLL_LIMIT; ++poll) {
        if (deadline_reached(bus, began)) break;
        const uint32_t status = read32(I2C_STAT0);
        if (!transfer_status_ok(bus, status)) return false;
        if ((status & wanted) == wanted) return true;
    }
    bus->error = PD_STATUS_PORT_TIMEOUT;
    return false;
}

static bool bus_idle(void)
{
    return !(read32(I2C_STAT1) & BUS_BUSY) && !(read32(I2C_CTL0) & I2C_STOP);
}

static bool wait_idle(const PdStatusBus *bus, uint32_t began)
{
    for (unsigned poll = 0u; poll < POLL_LIMIT; ++poll) {
        if (deadline_reached(bus, began)) break;
        if (bus_idle()) return true;
    }
    return false;
}

static void reset_controller(const PdStatusBus *bus)
{
    configure_controller(bus->apb1_mhz);
    write32(I2C_CTL0, I2C_ENABLE);
}

static bool begin_transfer(PdStatusBus *bus, uint32_t began)
{
    if ((read32(GPIOB_ISTAT) & I2C_GPIOB_MASK) != I2C_GPIOB_MASK) {
        bus->error = PD_STATUS_PORT_BUS_STUCK;
        return false;
    }
    if (!wait_idle(bus, began)) {
        bus->error = PD_STATUS_PORT_BUS_STUCK;
        reset_controller(bus);
        return false;
    }
    bus->error = PD_STATUS_PORT_OK;
    return true;
}

static bool start_write_address(PdStatusBus *bus, uint32_t began, uint8_t address_7bit)
{
    write32(I2C_CTL0, I2C_ENABLE | I2C_START);
    if (!wait_event(bus, began, START_SENT)) return false;
    write32(I2C_DATA, (uint32_t)address_7bit << 1u);
    if (!wait_event(bus, began, ADDRESS_SENT)) return false;
    (void)read32(I2C_STAT1); /* Completes the status-read sequence for ADDSEND. */
    return true;
}

static bool send_byte(PdStatusBus *bus, uint32_t began, uint8_t byte)
{
    if (!wait_event(bus, began, SEND_READY)) return false;
    write32(I2C_DATA, byte);
    return true;
}

static void request_stop(void)
{
    if ((read32(I2C_STAT1) & BUS_MASTER) && !(read32(I2C_CTL0) & I2C_STOP))
        write32(I2C_CTL0, I2C_ENABLE | I2C_STOP);
}

static bool end_transfer(PdStatusBus *bus, uint32_t began, bool complete)
{
    if (complete) {
        if (wait_idle(bus, began)) {
            if (transfer_status_ok(bus, read32(I2C_STAT0))) return true;
        } else {
            bus->error = PD_STATUS_PORT_TIMEOUT;
        }
    }

    /* Request STOP only if this controller still owns the bus. A timed-out
     * or faulted transfer is never automatically replayed. */
    request_stop();
    if (bus->error == PD_STATUS_PORT_NACK) {
        write32(I2C_STAT0, 0u); /* Error flags clear on a write of zero. */
        if (wait_idle(bus, began)) return false;
    }
    reset_controller(bus);
    return false;
}

static void clear_status(uint8_t *buffer)
{
    for (size_t i = 0u; i < INPUT_PD_STATUS_BYTES; ++i) buffer[i] = 0u;
}

void pd_status_port_cancel_read(void *context)
{
    PdStatusBus *bus = context;
    if (!bus || bus->read_phase == READ_IDLE) return;
    request_stop();
    reset_controller(bus);
    bus->read_phase = READ_IDLE;
}

static void receive_byte(PdStatusBus *bus, uint32_t status)
{
    const unsigned index = bus->read_count;
    const bool last = index == INPUT_PD_STATUS_BYTES - 1u;
    /* BTC holds SCL before reading each of the first 32 bytes. Change ACK
     * and STOP at the two stretch points of the three-byte tail. */
    const uint32_t wanted = last ? RECEIVE_READY : BYTE_COMPLETE | RECEIVE_READY;
    if ((status & wanted) != wanted) return;
    if (index == INPUT_PD_STATUS_BYTES - 3u) write32(I2C_CTL0, I2C_ENABLE);
    if (index == INPUT_PD_STATUS_BYTES - 2u) write32(I2C_CTL0, I2C_ENABLE | I2C_STOP);
    bus->status_bytes[index] = (uint8_t)read32(I2C_DATA);
    ++bus->read_count;
    if (last) bus->read_phase = READ_STOP;
}

SourceStatusPdRead pd_status_port_read_step(void *context, uint8_t buffer[INPUT_PD_STATUS_BYTES])
{
    PdStatusBus *bus = context;
    if (!bus || !buffer || !bus->apb1_mhz) return SOURCE_PD_READ_FAILED;
    if (bus->read_phase == READ_IDLE) {
        if ((read32(GPIOB_ISTAT) & I2C_GPIOB_MASK) != I2C_GPIOB_MASK) {
            bus->error = PD_STATUS_PORT_BUS_STUCK;
            return SOURCE_PD_READ_FAILED;
        }
        bus->error = PD_STATUS_PORT_OK;
        bus->read_started = read32(DWT_CYCCNT);
        bus->read_count = 0u;
        bus->read_receiving = false;
        bus->read_phase = READ_WAIT_IDLE;
    }
    if (deadline_reached(bus, bus->read_started)) {
        if (bus->read_phase == READ_WAIT_IDLE) bus->error = PD_STATUS_PORT_BUS_STUCK;
        else if (bus->read_phase != READ_NACK_STOP) bus->error = PD_STATUS_PORT_TIMEOUT;
        pd_status_port_cancel_read(bus);
        return SOURCE_PD_READ_FAILED;
    }
    if (bus->read_phase == READ_WAIT_IDLE) {
        if (bus_idle()) {
            write32(I2C_CTL0, I2C_ENABLE | I2C_START);
            bus->read_phase = READ_START;
        }
        return SOURCE_PD_READ_PENDING;
    }
    if (bus->read_phase == READ_NACK_STOP) {
        if (!bus_idle()) return SOURCE_PD_READ_PENDING;
        bus->read_phase = READ_IDLE;
        return SOURCE_PD_READ_FAILED;
    }
    const uint32_t status = read32(I2C_STAT0);
    if (!transfer_status_ok(bus, status)) {
        if (bus->error == PD_STATUS_PORT_NACK) {
            request_stop();
            write32(I2C_STAT0, 0u);
            bus->read_phase = READ_NACK_STOP;
            return SOURCE_PD_READ_PENDING;
        }
        pd_status_port_cancel_read(bus);
        return SOURCE_PD_READ_FAILED;
    }
    switch (bus->read_phase) {
    case READ_START:
        if (status & START_SENT) {
            write32(I2C_DATA, (INPUT_PD_I2C_ADDRESS_7BIT << 1u) | bus->read_receiving);
            bus->read_phase = READ_ADDRESS;
        }
        break;
    case READ_ADDRESS:
        if (status & ADDRESS_SENT) {
            (void)read32(I2C_STAT1);
            bus->read_phase = bus->read_receiving ? READ_RECEIVE : READ_REGISTER;
        }
        break;
    case READ_REGISTER:
        if (status & SEND_READY) {
            write32(I2C_DATA, INPUT_PD_STATUS_REGISTER);
            bus->read_phase = READ_RESTART;
        }
        break;
    case READ_RESTART:
        if (status & BYTE_COMPLETE) {
            write32(I2C_CTL0, I2C_ENABLE | I2C_START | I2C_ACK);
            bus->read_receiving = true;
            bus->read_phase = READ_START;
        }
        break;
    case READ_RECEIVE:
        receive_byte(bus, status);
        break;
    case READ_STOP:
        if (bus_idle()) {
            for (size_t i = 0; i < INPUT_PD_STATUS_BYTES; ++i) buffer[i] = bus->status_bytes[i];
            bus->read_phase = READ_IDLE;
            return SOURCE_PD_READ_READY;
        }
        break;
    default:
        break;
    }
    return SOURCE_PD_READ_PENDING;
}

bool pd_status_port_read_register(void *context, uint8_t address_7bit,
                                  uint8_t reg, uint8_t *buffer, size_t length)
{
    PdStatusBus *bus = context;
    if (buffer && length == INPUT_PD_STATUS_BYTES) clear_status(buffer);
    if (!bus || bus->read_phase != READ_IDLE) return false;
    bus->error = PD_STATUS_PORT_BAD_ARGUMENT;
    if (!buffer || address_7bit != INPUT_PD_I2C_ADDRESS_7BIT ||
        reg != INPUT_PD_STATUS_REGISTER || length != INPUT_PD_STATUS_BYTES ||
        !bus->apb1_mhz) return false;

    for (unsigned poll = 0u; poll < POLL_LIMIT; ++poll) {
        const SourceStatusPdRead read = pd_status_port_read_step(bus, buffer);
        if (read != SOURCE_PD_READ_PENDING) return read == SOURCE_PD_READ_READY;
    }
    bus->error = PD_STATUS_PORT_TIMEOUT;
    pd_status_port_cancel_read(bus);
    return false;
}

bool pd_status_port_write_sink_register(void *context, uint8_t address_7bit,
                                         uint8_t reg, const uint8_t *buffer,
                                         size_t length)
{
    PdStatusBus *bus = context;
    if (!bus || bus->read_phase != READ_IDLE) return false;
    bus->error = PD_STATUS_PORT_BAD_ARGUMENT;
    if (!buffer || address_7bit != INPUT_PD_I2C_ADDRESS_7BIT || !bus->apb1_mhz ||
        !((reg == 0u && length == 12u) || (reg == 0x20u && length == 1u)))
        return false;

    const uint32_t began = read32(DWT_CYCCNT);
    if (!begin_transfer(bus, began)) return false;
    bool complete = start_write_address(bus, began, address_7bit) &&
                    send_byte(bus, began, reg);
    for (size_t i = 0u; complete && i < length; ++i)
        complete = send_byte(bus, began, buffer[i]);
    complete = complete && wait_event(bus, began, BYTE_COMPLETE);
    if (complete) write32(I2C_CTL0, I2C_ENABLE | I2C_STOP);
    return end_transfer(bus, began, complete);
}

bool pd_status_port_configure_sink(
    void *context,
    bool (*write_register)(void *context, uint8_t address_7bit,
                           uint8_t reg, const uint8_t *buffer,
                           size_t length))
{
    /* Sink capabilities and policy registers applied at startup. */
    static const uint8_t power_config[12] = {
        0x7Fu, 0x3Cu, 0x3Cu, 0x3Cu, 0x3Cu, 0x3Cu,
        0xC8u, 0x32u, 0x64u, 0xC8u, 0x32u, 0x64u
    };
    static const uint8_t control = 0x81u;
    if (!write_register) return false;
    return write_register(context, INPUT_PD_I2C_ADDRESS_7BIT, 0u,
                          power_config, sizeof(power_config)) &&
           write_register(context, INPUT_PD_I2C_ADDRESS_7BIT, 0x20u,
                          &control, 1u);
}
