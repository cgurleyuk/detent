/*
 * HID report IDs on the single HID interface. Declared in the report
 * descriptor (usb_descriptors.c) and used by the sender (hid.c) -- one home so
 * the two cannot drift.
 */

#ifndef DETENT_USB_DESCRIPTORS_H
#define DETENT_USB_DESCRIPTORS_H

enum {
    USBD_REPORT_ID_KEYBOARD = 1,
    USBD_REPORT_ID_CONSUMER = 2,
};

#endif /* DETENT_USB_DESCRIPTORS_H */
