#ifndef USB_HID_HW_H
#define USB_HID_HW_H

#include <stdbool.h>
#include <stdint.h>
#include "usb_diag_protocol.h"

/* GD32F303 USBD, EP0 control and EP1 interrupt IN/OUT. Returns false if the
 * required 48 MHz USB clock cannot be established. It never drives the
 * charger power stage. The board's D+ pull-up topology remains to be tested. */
bool usb_hid_hw_start(void);
/* Returns one validated host control request, or a zero command. */
UsbDiagControl usb_hid_hw_poll(const UsbDiagSnapshot *snapshot);
void usb_hid_hw_ack_setting(bool saved);
void usb_hid_hw_stop(void);
bool usb_hid_hw_configured(void);

/* Each sample packs PA11/PA12 into bits 0..1 and the USB receiver's
 * D-/D+ into bits 2..3. The address samples refer to the first bus reset. */
typedef struct {
    uint8_t after_attach;
    uint8_t before_address_enable;
    uint8_t after_address_enable;
} UsbHidStartTrace;

/* Temporary attach diagnostics: flags bit0 D+, bit1 D-, bit2 started, bit3 PA15,
 * bits5..6 PA11/PA12 GPIO levels before opening the USB transceiver. */
/* hardware: bit0 CTL.CLOSE, bit1 DADDR.USBEN, bits2..5 PA11 mode,
 * bits6..9 PA12 mode, bits10..11 EP0 RX status, bits12..13 EP0 TX status,
 * bit14 start-of-frame seen, bit15 frame lock, bits16..17 GPIOA input
 * levels PA11/PA12. */
void usb_hid_hw_diagnostic(uint8_t *flags, uint8_t *bus_resets,
                           uint8_t *setups, uint32_t *hardware,
                           UsbHidStartTrace *trace);
void USB_HID_IRQHandler(void);

#endif
