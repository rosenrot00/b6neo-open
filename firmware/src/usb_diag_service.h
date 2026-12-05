#ifndef USB_DIAG_SERVICE_H
#define USB_DIAG_SERVICE_H

#include "usb_diag_protocol.h"
#include "usb_hid_device.h"

/* Application-side dispatcher. Called from the main loop after a coherent
 * sensor snapshot is captured. USB IRQ owns only the report queues. */
usb_hid_result_t usb_diag_service_once(usb_hid_device_t *device,
                                       const UsbDiagSnapshot *snapshot,
                                       UsbDiagControl *control);

#endif
