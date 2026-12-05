#include "usb_hid_device.h"

static void clear_queue(usb_hid_queue_t *queue)
{
    for (unsigned i = 0; i < USB_HID_QUEUE_CAPACITY; ++i) {
        queue->slots[i].report_id = 0u;
        queue->slots[i].length = 0u;
        for (unsigned j = 0; j < USB_HID_REPORT_CAPACITY; ++j)
            queue->slots[i].data[j] = 0u;
    }
    atomic_store_explicit(&queue->read_sequence, 0u, memory_order_relaxed);
    atomic_store_explicit(&queue->write_sequence, 0u, memory_order_relaxed);
}

void usb_hid_device_init(usb_hid_device_t *device)
{
    if (device == NULL)
        return;
    clear_queue(&device->host_to_app);
    clear_queue(&device->app_to_host);
    atomic_store_explicit(&device->configured, false, memory_order_relaxed);
    atomic_store_explicit(&device->dropped_host_reports, 0u, memory_order_relaxed);
    atomic_store_explicit(&device->dropped_app_reports, 0u, memory_order_relaxed);
}

void usb_hid_device_deinit(usb_hid_device_t *device)
{
    if (device == NULL)
        return;
    usb_hid_device_set_configured(device, false);
    atomic_store_explicit(&device->dropped_host_reports, 0u, memory_order_relaxed);
    atomic_store_explicit(&device->dropped_app_reports, 0u, memory_order_relaxed);
}

void usb_hid_device_set_configured(usb_hid_device_t *device, bool configured)
{
    if (device == NULL)
        return;
    if (!configured) {
        atomic_store_explicit(&device->configured, false, memory_order_release);
        clear_queue(&device->host_to_app);
        clear_queue(&device->app_to_host);
    } else {
        atomic_store_explicit(&device->configured, true, memory_order_release);
    }
}

static usb_hid_result_t enqueue(usb_hid_queue_t *queue, uint8_t report_id,
                                const uint8_t *data, size_t length)
{
    unsigned write_sequence = atomic_load_explicit(&queue->write_sequence,
                                                    memory_order_relaxed);
    unsigned read_sequence = atomic_load_explicit(&queue->read_sequence,
                                                   memory_order_acquire);
    if (write_sequence - read_sequence >= USB_HID_QUEUE_CAPACITY)
        return USB_HID_QUEUE_FULL;

    usb_hid_report_t *slot = &queue->slots[write_sequence % USB_HID_QUEUE_CAPACITY];
    slot->report_id = report_id;
    slot->length = (uint8_t)length;
    for (unsigned i = 0; i < USB_HID_REPORT_CAPACITY; ++i)
        slot->data[i] = i < length ? data[i] : 0u;
    atomic_store_explicit(&queue->write_sequence, write_sequence + 1u,
                          memory_order_release);
    return USB_HID_OK;
}

static usb_hid_result_t peek(const usb_hid_queue_t *queue,
                             usb_hid_report_t *report)
{
    unsigned read_sequence = atomic_load_explicit(&queue->read_sequence,
                                                   memory_order_relaxed);
    unsigned write_sequence = atomic_load_explicit(&queue->write_sequence,
                                                    memory_order_acquire);
    if (read_sequence == write_sequence)
        return USB_HID_QUEUE_EMPTY;
    const usb_hid_report_t *slot =
        &queue->slots[read_sequence % USB_HID_QUEUE_CAPACITY];
    report->report_id = slot->report_id;
    report->length = slot->length;
    for (unsigned i = 0; i < USB_HID_REPORT_CAPACITY; ++i)
        report->data[i] = slot->data[i];
    return USB_HID_OK;
}

static void pop(usb_hid_queue_t *queue)
{
    unsigned read_sequence = atomic_load_explicit(&queue->read_sequence,
                                                   memory_order_relaxed);
    atomic_store_explicit(&queue->read_sequence, read_sequence + 1u,
                          memory_order_release);
}

static bool is_configured(const usb_hid_device_t *device)
{
    return atomic_load_explicit(&device->configured, memory_order_acquire);
}

usb_hid_result_t usb_hid_device_receive_out(usb_hid_device_t *device,
                                             uint8_t report_id,
                                             const uint8_t *data,
                                             size_t length)
{
    if (device == NULL || length > USB_HID_REPORT_CAPACITY ||
        (length != 0u && data == NULL))
        return USB_HID_BAD_ARGUMENT;
    if (!is_configured(device))
        return USB_HID_NOT_CONFIGURED;
    usb_hid_result_t result = enqueue(&device->host_to_app, report_id, data, length);
    if (result == USB_HID_QUEUE_FULL)
        atomic_fetch_add_explicit(&device->dropped_host_reports, 1u,
                                  memory_order_relaxed);
    return result;
}

usb_hid_result_t usb_hid_device_read_out(usb_hid_device_t *device,
                                          usb_hid_report_t *report)
{
    if (device == NULL || report == NULL)
        return USB_HID_BAD_ARGUMENT;
    if (!is_configured(device))
        return USB_HID_NOT_CONFIGURED;
    usb_hid_result_t result = peek(&device->host_to_app, report);
    if (result == USB_HID_OK)
        pop(&device->host_to_app);
    return result;
}

usb_hid_result_t usb_hid_device_queue_in(usb_hid_device_t *device,
                                          uint8_t report_id,
                                          const uint8_t *data,
                                          size_t length)
{
    if (device == NULL || length > USB_HID_REPORT_CAPACITY ||
        (length != 0u && data == NULL))
        return USB_HID_BAD_ARGUMENT;
    if (!is_configured(device))
        return USB_HID_NOT_CONFIGURED;
    usb_hid_result_t result = enqueue(&device->app_to_host, report_id, data, length);
    if (result == USB_HID_QUEUE_FULL)
        atomic_fetch_add_explicit(&device->dropped_app_reports, 1u,
                                  memory_order_relaxed);
    return result;
}

usb_hid_result_t usb_hid_device_peek_in(usb_hid_device_t *device,
                                         usb_hid_report_t *report)
{
    if (device == NULL || report == NULL)
        return USB_HID_BAD_ARGUMENT;
    if (!is_configured(device))
        return USB_HID_NOT_CONFIGURED;
    return peek(&device->app_to_host, report);
}

usb_hid_result_t usb_hid_device_complete_in(usb_hid_device_t *device,
                                             bool transferred)
{
    if (device == NULL)
        return USB_HID_BAD_ARGUMENT;
    if (!is_configured(device))
        return USB_HID_NOT_CONFIGURED;
    usb_hid_report_t report;
    usb_hid_result_t result = peek(&device->app_to_host, &report);
    if (result == USB_HID_OK && transferred)
        pop(&device->app_to_host);
    return result;
}

#ifdef USB_HID_TEST_FIXTURE
/* USB 2.0 vendor-defined HID test fixture: report ID 1, 32 data bytes in
 * either direction. VID/PID FFFF:FFFF deliberately cannot claim SkyRC's ID.
 * Endpoint addresses and polling interval are placeholders. */
static const uint8_t fixture_device_descriptor[] = {
    18, 1, 0x00, 0x02, 0, 0, 0, 64,
    0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x01, 0, 0, 0, 1
};
static const uint8_t fixture_report_descriptor[] = {
    0x06, 0x00, 0xFF, /* vendor usage page */
    0x09, 0x01, 0xA1, 0x01,
    0x85, 0x01,       /* report ID 1 */
    0x15, 0x00, 0x26, 0xFF, 0x00,
    0x75, 0x08, 0x95, 0x20,
    0x09, 0x01, 0x81, 0x02, /* 32-byte input */
    0x95, 0x20, 0x09, 0x01, 0x91, 0x02, /* 32-byte output */
    0xC0
};
static const uint8_t fixture_configuration_descriptor[] = {
    9, 2, 41, 0, 1, 1, 0, 0x80, 50,
    9, 4, 0, 0, 2, 3, 0, 0, 0,
    9, 0x21, 0x11, 0x01, 0, 1, 0x22, sizeof fixture_report_descriptor, 0,
    7, 5, 0x81, 3, 64, 0, 10,
    7, 5, 0x01, 3, 64, 0, 10
};

_Static_assert(sizeof fixture_device_descriptor == 18, "device descriptor size");
_Static_assert(sizeof fixture_configuration_descriptor == 41,
               "configuration descriptor size");
_Static_assert(sizeof fixture_report_descriptor < 256,
               "report descriptor length must fit fixture field");

bool usb_hid_fixture_descriptor(usb_hid_fixture_descriptor_type_t type,
                                const uint8_t **bytes, size_t *length)
{
    if (bytes == NULL || length == NULL)
        return false;
    switch (type) {
    case USB_HID_FIXTURE_DEVICE_DESCRIPTOR:
        *bytes = fixture_device_descriptor;
        *length = sizeof fixture_device_descriptor;
        return true;
    case USB_HID_FIXTURE_CONFIGURATION_DESCRIPTOR:
        *bytes = fixture_configuration_descriptor;
        *length = sizeof fixture_configuration_descriptor;
        return true;
    case USB_HID_FIXTURE_REPORT_DESCRIPTOR:
        *bytes = fixture_report_descriptor;
        *length = sizeof fixture_report_descriptor;
        return true;
    default:
        *bytes = NULL;
        *length = 0u;
        return false;
    }
}
#endif
