#include "usb_hid_ep0.h"
#include "usb_diag_service.h"

#include <assert.h>
#include <string.h>

static UsbEp0Reply setup(UsbHidEp0 *ep0, uint8_t type, uint8_t command,
                         uint16_t value, uint16_t length, uint8_t data[64])
{
    uint8_t packet[8] = {type, command, (uint8_t)value,
                         (uint8_t)(value >> 8), 0, 0,
                         (uint8_t)length, (uint8_t)(length >> 8)};
    return usb_hid_ep0_setup(ep0, packet, data, 64);
}

int main(void)
{
    usb_hid_device_t mailbox;
    UsbHidEp0 ep0;
    uint8_t data[64] = {0};
    usb_hid_ep0_init(&ep0, &mailbox);

    UsbEp0Reply answer = setup(&ep0, 0x80, 6, 0x0100, 18, data);
    assert(answer.action == USB_EP0_DATA_IN && answer.length == 18);
    assert(data[0] == 18 && data[1] == 1 && data[7] == 64);
    assert(data[8] == 0 && data[9] == 0 && data[10] == 1 && data[11] == 0);
    answer = setup(&ep0, 0x80, 6, 0x0200, 64, data);
    assert(answer.action == USB_EP0_DATA_IN && answer.length == 41);
    assert(data[24] == 0x22 && data[29] == 0x81);
    assert(data[31] == USB_RUNTIME_REPORT_BYTES && data[40] == 10);
    answer = setup(&ep0, 0x81, 6, 0x2200, 64, data);
    assert(answer.action == USB_EP0_DATA_IN && answer.length > 20);
    assert(!memchr(data, 0x85, answer.length)); /* No report ID item. */
    uint8_t string_setup[8] = {0x80, 6, 2, 3, 9, 4, 20, 0};
    answer = usb_hid_ep0_setup(&ep0, string_setup, data, sizeof data);
    assert(answer.action == USB_EP0_DATA_IN && answer.length == 20);
    assert(data[2] == 'B' && data[18] == 'D');

    answer = setup(&ep0, 0, 5, 7, 0, data);
    assert(answer.action == USB_EP0_SET_ADDRESS && answer.address == 7);
    answer = setup(&ep0, 0, 9, 1, 0, data);
    assert(answer.action == USB_EP0_STATUS && ep0.configuration == 1);
    answer = setup(&ep0, 0x80, 8, 0, 1, data);
    assert(answer.action == USB_EP0_DATA_IN && data[0] == 1);

    uint8_t request[USB_RUNTIME_REPORT_BYTES] = {0x0F, 2, 0x70, 0x70};
    assert(usb_hid_ep1_out(&ep0, request, sizeof request));
    UsbDiagSnapshot snapshot = {.input_mv = 12000, .output_mv = 4000,
                                .valid_cells = 1, .cells_mv = {4000},
                                .uptime_ms = 1234};
    assert(usb_diag_service_once(&mailbox, &snapshot, NULL) == USB_HID_OK);
    size_t length = 0;
    assert(usb_hid_ep1_in(&ep0, data, sizeof data, &length));
    assert(length == USB_RUNTIME_REPORT_BYTES && data[0] == 0x0F &&
           data[2] == 0x70 && data[length - 1u] == 0u);
    usb_hid_ep1_in_complete(&ep0, true);
    assert(!usb_hid_ep1_in(&ep0, data, sizeof data, &length));

    answer = setup(&ep0, 0x21, 9, 0x0200, sizeof request, data);
    assert(answer.action == USB_EP0_DATA_OUT && answer.length == sizeof request);
    assert(usb_hid_ep0_data_out(&ep0, request, sizeof request));
    assert(usb_diag_service_once(&mailbox, &snapshot, NULL) == USB_HID_OK);
    usb_hid_ep1_in_complete(&ep0, true);

    uint8_t identity[21] = {0x0f, 19, 0x57, 1};
    identity[20] = 0x58;
    answer = setup(&ep0, 0x21, 9, 0x0200, sizeof identity, data);
    assert(answer.action == USB_EP0_DATA_OUT && answer.length == sizeof identity);
    assert(usb_hid_ep0_data_out(&ep0, identity, sizeof identity));
    assert(usb_diag_service_once(&mailbox, &snapshot, NULL) == USB_HID_OK);
    assert(usb_hid_ep1_in(&ep0, data, sizeof data, &length) && data[2] == 0x57);
    assert(memcmp(data + 5, "B6OPEN", 6) == 0);
    usb_hid_ep1_in_complete(&ep0, true);

    request[1] = 64u; /* The wire report is longer than the command limit. */
    assert(!usb_hid_ep1_out(&ep0, request, sizeof request));
    request[1] = 2u;
    request[0] = 0u; /* Legacy updater commands must not reach runtime. */
    assert(!usb_hid_ep1_out(&ep0, request, sizeof request));
    request[0] = 0x0fu;
    answer = setup(&ep0, 0x21, 9, 0x0200, 4u, data);
    assert(answer.action == USB_EP0_DATA_OUT && answer.length == 4u);
    assert(usb_hid_ep0_data_out(&ep0, request, 4u));
    usb_hid_ep0_reset(&ep0);
    assert(ep0.configuration == 0);
    assert(!usb_hid_ep1_in(&ep0, data, sizeof data, &length));
    assert(!usb_hid_ep1_out(&ep0, request, sizeof request));
    answer = setup(&ep0, 0x21, 9, 0x0200, sizeof request, data);
    assert(answer.action == USB_EP0_STALL);
    return 0;
}
