#include "usb_diag_service.h"

usb_hid_result_t usb_diag_service_once(usb_hid_device_t *device,
                                       const UsbDiagSnapshot *snapshot,
                                       UsbDiagControl *control)
{
    if (!device || !snapshot) return USB_HID_BAD_ARGUMENT;
    usb_hid_report_t incoming;
    usb_hid_result_t result = usb_hid_device_read_out(device, &incoming);
    if (result != USB_HID_OK) return result;
    /* Report ID 0 is used by the observed identity query, while our
     * diagnostic snapshot can use ID 1. Unsupported requests are discarded
     * without changing charger state. */
    if (incoming.report_id > 1u) return USB_HID_BAD_ARGUMENT;
    uint8_t reply[USB_DIAG_FRAME_MAX];
    size_t reply_length = 0u;
    UsbDiagResult handled = usb_diag_handle(
        incoming.data, incoming.length, snapshot,
        reply, sizeof reply, &reply_length, control);
    if (handled != USB_DIAG_OK && handled != USB_DIAG_CONTROL_REQUEST)
        return USB_HID_BAD_ARGUMENT;
    if (!reply_length) return USB_HID_OK;
    result = usb_hid_device_queue_in(device, 1u, reply, reply_length);
    if (result != USB_HID_OK && control &&
        (control->command == USB_DIAG_COMMAND_START ||
         control->command == USB_DIAG_COMMAND_RESISTANCE ||
         control->command == USB_DIAG_COMMAND_PROGRAM_OPTIONS))
        control->command = 0u;
    return result;
}
