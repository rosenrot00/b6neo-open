#ifndef USB_HID_DEVICE_H
#define USB_HID_DEVICE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdatomic.h>

/* Software side of a USB HID transport. This module does not touch USB
 * registers, enable an interrupt, or expose a production USB descriptor. */
#define USB_HID_REPORT_CAPACITY 64u
#define USB_HID_QUEUE_CAPACITY 4u
#define USB_HID_CHARGERMASTER_REPORT_ID 1u
#define USB_HID_CHARGERMASTER_PAYLOAD_CAPACITY 32u

typedef enum {
    USB_HID_OK = 0,
    USB_HID_NOT_CONFIGURED,
    USB_HID_BAD_ARGUMENT,
    USB_HID_QUEUE_FULL,
    USB_HID_QUEUE_EMPTY
} usb_hid_result_t;

typedef struct {
    uint8_t report_id;
    uint8_t length;
    uint8_t data[USB_HID_REPORT_CAPACITY];
} usb_hid_report_t;

typedef struct {
    usb_hid_report_t slots[USB_HID_QUEUE_CAPACITY];
    atomic_uint write_sequence;
    atomic_uint read_sequence;
} usb_hid_queue_t;

typedef struct {
    usb_hid_queue_t host_to_app;
    usb_hid_queue_t app_to_host;
    atomic_bool configured;
    atomic_uint dropped_host_reports;
    atomic_uint dropped_app_reports;
} usb_hid_device_t;

/* Initialize/deinitialize only while the USBD IRQ is disabled. USB reset or
 * SET_CONFIGURATION(0) must call set_configured(false) under the same rule. */
void usb_hid_device_init(usb_hid_device_t *device);
void usb_hid_device_deinit(usb_hid_device_t *device);
void usb_hid_device_set_configured(usb_hid_device_t *device, bool configured);

/* The caller separates the HID report ID from the payload. The transport may
 * deliver output reports through EP0 SET_REPORT or an interrupt OUT endpoint. */
usb_hid_result_t usb_hid_device_receive_out(usb_hid_device_t *device,
                                             uint8_t report_id,
                                             const uint8_t *data,
                                             size_t length);
usb_hid_result_t usb_hid_device_read_out(usb_hid_device_t *device,
                                          usb_hid_report_t *report);

usb_hid_result_t usb_hid_device_queue_in(usb_hid_device_t *device,
                                          uint8_t report_id,
                                          const uint8_t *data,
                                          size_t length);
/* Keep a report queued until an actual USB transfer completes successfully. */
usb_hid_result_t usb_hid_device_peek_in(usb_hid_device_t *device,
                                         usb_hid_report_t *report);
usb_hid_result_t usb_hid_device_complete_in(usb_hid_device_t *device,
                                             bool transferred);

#ifdef USB_HID_TEST_FIXTURE
/* Deliberately unverified descriptors, for host tests only. No device build
 * should define USB_HID_TEST_FIXTURE. */
typedef enum {
    USB_HID_FIXTURE_DEVICE_DESCRIPTOR = 1,
    USB_HID_FIXTURE_CONFIGURATION_DESCRIPTOR = 2,
    USB_HID_FIXTURE_REPORT_DESCRIPTOR = 3
} usb_hid_fixture_descriptor_type_t;

bool usb_hid_fixture_descriptor(usb_hid_fixture_descriptor_type_t type,
                                const uint8_t **bytes, size_t *length);
#endif

#endif
