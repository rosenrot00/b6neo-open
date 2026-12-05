#include "usb_hid_hw.h"

#include <stddef.h>
#include <stdint.h>
#include "usb_clock.h"
#include "usb_diag_service.h"
#include "usb_hid_device.h"
#include "usb_hid_ep0.h"

/* GD32F303 USBD register and packet-RAM layout. The latter is 16-bit data
 * in 32-bit-spaced words. Offsets below are in the controller's byte-address
 * units; CPU addresses are base + 2 * offset (GigaDevice USBD library). */
enum {
    USB_BASE = 0x40005C00u,
    USB_RAM = 0x40006000u,
    USB_CTL = USB_BASE + 0x40u,
    USB_INTF = USB_BASE + 0x44u,
    USB_STAT = USB_BASE + 0x48u,
    USB_DADDR = USB_BASE + 0x4Cu,
    USB_BADDR = USB_BASE + 0x50u,
    USB_IRQ = 20u,
    EP0_RX = 0x18u,
    EP0_TX = 0x58u,
    EP1_TX = 0x98u,
    EP1_RX = 0xD8u,
    END_OF_BUFFERS = EP1_RX + 64u,
    INT_CTR = 1u << 15,
    INT_ERROR = 1u << 13,
    INT_WAKEUP = 1u << 12,
    INT_SUSPEND = 1u << 11,
    INT_RESET = 1u << 10,
    INT_SOF = 1u << 9,
    INT_EXPECTED_SOF = 1u << 8,
    INT_EVENTS = INT_CTR | INT_ERROR | INT_WAKEUP | INT_SUSPEND |
                 INT_RESET | INT_SOF | INT_EXPECTED_SOF,
    STAT_LOCK = 1u << 13,
    EP_CTR_RX = 1u << 15,
    EP_SETUP = 1u << 11,
    EP_CTR_TX = 1u << 7,
    EP_DTG_RX = 1u << 14,
    EP_DTG_TX = 1u << 6,
    EP_TYPE_CONTROL = 1u << 9,
    EP_TYPE_INTERRUPT = 3u << 9,
    EP_TX_NAK = 2u << 4,
    EP_TX_VALID = 3u << 4,
    EP_TX_STALL = 1u << 4,
    EP_RX_VALID = 3u << 12,
    EP_RX_NAK = 2u << 12,
    EP_RX_STALL = 1u << 12,
    EP_PRESERVE = EP_CTR_RX | EP_SETUP | (3u << 9) | (1u << 8) |
                  EP_CTR_TX | 15u,
    EP_TX_STATUS = 3u << 4,
    EP_RX_STATUS = 3u << 12,
    RX_CAPACITY_64 = 0x8400u,
    USB_ENABLED = 0x80u
};
#define GPIOA_CTL1 UINT32_C(0x40010804)
#define GPIOA_ISTAT UINT32_C(0x40010808)
#define GPIOA_BOP UINT32_C(0x40010810)
#define USB_DM_PIN (UINT32_C(1) << 11)
#define USB_DP_PIN (UINT32_C(1) << 12)
#define USB_DM_MODE_SHIFT 12u
#define USB_DP_MODE_SHIFT 16u
#define NVIC_ISER0 UINT32_C(0xE000E100)
#define NVIC_ICER0 UINT32_C(0xE000E180)
#define NVIC_ICPR0 UINT32_C(0xE000E280)
#define NVIC_IPR0 UINT32_C(0xE000E400)

_Static_assert(END_OF_BUFFERS <= 512u, "USB packet RAM overflow");

typedef struct {
    volatile uint16_t tx_addr;
    uint16_t reserved0;
    volatile uint16_t tx_count;
    uint16_t reserved1;
    volatile uint16_t rx_addr;
    uint16_t reserved2;
    volatile uint16_t rx_count;
    uint16_t reserved3;
} BufferTableEntry;

_Static_assert(sizeof(BufferTableEntry) == 16u, "USB buffer descriptors are word-spaced");

typedef enum {
    EP0_IDLE, EP0_DATA_IN, EP0_STATUS_OUT, EP0_DATA_OUT, EP0_STATUS_IN
} Ep0Phase;

static volatile BufferTableEntry *const table =
    (volatile BufferTableEntry *)(uintptr_t)USB_RAM;
static usb_hid_device_t mailbox;
static UsbHidEp0 ep0;
static Ep0Phase ep0_phase;
static uint8_t ep0_pending_address;
static uint8_t ep0_address_after_status;
static uint8_t ep1_in_flight;
static bool started;
static volatile uint8_t reset_count;
static volatile uint8_t setup_count;
static volatile bool sof_seen;
static uint8_t pins_before_usb;
static volatile UsbHidStartTrace start_trace;

static volatile uint32_t *reg(uint32_t address)
{ return (volatile uint32_t *)(uintptr_t)address; }

static volatile uint16_t *usb_reg(uint32_t address)
{ return (volatile uint16_t *)(uintptr_t)address; }

static uint8_t sample_pin_levels(void)
{
    const uint32_t gpio = *reg(GPIOA_ISTAT);
    const uint32_t receiver = *usb_reg(USB_STAT);
    return (uint8_t)(((gpio >> 11u) & 3u) | ((receiver >> 12u) & 12u));
}

static uint32_t ep_read(unsigned endpoint)
{ return *usb_reg(USB_BASE + endpoint * 4u); }

static void ep_write(unsigned endpoint, uint32_t value)
{ *usb_reg(USB_BASE + endpoint * 4u) = (uint16_t)value; }

/* Endpoint status bits toggle when written with 1. CTR bits clear with 0;
 * preserve both CTRs in all ordinary endpoint writes. */
static void ep_tx_status(unsigned endpoint, uint32_t status)
{ ep_write(endpoint, (ep_read(endpoint) & (EP_PRESERVE | EP_TX_STATUS)) ^ status); }

static void ep_rx_status(unsigned endpoint, uint32_t status)
{ ep_write(endpoint, (ep_read(endpoint) & (EP_PRESERVE | EP_RX_STATUS)) ^ status); }

static void ep_clear_rx(unsigned endpoint)
{ ep_write(endpoint, ep_read(endpoint) & EP_PRESERVE & ~EP_CTR_RX); }

static void ep_clear_tx(unsigned endpoint)
{ ep_write(endpoint, ep_read(endpoint) & EP_PRESERVE & ~EP_CTR_TX); }

static void ep_reset_data_toggles(unsigned endpoint)
{
    uint32_t current = ep_read(endpoint);
    uint32_t toggles = current & (EP_DTG_RX | EP_DTG_TX);
    if (toggles) ep_write(endpoint, (current & EP_PRESERVE) | toggles);
}

static void packet_write(uint32_t offset, const uint8_t *data, size_t length)
{
    for (size_t i = 0; i < length; i += 2u) {
        uint32_t word = data[i];
        if (i + 1u < length) word |= (uint32_t)data[i + 1u] << 8;
        *usb_reg(USB_RAM + offset * 2u + (uint32_t)i * 2u) = (uint16_t)word;
    }
}

static void packet_read(uint32_t offset, uint8_t *data, size_t length)
{
    for (size_t i = 0; i < length; i += 2u) {
        uint16_t word = *usb_reg(USB_RAM + offset * 2u + (uint32_t)i * 2u);
        data[i] = (uint8_t)word;
        if (i + 1u < length) data[i + 1u] = (uint8_t)(word >> 8);
    }
}

static void ep0_send(const uint8_t *data, size_t length)
{
    if (length != 0u) packet_write(EP0_TX, data, length);
    table[0].tx_count = (uint16_t)length;
    ep_tx_status(0u, EP_TX_VALID);
}

static void ep0_stall(void)
{
    ep0_phase = EP0_IDLE;
    ep_tx_status(0u, EP_TX_STALL);
    ep_rx_status(0u, EP_RX_STALL);
}

static void bus_reset(bool trace_first_reset)
{
    usb_hid_ep0_reset(&ep0);
    ep0_phase = EP0_IDLE;
    ep0_address_after_status = 0u;
    ep1_in_flight = 0u;
    table[0].tx_addr = EP0_TX;
    table[0].tx_count = 0u;
    table[0].rx_addr = EP0_RX;
    table[0].rx_count = RX_CAPACITY_64;
    table[1].tx_addr = EP1_TX;
    table[1].tx_count = 0u;
    table[1].rx_addr = EP1_RX;
    table[1].rx_count = RX_CAPACITY_64;
    /* The GD32 endpoint status fields toggle on writes. The GD32 vendor
     * USBD driver clears EP0's inherited status with a self-write before
     * selecting RX_VALID/TX_NAK; a single direct write can instead toggle
     * RX_VALID back to disabled after a bus reset. */
    ep_write(0u, ep_read(0u));
    ep_write(0u, EP_TYPE_CONTROL | EP_TX_NAK | EP_RX_VALID);
    ep_write(1u, EP_TYPE_INTERRUPT | 1u | EP_TX_NAK | EP_RX_NAK);
    if (trace_first_reset) start_trace.before_address_enable = sample_pin_levels();
    *usb_reg(USB_DADDR) = USB_ENABLED;
    if (trace_first_reset) start_trace.after_address_enable = sample_pin_levels();
}

static void handle_setup(void)
{
    if (setup_count < 99u) ++setup_count;
    uint8_t setup[8], response[64];
    if ((table[0].rx_count & 0x3FFu) != 8u) {
        ep_clear_rx(0u);
        ep0_stall();
        return;
    }
    packet_read(EP0_RX, setup, sizeof setup);
    ep_clear_rx(0u);
    ep0_pending_address = 0u;
    ep0_address_after_status = 0u;
    UsbEp0Reply result = usb_hid_ep0_setup(&ep0, setup,
                                           response, sizeof response);
    if (setup[0] == 0u && setup[1] == 9u &&
        result.action == USB_EP0_STATUS) {
        ep1_in_flight = 0u;
        ep_tx_status(1u, EP_TX_NAK);
        ep_rx_status(1u, EP_RX_NAK);
        ep_reset_data_toggles(1u);
        if (ep0.configuration == 1u)
            ep_rx_status(1u, EP_RX_VALID);
    }
    switch (result.action) {
    case USB_EP0_DATA_IN:
        ep0_phase = EP0_DATA_IN;
        ep0_send(response, result.length);
        ep_rx_status(0u, EP_RX_VALID);
        break;
    case USB_EP0_DATA_OUT:
        ep0_phase = EP0_DATA_OUT;
        ep_tx_status(0u, EP_TX_NAK);
        ep_rx_status(0u, EP_RX_VALID);
        break;
    case USB_EP0_SET_ADDRESS:
        ep0_pending_address = result.address;
        ep0_address_after_status = 1u;
        /* fall through */
    case USB_EP0_STATUS:
        ep0_phase = EP0_STATUS_IN;
        ep0_send(response, 0u);
        ep_rx_status(0u, EP_RX_VALID);
        break;
    default:
        ep0_stall();
        break;
    }
}

static void handle_ep0_out(void)
{
    uint8_t data[64];
    size_t length = table[0].rx_count & 0x3FFu;
    if (length > sizeof data) length = sizeof data;
    if (ep0_phase == EP0_DATA_OUT) {
        packet_read(EP0_RX, data, length);
        ep_clear_rx(0u);
        if (!usb_hid_ep0_data_out(&ep0, data, length)) {
            ep0_stall();
            return;
        }
        ep0_phase = EP0_STATUS_IN;
        ep0_send(data, 0u);
    } else {
        ep_clear_rx(0u);
        ep0_phase = EP0_IDLE;
        ep_rx_status(0u, EP_RX_VALID);
    }
}

static void handle_ep0_in(void)
{
    ep_clear_tx(0u);
    if (ep0_phase == EP0_STATUS_IN) {
        if (ep0_address_after_status)
            *usb_reg(USB_DADDR) = USB_ENABLED | ep0_pending_address;
        ep0_address_after_status = 0u;
        ep0_phase = EP0_IDLE;
    } else if (ep0_phase == EP0_DATA_IN) {
        ep0_phase = EP0_STATUS_OUT;
    }
    ep_tx_status(0u, EP_TX_NAK);
    ep_rx_status(0u, EP_RX_VALID);
}

static void handle_ep1_out(void)
{
    uint8_t data[64];
    size_t length = table[1].rx_count & 0x3FFu;
    if (length <= sizeof data) {
        packet_read(EP1_RX, data, length);
        (void)usb_hid_ep1_out(&ep0, data, length);
    }
    ep_clear_rx(1u);
    ep_rx_status(1u, EP_RX_VALID);
}

static void handle_ep1_in(void)
{
    ep_clear_tx(1u);
    if (ep1_in_flight) {
        usb_hid_ep1_in_complete(&ep0, true);
        ep1_in_flight = 0u;
    }
    ep_tx_status(1u, EP_TX_NAK);
}

void USB_HID_IRQHandler(void)
{
    if (!started) return;
    uint32_t flags = *usb_reg(USB_INTF);
    if (flags & INT_RESET) {
        *usb_reg(USB_INTF) = (uint16_t)~INT_RESET;
        bus_reset(reset_count == 0u);
        if (reset_count < 99u) ++reset_count;
    }
    for (unsigned budget = 0u; budget < 16u; ++budget) {
        flags = *usb_reg(USB_INTF);
        if (!(flags & INT_CTR)) break;
        unsigned endpoint = flags & 15u;
        if (endpoint > 1u) break;
        uint32_t status = ep_read(endpoint);
        if ((flags & 16u) && (status & EP_CTR_RX)) {
            if (endpoint == 0u) {
                if (status & EP_SETUP) handle_setup();
                else handle_ep0_out();
            } else handle_ep1_out();
        } else if (status & EP_CTR_TX) {
            if (endpoint == 0u) handle_ep0_in();
            else handle_ep1_in();
        } else break;
    }
    flags = *usb_reg(USB_INTF);
    if (flags & INT_SOF) sof_seen = true;
    const uint32_t events = flags & (INT_EVENTS & ~(INT_CTR | INT_RESET));
    if (events) *usb_reg(USB_INTF) = (uint16_t)~events;
}

bool usb_hid_hw_start(void)
{
    if (started) return true;
    reset_count = setup_count = 0u;
    sof_seen = false;
    /* The updater can jump to the application with IRQ20 still enabled.
     * Mask it before altering its clock, pins, or controller registers. */
    *reg(NVIC_ICER0) = 1u << USB_IRQ;
    *reg(NVIC_ICPR0) = 1u << USB_IRQ;
    if (!usb_clock_enable_72m()) return false;
    usb_hid_ep0_init(&ep0, &mailbox);
    ep0_phase = EP0_IDLE;
    ep1_in_flight = 0u;
    uint32_t gpio = *reg(GPIOA_ISTAT);
    pins_before_usb = (uint8_t)((gpio >> 11u) & 3u);

    /* Leave PA11 and PA12 in their reset modes until USB owns the pins. */
    *(volatile uint8_t *)(uintptr_t)(NVIC_IPR0 + USB_IRQ) = 0u;
    *reg(NVIC_ISER0) = 1u << USB_IRQ;
    *usb_reg(USB_CTL) = 1u;
    *usb_reg(USB_CTL) = 0u;
    *usb_reg(USB_INTF) = 0u;
    *usb_reg(USB_BADDR) = 0u;
    *usb_reg(USB_INTF) = 0u;
    *usb_reg(USB_CTL) = INT_EVENTS;

    /* Hold PA15 low while USB attaches. */
    *reg(GPIOA_BOP) = UINT32_C(1) << 31u;
    start_trace.after_attach = sample_pin_levels();
    started = true;
    /* Reset_Handler deliberately leaves PRIMASK set. Enabling IRQ20 in the
     * NVIC alone cannot dispatch the USBD interrupt; release the global
     * mask only after the endpoint state and vector are ready. */
    __asm__ volatile ("cpsie i" ::: "memory");
    return true;
}

bool usb_hid_hw_configured(void)
{ return started && ep0.configuration == 1u; }

void usb_hid_hw_diagnostic(uint8_t *flags, uint8_t *bus_resets,
                           uint8_t *setups, uint32_t *hardware,
                           UsbHidStartTrace *trace)
{
    if (flags) {
        uint8_t result = started ? 4u : 0u;
        if (started) {
            result |= (uint8_t)(pins_before_usb << 5u);
            uint32_t line = *usb_reg(USB_STAT);
            if (line & (1u << 15)) result |= 1u;
            if (line & (1u << 14)) result |= 2u;
            if (*reg(GPIOA_ISTAT) & (1u << 15)) result |= 8u;
        }
        *flags = result;
    }
    if (bus_resets) *bus_resets = reset_count;
    if (setups) *setups = setup_count;
    if (trace) *trace = start_trace;
    if (hardware) {
        uint32_t modes = *reg(GPIOA_CTL1);
        uint32_t ep0_status = ep_read(0u);
        uint32_t inputs = *reg(GPIOA_ISTAT);
        *hardware = ((*usb_reg(USB_CTL) & 2u) ? 1u : 0u) |
            ((*usb_reg(USB_DADDR) & USB_ENABLED) ? 2u : 0u) |
            (((modes >> USB_DM_MODE_SHIFT) & 15u) << 2u) |
            (((modes >> USB_DP_MODE_SHIFT) & 15u) << 6u) |
            (((ep0_status >> 12u) & 3u) << 10u) |
            (((ep0_status >> 4u) & 3u) << 12u) |
            (sof_seen ? 1u << 14u : 0u) |
            ((*usb_reg(USB_STAT) & STAT_LOCK) ? 1u << 15u : 0u) |
            ((inputs & USB_DM_PIN) ? 1u << 16u : 0u) |
            ((inputs & USB_DP_PIN) ? 1u << 17u : 0u);
    }
}

UsbDiagControl usb_hid_hw_poll(const UsbDiagSnapshot *snapshot)
{
    UsbDiagControl control = {0};
    if (!started || !snapshot) return control;
    /* Configuration/reset paths clear the mailbox in IRQ context. Mask only
     * this IRQ while the application reads or advances report queues. */
    *reg(NVIC_ICER0) = 1u << USB_IRQ;
    if (ep0.configuration == 1u) {
        (void)usb_diag_service_once(&mailbox, snapshot, &control);
        if (!ep1_in_flight) {
            uint8_t data[USB_RUNTIME_REPORT_BYTES];
            size_t length = 0u;
            if (usb_hid_ep1_in(&ep0, data, sizeof data, &length)) {
                packet_write(EP1_TX, data, length);
                table[1].tx_count = (uint16_t)length;
                ep1_in_flight = 1u;
                ep_tx_status(1u, EP_TX_VALID);
            }
        }
    }
    *reg(NVIC_ISER0) = 1u << USB_IRQ;
    return control;
}

void usb_hid_hw_ack_setting(bool saved)
{
    if (!started) return;
    const uint8_t response[] = {0x0fu, 4u, USB_DIAG_COMMAND_SETTING, 1u,
                                saved, (uint8_t)(0x12u + saved)};
    *reg(NVIC_ICER0) = 1u << USB_IRQ;
    (void)usb_hid_device_queue_in(&mailbox, 1u, response, sizeof response);
    *reg(NVIC_ISER0) = 1u << USB_IRQ;
}
void usb_hid_hw_stop(void)
{
    if (!started) return;
    *reg(NVIC_ICER0) = 1u << USB_IRQ;
    *usb_reg(USB_CTL) = 3u; /* SETRST | CLOSE */
    *usb_reg(USB_DADDR) = 0u;
    usb_hid_ep0_reset(&ep0);
    started = false;
    usb_clock_disable();
}
