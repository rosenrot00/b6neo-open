#include "safe_io.h"

#include <stdint.h>

/* PB4 selects the input path and starts low. */
#define PB4_IDLE_MASK (1u << 4u)

#define HAS_IDLE_TIMER 1

/* GD32F30x GPIO and timer registers. */
enum {
    RCU_APB2EN       = 0x40021018u,
    RCU_APB2RST      = 0x4002100Cu,
    AFIO_PCF0        = 0x40010004u,
    GPIOA_CTL1       = 0x40010804u,
    GPIOB_CTL0       = 0x40010C00u,
    GPIOB_CTL1       = 0x40010C04u,
    GPIOB_OCTL       = 0x40010C0Cu,
    GPIOB_BOP        = 0x40010C10u,
    GPIOC_CTL0       = 0x40011000u,
    GPIOC_OCTL       = 0x4001100Cu,
    GPIOC_BOP        = 0x40011010u,
    TIMER0_CTL0      = 0x40012C00u,
    TIMER0_CTL1      = 0x40012C04u,
    TIMER0_SMCFG     = 0x40012C08u,
    TIMER0_SWEVG     = 0x40012C14u,
    TIMER0_CHCTL0    = 0x40012C18u,
    TIMER0_CHCTL2    = 0x40012C20u,
    TIMER0_PSC       = 0x40012C28u,
    TIMER0_CAR       = 0x40012C2Cu,
    TIMER0_CREP      = 0x40012C30u,
    TIMER0_CH0CV     = 0x40012C34u,
    TIMER0_CH1CV     = 0x40012C38u,
    TIMER0_CCHP      = 0x40012C44u,
    BALANCE_B        = (1u << 0u) | (1u << 1u) | (1u << 2u) | (1u << 10u),
    BALANCE_C        = (1u << 4u) | (1u << 5u)
};

#ifdef SAFE_IO_TEST
extern uint32_t safe_io_test_read(uint32_t address);
extern void safe_io_test_write(uint32_t address, uint32_t value);
static uint32_t read32(uint32_t address)
{ return safe_io_test_read(address); }
static void write32(uint32_t address, uint32_t value)
{ safe_io_test_write(address, value); }
#else
static uint32_t read32(uint32_t address)
{ return *(volatile const uint32_t *)(uintptr_t)address; }
static void write32(uint32_t address, uint32_t value)
{ *(volatile uint32_t *)(uintptr_t)address = value; }
#endif

#ifdef HAS_IDLE_TIMER
/* Explicitly reset by safe_io_disarm() before .bss initialization. */
static bool timer0_idle_active;
static bool idle_usb_pd_selected;

static uint32_t pin_mode(uint32_t old, unsigned pin, uint32_t mode)
{
    unsigned shift = (pin & 7u) * 4u;
    return (old & ~(15u << shift)) | (mode << shift);
}

static void timer0_pins_input(void)
{
    write32(RCU_APB2EN, read32(RCU_APB2EN) | (1u << 2u) | (1u << 3u));
    uint32_t a = read32(GPIOA_CTL1);
    a = pin_mode(pin_mode(a, 8u, 4u), 9u, 4u);
    write32(GPIOA_CTL1, a);
    uint32_t b = read32(GPIOB_CTL1);
    b = pin_mode(pin_mode(b, 13u, 4u), 14u, 4u);
    write32(GPIOB_CTL1, b);
}

static bool timer0_idle_registers_match(void)
{
    return read32(TIMER0_CTL0) == 0x81u &&
           read32(TIMER0_CTL1) == 0x500u &&
           read32(TIMER0_SMCFG) == 0u &&
           read32(TIMER0_CHCTL0) == 0x7C7Cu &&
           read32(TIMER0_CHCTL2) == 0x55u &&
           read32(TIMER0_PSC) == 0u &&
           read32(TIMER0_CAR) == 359u &&
           read32(TIMER0_CREP) == 0u &&
           read32(TIMER0_CH0CV) == 0u &&
           read32(TIMER0_CH1CV) == 0u &&
           read32(TIMER0_CCHP) == 0xA005u &&
           (read32(AFIO_PCF0) & 0xC0u) == 0u &&
           (read32(GPIOA_CTL1) & 0xFFu) == 0xBBu &&
           ((read32(GPIOB_CTL1) >> 20u) & 0xFFu) == 0xBBu;
}
#endif

static uint32_t output_config(uint32_t old, uint32_t pins)
{
    /* Each pin has a four-bit CTL/MD nibble. 0x2 selects a 2 MHz
     * general-purpose push-pull output after its output latch is low. */
    for (unsigned pin = 0u; pin < 8u; ++pin) {
        if ((pins & (1u << pin)) == 0u) continue;
        unsigned shift = pin * 4u;
        old = (old & ~(15u << shift)) | (2u << shift);
    }
    return old;
}

void safe_io_disarm(void)
{
#ifdef HAS_IDLE_TIMER
    /* Do not read this BSS state before startup has initialized it. */
    timer0_idle_active = false;
    idle_usb_pd_selected = false;
#endif
    /* The bootloader may jump into the application without resetting every
     * peripheral. Enable clocks so that the following writes take effect. */
    write32(RCU_APB2EN, read32(RCU_APB2EN) |
           (1u << 3u) | (1u << 4u));
    (void)read32(RCU_APB2EN);

    /* PB5 enables the output. PC4, PC5, PB0, PB1, PB2 and PB10 enable bleed
     * when high. The upper half of BOP clears output latches atomically. */
    const uint32_t b_off = (1u << 0u) | (1u << 1u) | (1u << 2u) |
                           PB4_IDLE_MASK | (1u << 5u) | (1u << 10u);
    /* PC2/PC3 select C4–C6 for measurement. Restore both low after each
     * passive scan. */
    const uint32_t c_off = (1u << 2u) | (1u << 3u) |
                           (1u << 4u) | (1u << 5u);
    write32(GPIOB_BOP, b_off << 16u);
    write32(GPIOC_BOP, c_off << 16u);

    /* Disable the primary and automatic TIMER0 outputs, all channels and the
     * counter before clearing the compares. */
    write32(RCU_APB2EN, read32(RCU_APB2EN) | (1u << 11u));
    (void)read32(RCU_APB2EN);
    /* Resetting TIMER0 after its external gate is low also clears any
     * bootloader-inherited PWM mode before the explicit register writes. */
    uint32_t apb2rst = read32(RCU_APB2RST);
    write32(RCU_APB2RST, apb2rst | (1u << 11u));
    write32(RCU_APB2RST, apb2rst & ~(1u << 11u));
    write32(TIMER0_CCHP, read32(TIMER0_CCHP) & ~((1u << 15u) | (1u << 14u)));
    write32(TIMER0_CHCTL2, 0u);
    write32(TIMER0_CTL0, read32(TIMER0_CTL0) & ~1u);
    write32(TIMER0_CH0CV, 0u);
    write32(TIMER0_CH1CV, 0u);

    /* Keep known active-high gate/balance pads as ordinary low outputs even
     * if a prior stage configured an alternate function on them. */
    uint32_t b_ctl0 = output_config(read32(GPIOB_CTL0),
                                   (1u << 0u) | (1u << 1u) |
                                   (1u << 2u) | (1u << 5u));
#if defined(PB4_IDLE_PROBE) || defined(HAS_IDLE_TIMER)
    /* Configure PB4 as a 10 MHz push-pull output. */
    b_ctl0 = (b_ctl0 & ~(15u << 16u)) | (1u << 16u);
#endif
#ifdef HAS_IDLE_TIMER
    /* Configure the output gate on PB5 in the same GPIO mode. */
    b_ctl0 = (b_ctl0 & ~(15u << 20u)) | (1u << 20u);
#endif
    write32(GPIOB_CTL0, b_ctl0);
    write32(GPIOB_CTL1, output_config(read32(GPIOB_CTL1), 1u << 2u));
    write32(GPIOC_CTL0, output_config(read32(GPIOC_CTL0),
                                    (1u << 2u) | (1u << 3u) |
                                    (1u << 4u) | (1u << 5u)));

    /* Reassert after mode writes so a display-only loop never leaves the
     * known output gates in a high state. */
    write32(GPIOB_BOP, b_off << 16u);
    write32(GPIOC_BOP, c_off << 16u);
#ifdef HAS_IDLE_TIMER
    timer0_pins_input();
#endif
}

void board_safe_boot(void)
{
    safe_io_disarm();
}

#ifdef HAS_IDLE_TIMER
bool board_idle_enter(void)
{
    if (timer0_idle_active || !board_safe_check()) {
        safe_io_disarm();
        return false;
    }

    /* Keep both TIMER0 compares at zero to bring the unloaded output toward
     * zero. The gate and the bleed switches remain off. */
    write32(RCU_APB2EN, read32(RCU_APB2EN) | (1u << 0u) |
                                       (1u << 2u) | (1u << 3u) |
                                       (1u << 11u));
    /* No-remap maps CH0/CH1 to PA8/PA9 and their complementary pins to
     * PB13/PB14. Keep the unrelated JTAG/LCD remap bits intact. */
    write32(AFIO_PCF0, read32(AFIO_PCF0) & ~0xC0u);
    uint32_t apb2rst = read32(RCU_APB2RST);
    write32(RCU_APB2RST, apb2rst | (1u << 11u));
    write32(RCU_APB2RST, apb2rst & ~(1u << 11u));
    write32(TIMER0_CTL0, 0u);
    write32(TIMER0_CHCTL2, 0u);
    write32(TIMER0_CCHP, 0u);
    write32(TIMER0_CTL1, 0x500u);
    write32(TIMER0_SMCFG, 0u);
    write32(TIMER0_PSC, 0u);
    write32(TIMER0_CAR, 359u);
    write32(TIMER0_CREP, 0u);
    write32(TIMER0_CHCTL0, 0x7C7Cu);
    write32(TIMER0_CH0CV, 0u);
    write32(TIMER0_CH1CV, 0u);
    write32(TIMER0_CCHP, 0x2005u);
    write32(TIMER0_CTL0, 0x80u);
    write32(TIMER0_SWEVG, 1u);

    uint32_t a = read32(GPIOA_CTL1);
    a = pin_mode(pin_mode(a, 8u, 11u), 9u, 11u);
    write32(GPIOA_CTL1, a);
    uint32_t b = read32(GPIOB_CTL1);
    b = pin_mode(pin_mode(b, 13u, 11u), 14u, 11u);
    write32(GPIOB_CTL1, b);
    /* Enable the complementary and main outputs in the required order: CH0N,
     * CH0, CH1, CH1N. */
    write32(TIMER0_CHCTL2, 0x04u);
    write32(TIMER0_CCHP, 0xA005u);
    write32(TIMER0_CHCTL2, 0x05u);
    write32(TIMER0_CTL0, 0x81u);
    write32(TIMER0_CHCTL2, 0x15u);
    write32(TIMER0_CHCTL2, 0x55u);
    timer0_idle_active = true;
    if (!board_idle_check()) {
        safe_io_disarm();
        return false;
    }
    return true;
}

bool board_idle_maintain(void)
{
    if (board_idle_check()) return true;
    safe_io_disarm();
    return false;
}

bool board_idle_select_usb_pd(void)
{
    if (!board_idle_check()) {
        safe_io_disarm();
        return false;
    }
    write32(GPIOB_BOP, PB4_IDLE_MASK);
    idle_usb_pd_selected = true;
    return board_idle_maintain();
}

bool board_idle_handoff(bool usb_pd)
{
    if (idle_usb_pd_selected != usb_pd || !board_idle_check()) {
        safe_io_disarm();
        return false;
    }
    /* Only release the private software state. A caller changing TIMER0
     * must now own all register readback and the hard-off fault path. */
    timer0_idle_active = false;
    return true;
}

void board_idle_exit(void)
{
    safe_io_disarm();
}

#endif

static bool output_configured_low(uint32_t ctl, unsigned pin)
{ return ((ctl >> (4u * pin)) & 15u) == 2u; }

static bool board_gates_and_balancers_match(uint32_t expected_mux,
                                           uint32_t expected_input_gate,
                                           uint8_t bleed_mask)
{
    const uint32_t b_off = (1u << 0u) | (1u << 1u) | (1u << 2u) |
                           PB4_IDLE_MASK | (1u << 5u) | (1u << 10u);
    const uint32_t c_off = (1u << 2u) | (1u << 3u) |
                           (1u << 4u) | (1u << 5u);
    if ((read32(RCU_APB2EN) & ((1u << 3u) | (1u << 4u) |
                               (1u << 11u))) != 0x818u) return false;
    if ((read32(GPIOB_OCTL) & b_off) != (expected_input_gate | balance_port_b(bleed_mask)) ||
        (read32(GPIOC_OCTL) & c_off) != (expected_mux | balance_port_c(bleed_mask))) return false;
    const uint32_t b_ctl0 = read32(GPIOB_CTL0);
    const uint32_t b_ctl1 = read32(GPIOB_CTL1);
    const uint32_t c_ctl0 = read32(GPIOC_CTL0);
    return output_configured_low(b_ctl0, 0u) &&
           output_configured_low(b_ctl0, 1u) &&
           output_configured_low(b_ctl0, 2u) &&
#if defined(PB4_IDLE_PROBE) || defined(HAS_IDLE_TIMER)
           ((b_ctl0 >> 16u) & 15u) == 1u &&
#endif
#ifdef HAS_IDLE_TIMER
           ((b_ctl0 >> 20u) & 15u) == 1u &&
#else
           output_configured_low(b_ctl0, 5u) &&
#endif
           output_configured_low(b_ctl1, 2u) &&
           output_configured_low(c_ctl0, 2u) &&
           output_configured_low(c_ctl0, 3u) &&
           output_configured_low(c_ctl0, 4u) &&
           output_configured_low(c_ctl0, 5u);
}

static bool hard_off_matches(uint32_t expected_mux, uint8_t bleed_mask)
{
#ifdef HAS_IDLE_TIMER
    if (timer0_idle_active) return false;
    if ((read32(GPIOA_CTL1) & 0xFFu) != 0x44u ||
        ((read32(GPIOB_CTL1) >> 20u) & 0xFFu) != 0x44u)
        return false;
#endif
    return board_gates_and_balancers_match(expected_mux, 0u, bleed_mask) &&
           (read32(TIMER0_CCHP) & 0xC000u) == 0u &&
           (read32(TIMER0_CHCTL2) & 0x1555u) == 0u &&
           (read32(TIMER0_CTL0) & 1u) == 0u &&
           read32(TIMER0_CH0CV) == 0u &&
           read32(TIMER0_CH1CV) == 0u;
}

bool board_safe_check(void)
{ return hard_off_matches(0u, 0u); }

bool board_balance_only_set(uint8_t previous_mask, uint8_t next_mask)
{
    if ((previous_mask | next_mask) <= 0x3Fu && hard_off_matches(0u, previous_mask)) {
        const uint32_t b = balance_port_b(next_mask);
        const uint32_t c = balance_port_c(next_mask);
        write32(GPIOB_BOP, ((BALANCE_B & ~b) << 16u) | b);
        write32(GPIOC_BOP, ((BALANCE_C & ~c) << 16u) | c);
        if (hard_off_matches(0u, next_mask)) return true;
    }
    safe_io_disarm();
    return false;
}

#ifdef HAS_IDLE_TIMER
static bool idle_zero_matches(uint32_t expected_mux)
{
    uint32_t input_gate = 0u;
    if (idle_usb_pd_selected) input_gate = PB4_IDLE_MASK;
    return timer0_idle_active &&
           board_gates_and_balancers_match(expected_mux, input_gate, 0u) &&
           timer0_idle_registers_match();
}

bool board_idle_check(void)
{ return idle_zero_matches(0u); }
#endif

bool board_passive_mux_check(uint8_t selector)
{
    if (selector > 3u) return false;
    uint32_t expected_mux = ((selector & 1u) ? (1u << 2u) : 0u) |
                            ((selector & 2u) ? (1u << 3u) : 0u);
#ifdef HAS_IDLE_TIMER
    if (timer0_idle_active) return idle_zero_matches(expected_mux);
#endif
    return hard_off_matches(expected_mux, 0u);
}
