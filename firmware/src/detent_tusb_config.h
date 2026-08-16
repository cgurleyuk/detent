/*
 * TinyUSB feature configuration for the composite device (CDC + HID + reset +
 * MIDI).
 *
 * Injected via CFG_TUSB_CONFIG_FILE (see CMakeLists.txt), which makes
 * tusb_option.h include this file INSTEAD of the SDK's
 * pico_stdio_usb/include/tusb_config.h -- it replaces that file, it does not
 * augment it, so everything the device needs must be enabled here.
 *
 * Deliberately absent: CFG_TUSB_MCU, CFG_TUSB_OS and CFG_TUSB_DEBUG. TinyUSB's
 * rp2040 family.cmake passes those as compile definitions (OPT_MCU_RP2040,
 * OPT_OS_PICO, and the LOG level); defining them here would either conflict or
 * silently drop OPT_OS_PICO, which is what makes TinyUSB's locking agree with
 * the stdio_usb mutex.
 */

#ifndef DETENT_TUSB_CONFIG_H
#define DETENT_TUSB_CONFIG_H

/*
 * The legacy spelling, not CFG_TUD_ENABLED: stdio_usb.c calls the argument-less
 * tusb_init(), whose compatibility shim static_asserts that CFG_TUSB_RHPORT0_MODE
 * is defined to know which mode the port runs in.
 */
#define CFG_TUSB_RHPORT0_MODE (OPT_MODE_DEVICE)

#define CFG_TUD_CDC 1
/* 64 = full-speed bulk max packet; same values the SDK's stdio config uses. */
#define CFG_TUD_CDC_RX_BUFSIZE 64
#define CFG_TUD_CDC_TX_BUFSIZE 64
#define CFG_TUD_CDC_EP_BUFSIZE 64

/*
 * Two HID interfaces: instance 0 is the keyboard, instance 1 is the config
 * protocol's raw interface. TinyUSB assigns instances in descriptor order, and
 * hid.c uses the single-instance tud_hid_* aliases, which are instance 0 -- so
 * the keyboard must stay the first HID function in usb_descriptors.c.
 */
#define CFG_TUD_HID 2

/*
 * One 64-byte protocol frame. This macro is global to every HID instance rather
 * than per-interface -- the driver gives each instance three buffers of this
 * size -- so raising it for the config interface costs the keyboard 96 bytes of
 * RAM it does not use, and would also have moved the keyboard's endpoint size
 * if usb_descriptors.c still spelled it this way. It does not; see
 * USBD_HID_EP_SIZE there, which stays at the 16 that covers the 9-byte keyboard
 * report and the consumer report.
 */
#define CFG_TUD_HID_EP_BUFSIZE 64

#define CFG_TUD_MIDI 1
/* 64 = full-speed bulk max packet, same as the CDC data endpoints. The TX FIFO
 * holds 16 of the 4-byte USB-MIDI packets, which is the backlog a stalled host
 * can absorb before midi.c starts counting drops. */
#define CFG_TUD_MIDI_RX_BUFSIZE 64
#define CFG_TUD_MIDI_TX_BUFSIZE 64
#define CFG_TUD_MIDI_EP_BUFSIZE 64

/*
 * Looks wrong next to a vendor-specific interface in usb_descriptors.c, but is
 * required: the reset interface is served by pico_usb_reset's private app class
 * driver, and its tud_vendor_control_xfer_cb would collide with the one in
 * TinyUSB's vendor class if this were enabled.
 */
#define CFG_TUD_VENDOR 0

#endif /* DETENT_TUSB_CONFIG_H */
