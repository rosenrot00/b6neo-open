#include "usb_hid_ep0.h"
#include "usb_diag_protocol.h"

/* The application's USB discovery uses the legacy charger ID and
 * unnumbered reports. Keep a distinct product string for runtime clients. */
static const uint8_t device_desc[] = {
    18, 1, 0, 2, 0, 0, 0, 64,
    0, 0, 1, 0, 0, 1, 1, 2, 0, 1
};
static const uint8_t report_desc[] = {
    0x06, 0x00, 0xff, 0x09, 1, 0xa1, 1,
    0x15, 0, 0x26, 0xff, 0,
    0x75, 8, 0x95, USB_RUNTIME_REPORT_BYTES, 0x09, 1, 0x81, 2,
    0x95, USB_RUNTIME_REPORT_BYTES, 0x09, 1, 0x91, 2, 0xc0
};
static const uint8_t config_desc[] = {
    9, 2, 41, 0, 1, 1, 0, 0x80, 50,
    9, 4, 0, 0, 2, 3, 0, 0, 0,
    9, 0x21, 0x11, 0x01, 0, 1, 0x22, sizeof report_desc, 0,
    7, 5, 0x81, 3, USB_RUNTIME_REPORT_BYTES, 0, 10,
    7, 5, 0x01, 3, USB_RUNTIME_REPORT_BYTES, 0, 10
};
static const uint8_t language_desc[] = {4, 3, 0x09, 0x04};
static const uint8_t manufacturer_desc[] = {
    14, 3, 'O', 0, 'p', 0, 'e', 0, 'n', 0, ' ', 0, 'U', 0
};
static const uint8_t product_desc[] = {
    20, 3, 'B', 0, '6', 0, 'n', 0, 'e', 0, 'o', 0, ' ', 0,
    'H', 0, 'I', 0, 'D', 0
};

_Static_assert(sizeof device_desc == 18, "device descriptor");
_Static_assert(sizeof config_desc == 41, "configuration descriptor");
_Static_assert(sizeof report_desc < 256, "report descriptor size");
_Static_assert(sizeof manufacturer_desc == 14, "manufacturer string");
_Static_assert(sizeof product_desc == 20, "product string");

static uint16_t le16(const uint8_t *p)
{ return (uint16_t)p[0] | (uint16_t)((uint16_t)p[1] << 8); }

static UsbEp0Reply reply(UsbEp0Action action, uint16_t length,
                         uint8_t address)
{ return (UsbEp0Reply){action, address, length}; }

void usb_hid_ep0_init(UsbHidEp0 *ep0, usb_hid_device_t *mailbox)
{
    if (!ep0) return;
    ep0->mailbox = mailbox;
    ep0->address = 0;
    ep0->configuration = 0;
    ep0->idle_rate = 0;
    ep0->pending_report = 0;
    if (mailbox) usb_hid_device_init(mailbox);
}

void usb_hid_ep0_reset(UsbHidEp0 *ep0)
{
    if (!ep0) return;
    ep0->address = ep0->configuration = ep0->pending_report = 0;
    ep0->idle_rate = 0;
    if (ep0->mailbox) usb_hid_device_set_configured(ep0->mailbox, false);
}

static UsbEp0Reply descriptor(uint16_t value, uint16_t requested,
                              uint8_t *data, size_t capacity)
{
    const uint8_t *source = 0;
    size_t length = 0;
    switch (value >> 8) {
    case 1: source = device_desc; length = sizeof device_desc; break;
    case 2: source = config_desc; length = sizeof config_desc; break;
    case 3:
        switch (value & 255u) {
        case 0: source = language_desc; length = sizeof language_desc; break;
        case 1: source = manufacturer_desc; length = sizeof manufacturer_desc; break;
        case 2: source = product_desc; length = sizeof product_desc; break;
        default: break;
        }
        break;
    case 0x21:
        source = config_desc + 18; length = 9; break;
    case 0x22:
        source = report_desc; length = sizeof report_desc; break;
    default: break;
    }
    if (!source) return reply(USB_EP0_STALL, 0, 0);
    if (length > requested) length = requested;
    if (length > capacity) return reply(USB_EP0_STALL, 0, 0);
    for (size_t i = 0; i < length; ++i) data[i] = source[i];
    return reply(USB_EP0_DATA_IN, (uint16_t)length, 0);
}

UsbEp0Reply usb_hid_ep0_setup(UsbHidEp0 *ep0, const uint8_t setup[8],
                             uint8_t *data, size_t capacity)
{
    if (!ep0 || !setup || !data || !ep0->mailbox)
        return reply(USB_EP0_STALL, 0, 0);
    const uint8_t type = setup[0], command = setup[1];
    const uint16_t value = le16(setup + 2), index = le16(setup + 4);
    const uint16_t requested = le16(setup + 6);
    if (type == 0x80 && command == 6 &&
        (index == 0 || ((value >> 8) == 3 && index == 0x0409)))
        return descriptor(value, requested, data, capacity);
    if (type == 0x81 && command == 6 && index == 0 &&
        ((value >> 8) == 0x21 || (value >> 8) == 0x22))
        return descriptor(value, requested, data, capacity);
    if (type == 0 && command == 5 && value <= 127 && index == 0 &&
        requested == 0) {
        ep0->address = (uint8_t)value;
        return reply(USB_EP0_SET_ADDRESS, 0, ep0->address);
    }
    if (type == 0 && command == 9 && value <= 1 && index == 0 &&
        requested == 0) {
        ep0->configuration = (uint8_t)value;
        usb_hid_device_set_configured(ep0->mailbox, value != 0);
        return reply(USB_EP0_STATUS, 0, 0);
    }
    if (type == 0x80 && command == 8 && requested == 1 && index == 0 &&
        capacity >= 1) {
        data[0] = ep0->configuration;
        return reply(USB_EP0_DATA_IN, 1, 0);
    }
    if (type == 0x80 && command == 0 && requested == 2 && index == 0 &&
        capacity >= 2) {
        data[0] = data[1] = 0;
        return reply(USB_EP0_DATA_IN, 2, 0);
    }
    if (type == 0x81 && command == 10 && index == 0 && requested == 1 &&
        capacity >= 1) {
        data[0] = 0;
        return reply(USB_EP0_DATA_IN, 1, 0);
    }
    if (type == 1 && command == 11 && index == 0 && value == 0 &&
        requested == 0) return reply(USB_EP0_STATUS, 0, 0);
    if (type == 0xa1 && command == 2 && index == 0 && requested == 1 &&
        capacity >= 1) {
        data[0] = ep0->idle_rate;
        return reply(USB_EP0_DATA_IN, 1, 0);
    }
    if (type == 0x21 && command == 10 && index == 0 && requested == 0) {
        ep0->idle_rate = (uint8_t)(value >> 8);
        return reply(USB_EP0_STATUS, 0, 0);
    }
    if (type == 0x21 && command == 9 && value == 0x0200 && index == 0 &&
        ep0->configuration == 1u && requested >= 4u &&
        requested <= USB_RUNTIME_REPORT_BYTES) {
        ep0->pending_report = (uint8_t)requested;
        return reply(USB_EP0_DATA_OUT, requested, 0);
    }
    return reply(USB_EP0_STALL, 0, 0);
}

bool usb_hid_ep1_out(UsbHidEp0 *ep0, const uint8_t *data, size_t length)
{
    if (!ep0 || !ep0->mailbox || !data || length < 4u ||
        length > USB_RUNTIME_REPORT_BYTES || data[0] != 0x0fu ||
        ep0->configuration != 1u) return false;
    const size_t frame_size = (size_t)data[1] + 2u;
    if (frame_size < 4u || frame_size > length || frame_size > USB_DIAG_FRAME_MAX)
        return false;
    return usb_hid_device_receive_out(ep0->mailbox, 0u, data, frame_size) == USB_HID_OK;
}

bool usb_hid_ep0_data_out(UsbHidEp0 *ep0, const uint8_t *data, size_t length)
{
    if (!ep0 || !data || !ep0->pending_report ||
        ep0->pending_report != length) return false;
    ep0->pending_report = 0;
    return usb_hid_ep1_out(ep0, data, length);
}

bool usb_hid_ep1_in(UsbHidEp0 *ep0, uint8_t *data, size_t capacity,
                    size_t *length)
{
    if (!ep0 || !ep0->mailbox || !data || !length || capacity < USB_RUNTIME_REPORT_BYTES ||
        ep0->configuration != 1) return false;
    usb_hid_report_t report;
    if (usb_hid_device_peek_in(ep0->mailbox, &report) != USB_HID_OK ||
        report.report_id > 1u || report.length > USB_DIAG_FRAME_MAX) return false;
    for (size_t i = 0; i < USB_RUNTIME_REPORT_BYTES; ++i)
        data[i] = i < report.length ? report.data[i] : 0u;
    *length = USB_RUNTIME_REPORT_BYTES;
    return true;
}

void usb_hid_ep1_in_complete(UsbHidEp0 *ep0, bool transferred)
{
    if (ep0 && ep0->mailbox)
        (void)usb_hid_device_complete_in(ep0->mailbox, transferred);
}
