#include "usb_hid_device.h"

#include <assert.h>
#include <string.h>

static void test_transport_mailboxes(void)
{
    usb_hid_device_t device;
    usb_hid_report_t report;
    const uint8_t request[USB_HID_CHARGERMASTER_PAYLOAD_CAPACITY] =
        {0x0F, 0x03, 0x5F, 0x01, 0x60};
    const uint8_t answer[] = {0xAA, 0x55, 0x01};
    uint8_t maximum[USB_HID_REPORT_CAPACITY];
    memset(maximum, 0xA5, sizeof maximum);

    usb_hid_device_init(&device);
    assert(usb_hid_device_receive_out(&device, 1, request, sizeof request) ==
           USB_HID_NOT_CONFIGURED);
    assert(usb_hid_device_queue_in(&device, 1, answer, sizeof answer) ==
           USB_HID_NOT_CONFIGURED);
    usb_hid_device_set_configured(&device, true);

    assert(usb_hid_device_receive_out(&device, 1, request, sizeof request) ==
           USB_HID_OK);
    memset(&report, 0xCC, sizeof report);
    assert(usb_hid_device_read_out(&device, &report) == USB_HID_OK);
    assert(report.report_id == 1 && report.length == sizeof request);
    assert(memcmp(report.data, request, sizeof request) == 0);
    for (size_t i = sizeof request; i < sizeof report.data; ++i)
        assert(report.data[i] == 0);
    assert(usb_hid_device_read_out(&device, &report) == USB_HID_QUEUE_EMPTY);

    assert(usb_hid_device_queue_in(&device, 1, answer, sizeof answer) ==
           USB_HID_OK);
    assert(usb_hid_device_peek_in(&device, &report) == USB_HID_OK);
    assert(report.length == sizeof answer);
    assert(memcmp(report.data, answer, sizeof answer) == 0);
    assert(usb_hid_device_complete_in(&device, false) == USB_HID_OK);
    assert(usb_hid_device_peek_in(&device, &report) == USB_HID_OK);
    assert(usb_hid_device_complete_in(&device, true) == USB_HID_OK);
    assert(usb_hid_device_peek_in(&device, &report) == USB_HID_QUEUE_EMPTY);

    assert(usb_hid_device_receive_out(&device, 1, maximum,
                                      sizeof maximum) == USB_HID_OK);
    assert(usb_hid_device_read_out(&device, &report) == USB_HID_OK);
    assert(report.length == sizeof maximum);
    assert(memcmp(report.data, maximum, sizeof maximum) == 0);
    assert(usb_hid_device_receive_out(&device, 1, maximum,
                                      sizeof maximum + 1u) ==
           USB_HID_BAD_ARGUMENT);
    assert(usb_hid_device_receive_out(&device, 1, NULL, 1) ==
           USB_HID_BAD_ARGUMENT);
    assert(usb_hid_device_queue_in(&device, 1, NULL, 1) ==
           USB_HID_BAD_ARGUMENT);

    for (unsigned i = 0; i < USB_HID_QUEUE_CAPACITY; ++i) {
        uint8_t value = (uint8_t)i;
        assert(usb_hid_device_receive_out(&device, 1, &value, 1) == USB_HID_OK);
        assert(usb_hid_device_queue_in(&device, 1, &value, 1) == USB_HID_OK);
    }
    assert(usb_hid_device_receive_out(&device, 1, request, sizeof request) ==
           USB_HID_QUEUE_FULL);
    assert(usb_hid_device_queue_in(&device, 1, answer, sizeof answer) ==
           USB_HID_QUEUE_FULL);
    assert(atomic_load(&device.dropped_host_reports) == 1u);
    assert(atomic_load(&device.dropped_app_reports) == 1u);
    for (unsigned i = 0; i < USB_HID_QUEUE_CAPACITY; ++i) {
        assert(usb_hid_device_read_out(&device, &report) == USB_HID_OK);
        assert(report.data[0] == i);
        assert(usb_hid_device_peek_in(&device, &report) == USB_HID_OK);
        assert(report.data[0] == i);
        assert(usb_hid_device_complete_in(&device, true) == USB_HID_OK);
    }
    assert(usb_hid_device_read_out(&device, &report) == USB_HID_QUEUE_EMPTY);
    assert(usb_hid_device_peek_in(&device, &report) == USB_HID_QUEUE_EMPTY);

    assert(usb_hid_device_receive_out(&device, 1, request, sizeof request) ==
           USB_HID_OK);
    usb_hid_device_set_configured(&device, false);
    assert(usb_hid_device_read_out(&device, &report) ==
           USB_HID_NOT_CONFIGURED);
    usb_hid_device_set_configured(&device, true);
    assert(usb_hid_device_read_out(&device, &report) == USB_HID_QUEUE_EMPTY);
    usb_hid_device_deinit(&device);
    assert(usb_hid_device_queue_in(&device, 1, answer, sizeof answer) ==
           USB_HID_NOT_CONFIGURED);
}

static void test_descriptor_fixture(void)
{
    const uint8_t *device_descriptor, *configuration, *report;
    size_t device_length, configuration_length, report_length;
    assert(usb_hid_fixture_descriptor(USB_HID_FIXTURE_DEVICE_DESCRIPTOR,
                                      &device_descriptor, &device_length));
    assert(usb_hid_fixture_descriptor(USB_HID_FIXTURE_CONFIGURATION_DESCRIPTOR,
                                      &configuration, &configuration_length));
    assert(usb_hid_fixture_descriptor(USB_HID_FIXTURE_REPORT_DESCRIPTOR,
                                      &report, &report_length));
    assert(device_length == 18 && device_descriptor[0] == device_length);
    assert(device_descriptor[8] == 0xFF && device_descriptor[9] == 0xFF);
    assert(configuration_length == 41 && configuration[0] == 9);
    assert(configuration[2] + 256u * configuration[3] == configuration_length);
    assert(configuration[18] == 9 && configuration[19] == 0x21);
    assert(configuration[25] == report_length && configuration[26] == 0);
    assert(configuration[27 + 2] == 0x81);
    assert(configuration[34 + 2] == 0x01);
    assert(report_length > 0 && report[report_length - 1] == 0xC0);
    bool has_report_id_one = false;
    unsigned report_counts_32 = 0;
    for (size_t i = 0; i + 1 < report_length; ++i) {
        if (report[i] == 0x85 && report[i + 1] == 1)
            has_report_id_one = true;
        if (report[i] == 0x95 && report[i + 1] == 32)
            ++report_counts_32;
    }
    assert(has_report_id_one && report_counts_32 == 2);
}

int main(void)
{
    test_transport_mailboxes();
    test_descriptor_fixture();
    return 0;
}
