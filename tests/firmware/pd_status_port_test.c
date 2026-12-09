#include "pd_status_port.h"
#include "source_status.h"

#include <assert.h>
#include <stdio.h>

enum {
    RCU_CFG0 = 0x40021004u, RCU_APB1RST = 0x40021010u,
    RCU_APB2EN = 0x40021018u, RCU_APB1EN = 0x4002101Cu,
    AFIO_PCF0 = 0x40010004u, GPIOB_CTL1 = 0x40010C04u,
    GPIOB_ISTAT = 0x40010C08u, GPIOB_BOP = 0x40010C10u,
    I2C_CTL0 = 0x40005400u, I2C_CTL1 = 0x40005404u, I2C_DATA = 0x40005410u,
    I2C_STAT0 = 0x40005414u, I2C_STAT1 = 0x40005418u,
    I2C_CKCFG = 0x4000541Cu, I2C_RT = 0x40005420u,
    BUS_PINS = 0x0300u, CLOCK_GATE = 1u << 21u,
    START_SENT = 1u, ADDRESS_SENT = 2u, BYTE_COMPLETE = 4u,
    RECEIVE_READY = 0x40u, SEND_READY = 0x80u,
    I2C_ENABLE = 1u, I2C_START = 0x100u, I2C_STOP = 0x200u, I2C_ACK = 0x400u,
    BUS_MASTER = 1u, BUS_BUSY = 2u, ACK_ERROR = 0x400u, LOST_ARBITRATION = 0x200u
};

enum { IDLE, START, ADDRESS, TRANSMIT, RECEIVE };

typedef struct {
    uint32_t cfg0, apb1_en, apb2_en, apb1_reset, remap, gpio_modes, pins;
    uint32_t cycles, time_step, ctl0, clk_mhz, divider, rise_time, flags;
    uint32_t last_status;
    uint8_t response[INPUT_PD_STATUS_BYTES], sent[16];
    unsigned phase, starts, stops, resets, reads, writes, polls, nack_at;
    unsigned faults_after_bytes;
    bool dwt_enabled, stop_stalled, rx_stalled, busy_stalled;
    bool receiving, stop_queued;
} I2cModel;

static I2cModel sim;

static uint32_t read_status(void)
{
    if (sim.flags) return sim.flags;
    ++sim.polls;
    switch (sim.phase) {
    case START: return START_SENT;
    case ADDRESS: return ADDRESS_SENT;
    case TRANSMIT: return SEND_READY | (sim.polls > 1u ? BYTE_COMPLETE : 0u);
    case RECEIVE:
        if (sim.faults_after_bytes && sim.reads == sim.faults_after_bytes)
            return LOST_ARBITRATION;
        if (sim.rx_stalled) return 0u;
        return RECEIVE_READY |
               (sim.reads < INPUT_PD_STATUS_BYTES - 1u && sim.polls > 1u ?
                BYTE_COMPLETE : 0u);
    default: return 0u;
    }
}

uint32_t pd_status_test_read(uint32_t address)
{
    switch (address) {
    case 0xE000EDFCu: return sim.dwt_enabled ? 1u << 24u : 0u;
    case 0xE0001000u: return sim.dwt_enabled ? 1u : 0u;
    case 0xE0001004u: sim.cycles += sim.time_step; return sim.cycles;
    case RCU_CFG0: return sim.cfg0;
    case RCU_APB1EN: return sim.apb1_en;
    case RCU_APB2EN: return sim.apb2_en;
    case RCU_APB1RST: return sim.apb1_reset;
    case AFIO_PCF0: return sim.remap;
    case GPIOB_CTL1: return sim.gpio_modes;
    case GPIOB_ISTAT: return sim.pins;
    case I2C_CTL0: return sim.ctl0;
    case I2C_STAT0: sim.last_status = read_status(); return sim.last_status;
    case I2C_STAT1:
        if (sim.busy_stalled) return BUS_BUSY;
        if (sim.phase == ADDRESS && !sim.flags &&
            sim.last_status == ADDRESS_SENT) {
            sim.phase = sim.receiving ? RECEIVE : TRANSMIT;
            sim.polls = 0u;
        }
        if (sim.stop_queued && !sim.stop_stalled &&
            (sim.phase != RECEIVE || sim.reads == INPUT_PD_STATUS_BYTES)) {
            sim.ctl0 &= ~I2C_STOP;
            sim.stop_queued = false;
            sim.phase = IDLE;
        }
        if (sim.last_status == LOST_ARBITRATION) return BUS_BUSY;
        return sim.phase == IDLE ? 0u : BUS_MASTER | BUS_BUSY;
    case I2C_DATA:
        assert(sim.phase == RECEIVE && sim.reads < INPUT_PD_STATUS_BYTES);
        assert(sim.last_status & RECEIVE_READY);
        if (sim.reads < INPUT_PD_STATUS_BYTES - 1u)
            assert(sim.last_status & BYTE_COMPLETE);
        assert((sim.ctl0 & I2C_ACK) ==
               (sim.reads < INPUT_PD_STATUS_BYTES - 3u ? I2C_ACK : 0u));
        assert(sim.stop_queued == (sim.reads >= INPUT_PD_STATUS_BYTES - 2u));
        sim.polls = 0u;
        return sim.response[sim.reads++];
    default: assert(false); return 0u;
    }
}

void pd_status_test_write(uint32_t address, uint32_t value)
{
    switch (address) {
    case RCU_APB1EN: sim.apb1_en = value; break;
    case RCU_APB2EN: sim.apb2_en = value; break;
    case RCU_APB1RST:
        if (value & CLOCK_GATE) {
            ++sim.resets;
            sim.ctl0 = sim.flags = 0u;
            sim.phase = IDLE;
            sim.busy_stalled = sim.stop_queued = false;
        }
        sim.apb1_reset = value;
        break;
    case GPIOB_BOP: assert(value == BUS_PINS); break;
    case AFIO_PCF0: sim.remap = value; break;
    case GPIOB_CTL1: sim.gpio_modes = value; break;
    case I2C_CTL1: assert(!(value & ~0x7Fu)); sim.clk_mhz = value; break;
    case I2C_CKCFG: sim.divider = value; break;
    case I2C_RT: sim.rise_time = value; break;
    case I2C_STAT0: assert(value == 0u); sim.flags = 0u; break;
    case I2C_CTL0:
        assert(value & I2C_ENABLE);
        if (value & I2C_START) {
            assert(!sim.stop_queued);
            if (sim.phase != IDLE) {
                assert(sim.phase == TRANSMIT && sim.writes == 2u);
                assert(sim.last_status & BYTE_COMPLETE);
            }
            ++sim.starts;
            sim.phase = START;
            sim.polls = 0u;
        }
        if (value & I2C_STOP) {
            assert(!sim.stop_queued);
            if (sim.phase == RECEIVE)
                assert(sim.reads == INPUT_PD_STATUS_BYTES - 2u ||
                       sim.rx_stalled);
            ++sim.stops;
            sim.stop_queued = true;
        }
        sim.ctl0 = value & ~I2C_START;
        break;
    case I2C_DATA:
        assert(sim.writes < sizeof(sim.sent));
        sim.sent[sim.writes++] = (uint8_t)value;
        sim.polls = 0u;
        if (sim.phase == START) {
            assert(sim.last_status == START_SENT);
            sim.receiving = (value & 1u) != 0u;
            sim.phase = ADDRESS;
        } else {
            assert(sim.phase == TRANSMIT && (sim.last_status & SEND_READY));
        }
        if (sim.nack_at == sim.writes) sim.flags = ACK_ERROR;
        break;
    default: assert(false);
    }
}

typedef struct { unsigned writes, fail_at; } FakeConfig;

static const uint8_t sink_config[] = {
    0x7Fu, 0x3Cu, 0x3Cu, 0x3Cu, 0x3Cu, 0x3Cu,
    0xC8u, 0x32u, 0x64u, 0xC8u, 0x32u, 0x64u
};

static bool record_config(void *context, uint8_t address, uint8_t reg,
                          const uint8_t *data, size_t length)
{
    FakeConfig *config = context;
    assert(address == 0x21u);
    if (config->writes == 0u) {
        assert(reg == 0u && length == sizeof(sink_config));
        for (size_t i = 0u; i < length; ++i) assert(data[i] == sink_config[i]);
    } else {
        assert(config->writes == 1u);
        assert(reg == 0x20u && length == 1u && data[0] == 0x81u);
    }
    return ++config->writes != config->fail_at;
}

static void reset_model(void)
{
    sim = (I2cModel){
        .cfg0 = 0x400u, .apb1_en = 0x04u, .apb2_en = 0x24u,
        .apb1_reset = 0x04u, .remap = 0x07001000u, .gpio_modes = 0x87654321u,
        .pins = BUS_PINS, .time_step = 360u, .dwt_enabled = true
    };
}

static uint32_t now_ms(void *context)
{
    (void)context;
    return sim.cycles / 72000u;
}

static void setup(PdStatusBus *bus)
{
    reset_model();
    assert(pd_status_bus_init_device(bus, 72u));
}

static void set_contract(void)
{
    sim.response[16] = sim.response[17] = 1u;
    sim.response[19] = 120u;
    sim.response[20] = 33u;
}

static void assert_zero(const uint8_t *buffer)
{
    for (size_t i = 0u; i < INPUT_PD_STATUS_BYTES; ++i) assert(buffer[i] == 0u);
}

static bool finish_refresh(const SourceStatusPdPort *port, SourceStatusPdRefresh *refresh,
                           SourceStatus *status, uint32_t time)
{
    for (unsigned step = 0u; step < 150u; ++step) {
        const bool ok = source_status_refresh_pd(port, refresh, status, time);
        if (!ok || !refresh->reading) return ok;
    }
    assert(false);
    return false;
}

static void test_contract_refresh(void)
{
    PdStatusBus bus;
    SourceStatusPdPort port = {
        .context = &bus, .now_ms = now_ms, .read_register = pd_status_port_read_register,
        .read_step = pd_status_port_read_step, .cancel_read = pd_status_port_cancel_read
    };
    SourceStatus status;
    SourceStatusPdRefresh refresh = {0};
    setup(&bus);
    set_contract();
    assert(source_status_poll_pd(&port, &status) == SOURCE_STATUS_OK);

    sim.reads = sim.writes = 0u;
    sim.response[20] = 20u;
    assert(source_status_refresh_pd(&port, &refresh, &status, 299u));
    assert(!refresh.reading && sim.starts == 2u);
    assert(source_status_refresh_pd(&port, &refresh, &status, 300u));
    assert(refresh.reading && sim.starts == 3u && status.limits.available_power_mw == 15840u);
    assert(finish_refresh(&port, &refresh, &status, 301u));
    assert(status.sampled_at_ms == 300u && status.limits.max_voltage_mv == 12000u);
    assert(status.limits.max_current_ma == 1000u && status.limits.available_power_mw == 9600u);

    sim.reads = sim.writes = 0u;
    sim.response[19] = 90u;
    assert(!finish_refresh(&port, &refresh, &status, 600u));
    assert(!refresh.reading && sim.phase == IDLE);

    sim.reads = sim.writes = 0u;
    sim.response[19] = 120u;
    assert(source_status_poll_pd(&port, &status) == SOURCE_STATUS_OK);
    sim.reads = sim.writes = 0u;
    sim.response[16] = 0u;
    assert(!finish_refresh(&port, &refresh, &status, status.sampled_at_ms + 300u));
    assert(status.kind == SOURCE_STATUS_NONE && status.error == SOURCE_STATUS_NO_CONTRACT);

    sim.reads = sim.writes = 0u;
    set_contract();
    assert(source_status_poll_pd(&port, &status) == SOURCE_STATUS_OK);
    sim.reads = sim.writes = 0u;
    const uint32_t due = status.sampled_at_ms + 300u;
    assert(source_status_refresh_pd(&port, &refresh, &status, due));
    assert(!source_status_refresh_pd(&port, &refresh, &status, due + 21u));
    assert(!refresh.reading && sim.phase == IDLE && status.error == SOURCE_STATUS_SLOW_READ);
}

int main(void)
{
    PdStatusBus bus;
    uint8_t buffer[INPUT_PD_STATUS_BYTES];
    SourceStatusPdPort port = {
        .context = &bus, .now_ms = now_ms,
        .read_register = pd_status_port_read_register
    };
    SourceStatus status;

    setup(&bus);
    assert(sim.resets == 1u && sim.apb1_reset == 0x04u);
    assert(sim.apb1_en == (0x04u | CLOCK_GATE) && sim.apb2_en == 0x2Du);
    assert(sim.remap == 0x02001002u && sim.gpio_modes == 0x876543EEu);
    assert(sim.clk_mhz == 36u && sim.divider == 180u && sim.rise_time == 37u);
    reset_model();
    sim.cfg0 = 0u;
    assert(pd_status_bus_init_device(&bus, 8u));
    assert(sim.clk_mhz == 8u && sim.divider == 40u && sim.rise_time == 9u);
    reset_model();
    sim.cfg0 = 0u;
    assert(!pd_status_bus_init_device(&bus, 72u) && sim.resets == 0u);
    assert(bus.error == PD_STATUS_PORT_CLOCK_UNAVAILABLE);
    sim.dwt_enabled = false;
    assert(!pd_status_bus_init_device(&bus, 8u) && sim.resets == 0u);
    sim.dwt_enabled = true;
    sim.time_step = 0u;
    assert(!pd_status_bus_init_device(&bus, 8u) && sim.resets == 0u);
    assert(!pd_status_bus_init_device(&bus, 9u));
    assert(bus.error == PD_STATUS_PORT_BAD_ARGUMENT);

    setup(&bus);
    for (unsigned i = 0u; i < sizeof(buffer); ++i)
        sim.response[i] = (uint8_t)(i * 13u + 17u);
    assert(pd_status_port_read_register(&bus, 0x21u, 0u, buffer, sizeof(buffer)));
    for (unsigned i = 0u; i < sizeof(buffer); ++i) assert(buffer[i] == sim.response[i]);
    assert(sim.starts == 2u && sim.stops == 1u && sim.resets == 1u);
    assert(sim.sent[0] == 0x42u && sim.sent[1] == 0u && sim.sent[2] == 0x43u);
    assert(sim.writes == 3u && sim.reads == 33u && sim.phase == IDLE);

    setup(&bus);
    set_contract();
    assert(source_status_poll_pd(&port, &status) == SOURCE_STATUS_OK);
    assert(status.limits.max_voltage_mv == 12000u &&
           status.limits.max_current_ma == 1650u &&
           status.limits.available_power_mw == 15840u);
    setup(&bus);
    sim.response[19] = 120u;
    sim.response[20] = 33u;
    assert(source_status_poll_pd(&port, &status) == SOURCE_STATUS_NO_CONTRACT);
    setup(&bus);
    set_contract();
    sim.response[19] = 90u;
    sim.response[20] = 44u;
    assert(source_status_poll_pd(&port, &status) == SOURCE_STATUS_OK);
    assert(status.limits.max_voltage_mv == 9000u);

    for (unsigned nack = 1u; nack <= 3u; ++nack) {
        setup(&bus);
        sim.nack_at = nack;
        assert(!pd_status_port_read_register(&bus, 0x21u, 0u, buffer, sizeof(buffer)));
        assert(bus.error == PD_STATUS_PORT_NACK);
        assert(sim.stops == 1u && sim.resets == 1u && sim.phase == IDLE);
        assert_zero(buffer);
    }
    setup(&bus);
    sim.nack_at = 1u;
    assert(source_status_poll_pd(&port, &status) == SOURCE_STATUS_IO_ERROR);
    assert(status.kind == SOURCE_STATUS_NONE && status.limits.available_power_mw == 0u);

    setup(&bus);
    sim.pins = 0x0100u;
    assert(!pd_status_port_read_register(&bus, 0x21u, 0u, buffer, sizeof(buffer)));
    assert(bus.error == PD_STATUS_PORT_BUS_STUCK && sim.starts == 0u);
    sim.pins = BUS_PINS;
    sim.busy_stalled = true;
    assert(!pd_status_port_read_register(&bus, 0x21u, 0u, buffer, sizeof(buffer)));
    assert(bus.error == PD_STATUS_PORT_BUS_STUCK && sim.resets == 2u);

    setup(&bus);
    sim.cycles = UINT32_MAX - 300u;
    sim.rx_stalled = true;
    assert(!pd_status_port_read_register(&bus, 0x21u, 0u, buffer, sizeof(buffer)));
    assert(bus.error == PD_STATUS_PORT_TIMEOUT && sim.stops == 1u && sim.resets == 2u);
    assert_zero(buffer);
    sim.rx_stalled = false;
    sim.writes = 0u;
    assert(pd_status_port_read_register(&bus, 0x21u, 0u, buffer, sizeof(buffer)));

    setup(&bus);
    sim.time_step = 0u;
    sim.rx_stalled = true;
    assert(!pd_status_port_read_register(&bus, 0x21u, 0u, buffer, sizeof(buffer)));
    assert(bus.error == PD_STATUS_PORT_TIMEOUT && sim.resets == 2u);
    assert_zero(buffer);

    setup(&bus);
    sim.stop_stalled = true;
    assert(!pd_status_port_read_register(&bus, 0x21u, 0u, buffer, sizeof(buffer)));
    assert(bus.error == PD_STATUS_PORT_TIMEOUT && sim.stops == 1u && sim.resets == 2u);
    assert_zero(buffer);

    setup(&bus);
    sim.response[0] = 0xAAu;
    sim.faults_after_bytes = 3u;
    assert(!pd_status_port_read_register(&bus, 0x21u, 0u, buffer, sizeof(buffer)));
    assert(bus.error == PD_STATUS_PORT_BUS_ERROR && sim.stops == 0u && sim.resets == 2u);
    assert_zero(buffer);

    setup(&bus);
    for (unsigned i = 0u; i < sizeof(buffer); ++i) buffer[i] = 0xA5u;
    assert(!pd_status_port_read_register(&bus, 0x21u, 0x20u, buffer, sizeof(buffer)));
    assert(bus.error == PD_STATUS_PORT_BAD_ARGUMENT && sim.starts == 0u);
    assert_zero(buffer);
    assert(!pd_status_port_read_register(NULL, 0x21u, 0u, buffer, sizeof(buffer)));

    FakeConfig config = {0};
    assert(pd_status_port_configure_sink(&config, record_config));
    assert(config.writes == 2u);
    config = (FakeConfig){.fail_at = 1u};
    assert(!pd_status_port_configure_sink(&config, record_config));
    assert(config.writes == 1u);

    setup(&bus);
    assert(pd_status_port_write_sink_register(&bus, 0x21u, 0u, sink_config,
                                               sizeof(sink_config)));
    assert(sim.writes == 14u && sim.sent[0] == 0x42u && sim.sent[1] == 0u);
    for (unsigned i = 0u; i < sizeof(sink_config); ++i)
        assert(sim.sent[i + 2u] == sink_config[i]);
    assert(sim.starts == 1u && sim.stops == 1u && sim.resets == 1u);

    setup(&bus);
    const uint8_t control = 0x81u;
    assert(pd_status_port_write_sink_register(&bus, 0x21u, 0x20u, &control, 1u));
    assert(sim.writes == 3u && sim.sent[1] == 0x20u && sim.sent[2] == 0x81u);
    assert(!pd_status_port_write_sink_register(&bus, 0x21u, 0x21u, &control, 1u));
    assert(bus.error == PD_STATUS_PORT_BAD_ARGUMENT && sim.starts == 1u);

    test_contract_refresh();
    puts("PD I2C0 init, repeated START, receive tail, deadlines, errors and writes passed");
    return 0;
}
