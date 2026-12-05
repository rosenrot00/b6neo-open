#ifndef USB_HID_EP0_H
#define USB_HID_EP0_H

#include "usb_hid_device.h"

enum { USB_RUNTIME_REPORT_BYTES = 64u };

typedef enum {
    USB_EP0_STALL = 0,
    USB_EP0_DATA_IN,
    USB_EP0_DATA_OUT,
    USB_EP0_STATUS,
    USB_EP0_SET_ADDRESS
} UsbEp0Action;

typedef struct {
    uint8_t address;
    uint8_t configuration;
    uint8_t idle_rate;
    uint8_t pending_report;
    usb_hid_device_t *mailbox;
} UsbHidEp0;

typedef struct {
    UsbEp0Action action;
    uint8_t address;
    uint16_t length;
} UsbEp0Reply;

void usb_hid_ep0_init(UsbHidEp0 *ep0, usb_hid_device_t *mailbox);
void usb_hid_ep0_reset(UsbHidEp0 *ep0);
/* `data` is a caller-owned EP0 IN buffer, capacity >= 64 bytes. The low-level
 * driver must ACK status before applying SET_ADDRESS to USBD_DADDR. */
UsbEp0Reply usb_hid_ep0_setup(UsbHidEp0 *ep0, const uint8_t setup[8],
                             uint8_t *data, size_t capacity);
/* Completes an EP0 SET_REPORT data stage, excluding the HID report ID byte. */
bool usb_hid_ep0_data_out(UsbHidEp0 *ep0, const uint8_t *data, size_t length);
/* EP1 OUT receives an unnumbered report with a Neo command and padding. */
bool usb_hid_ep1_out(UsbHidEp0 *ep0, const uint8_t *data, size_t length);
/* EP1 IN copies a pending report; call complete_in only after USB ACK. */
bool usb_hid_ep1_in(UsbHidEp0 *ep0, uint8_t *data, size_t capacity,
                    size_t *length);
void usb_hid_ep1_in_complete(UsbHidEp0 *ep0, bool transferred);

#endif
