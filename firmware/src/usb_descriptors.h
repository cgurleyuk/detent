/*
 * HID report IDs and HID instance numbers. Declared in the report descriptors
 * (usb_descriptors.c) and used by the senders (hid.c, rawhid.c) -- one home so
 * the two cannot drift.
 */

#ifndef DETENT_USB_DESCRIPTORS_H
#define DETENT_USB_DESCRIPTORS_H

/* Report IDs on the keyboard interface. The raw config interface declares no
 * report ID at all, which is why its frames are 64 bytes and not 63. */
enum {
    USBD_REPORT_ID_KEYBOARD = 1,
    USBD_REPORT_ID_CONSUMER = 2,
};

/*
 * HID *instances*, which are not interface numbers. TinyUSB hands them out in
 * descriptor order -- hidd_open() claims the first free slot as it walks the
 * configuration descriptor -- so this enum is true only as long as the keyboard
 * stays the first HID function in usbd_desc_cfg[]. That matters more than it
 * looks: hid.c uses the single-instance tud_hid_* aliases, which are hardwired
 * to instance 0, so reordering the two HID descriptor blocks would quietly send
 * keystrokes out the config endpoint.
 */
enum {
    USBD_HID_ITF_KEYBOARD = 0,
    USBD_HID_ITF_RAWHID = 1,
};

#endif /* DETENT_USB_DESCRIPTORS_H */
