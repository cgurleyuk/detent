/*
 * USB descriptors for the composite device: CDC console + HID keyboard +
 * the Raspberry Pi vendor reset interface + USB-MIDI.
 *
 * This replaces the SDK's stdio_usb_descriptors.c (compiled out by
 * PICO_STDIO_USB_USE_DEFAULT_DESCRIPTORS=0 in CMakeLists.txt); the CDC, reset
 * and string handling here follow that file so the host-visible CDC behavior
 * is unchanged. pico_stdio_usb still owns all runtime: tusb_init(), the
 * background tud_task() IRQ, and CDC stdio.
 *
 * Callbacks that must NEVER be defined in this project, because pico_usb_reset
 * provides them and shadowing one silently breaks a reset path:
 *   - tud_cdc_line_coding_cb      (1200-baud-touch BOOTSEL)
 *   - tud_descriptor_bos_cb       (MS OS 2.0 descriptor for driverless Windows)
 *   - tud_vendor_control_xfer_cb  (serves the MS OS 2.0 descriptor)
 *   - usbd_app_driver_get_cb      (registers the reset interface class driver)
 */

#include "usb_descriptors.h"

#include "pico/unique_id.h"
#include "pico/usb_reset.h"
#include "tusb.h"

/*
 * Keep the Pi's VID/PID even though this is not a Pico: picotool's device
 * auto-detect whitelists exactly 0x2E8A:0x000A (and :0x0009), so any other pair
 * turns every `picotool reboot` into `picotool reboot --vid 0 ...`. The
 * manufacturer string stays "Raspberry Pi" for the same reason -- the VID is
 * theirs, and claiming otherwise under it would be worse than boring.
 */
#define USBD_VID (0x2E8A)
#define USBD_PID (0x000A)

/*
 * Interface layout. Two hard constraints:
 *   - The CDC function must be first: stdio_usb talks to CDC instance 0 via
 *     the single-port tud_cdc_* aliases, and TinyUSB numbers instances in
 *     descriptor order. This holds forever, including when MIDI is added.
 *   - The reset interface number must equal PICO_USB_RESET_MS_OS_20_DESCRIPTOR_ITF
 *     (pinned in CMakeLists.txt): the MS OS 2.0 descriptor tells Windows which
 *     interface gets WinUSB, and a mismatch binds WinUSB to whatever else sits
 *     there -- keyboard dead on Windows while Linux looks fine.
 *
 * MIDI is therefore appended at 4/5 rather than inserted: the reset interface
 * keeps its number and the pinned CMake define does not move.
 */
#define USBD_ITF_CDC       (0) /* occupies interfaces 0 and 1 */
#define USBD_ITF_HID       (2)
#define USBD_ITF_RPI_RESET (3)
#define USBD_ITF_MIDI      (4) /* AudioControl */
#define USBD_ITF_MIDI_MS   (5) /* MIDIStreaming */
#define USBD_ITF_MAX       (6)

static_assert(USBD_ITF_CDC == 0,
              "stdio_usb is hardwired to CDC instance 0; the console CDC must stay first");
static_assert(USBD_ITF_RPI_RESET == PICO_USB_RESET_MS_OS_20_DESCRIPTOR_ITF,
              "reset interface number must match PICO_USB_RESET_MS_OS_20_DESCRIPTOR_ITF");
/*
 * TUD_MIDI_DESCRIPTOR emits no IAD -- unlike CDC, the two interfaces of the MIDI
 * function are grouped only by the AudioControl header's baInterfaceNr, which
 * the macro hardcodes to (itfnum + 1). So the pair must stay adjacent, and MIDI
 * must stay the last function: anything inserted between 4 and 5 later would
 * split the function on Windows while Linux still looks fine.
 */
static_assert(USBD_ITF_MIDI + 1 == USBD_ITF_MIDI_MS,
              "the MIDI AudioControl and MIDIStreaming interfaces must be adjacent");

/* Same CDC endpoints as the SDK's descriptors, to minimize the host-visible
 * delta from the bring-up firmware. */
#define USBD_CDC_EP_CMD          (0x81)
#define USBD_CDC_EP_OUT          (0x02)
#define USBD_CDC_EP_IN           (0x82)
#define USBD_CDC_CMD_MAX_SIZE    (8)
#define USBD_CDC_IN_OUT_MAX_SIZE (64)

#define USBD_HID_EP_IN (0x83)

/* Bulk, 64 bytes: the full-speed maximum, and what every USB-MIDI 1.0 device
 * uses. Each 4-byte packet carries one MIDI message. */
#define USBD_MIDI_EP_OUT   (0x04)
#define USBD_MIDI_EP_IN    (0x84)
#define USBD_MIDI_EP_SIZE  (64)

#define USBD_STR_0         (0x00)
#define USBD_STR_MANUF     (0x01)
#define USBD_STR_PRODUCT   (0x02)
#define USBD_STR_SERIAL    (0x03)
#define USBD_STR_CDC       (0x04)
#define USBD_STR_HID       (0x05)
#define USBD_STR_RPI_RESET (0x06)
#define USBD_STR_MIDI      (0x07)

/* Report IDs live in usb_descriptors.h, shared with the sender in hid.c. */
static const uint8_t usbd_hid_report_desc[] = {
    TUD_HID_REPORT_DESC_KEYBOARD(HID_REPORT_ID(USBD_REPORT_ID_KEYBOARD)),
    TUD_HID_REPORT_DESC_CONSUMER(HID_REPORT_ID(USBD_REPORT_ID_CONSUMER)),
};

#define USBD_DESC_LEN                                                          \
    (TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN + TUD_HID_DESC_LEN +               \
     TUD_RPI_RESET_DESC_LEN + TUD_MIDI_DESC_LEN)

/* Note: descriptors returned from callbacks must outlive the transfer, hence
 * everything here is static const. */

static const tusb_desc_device_t usbd_desc_device = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    /*
     * 0x0210 is required because pico_usb_reset provides an MS OS 2.0 BOS
     * descriptor (PICO_USB_RESET_SUPPORT_MS_OS_20_DESCRIPTOR defaults on).
     * The pairing is strict both ways on Windows: 0x0210 without a BOS
     * descriptor fails enumeration, 0x0200 with one means it is never read
     * and the reset interface gets no driver.
     */
    .bcdUSB = 0x0210,
    /* MISC/COMMON/IAD: the standard "look at the IADs" triple for a composite
     * device with a multi-interface CDC function. */
    .bDeviceClass = TUSB_CLASS_MISC,
    .bDeviceSubClass = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = USBD_VID,
    .idProduct = USBD_PID,
    .bcdDevice = 0x0100,
    .iManufacturer = USBD_STR_MANUF,
    .iProduct = USBD_STR_PRODUCT,
    .iSerialNumber = USBD_STR_SERIAL,
    .bNumConfigurations = 1,
};

static const uint8_t usbd_desc_cfg[USBD_DESC_LEN] = {
    /* Bus-powered, 250 mA -- same as the SDK's default descriptors. */
    TUD_CONFIG_DESCRIPTOR(1, USBD_ITF_MAX, USBD_STR_0, USBD_DESC_LEN, 0, 250),

    TUD_CDC_DESCRIPTOR(USBD_ITF_CDC, USBD_STR_CDC, USBD_CDC_EP_CMD,
        USBD_CDC_CMD_MAX_SIZE, USBD_CDC_EP_OUT, USBD_CDC_EP_IN, USBD_CDC_IN_OUT_MAX_SIZE),

    /*
     * PROTOCOL_NONE, not boot keyboard: the boot protocol forbids report IDs,
     * which the two-report layout above needs, and typing in a BIOS is not a
     * goal for a macro pad. bInterval 1 ms matches the 1 kHz matrix scan --
     * a slower HID poll would only add latency on top of it.
     */
    TUD_HID_DESCRIPTOR(USBD_ITF_HID, USBD_STR_HID, HID_ITF_PROTOCOL_NONE,
        sizeof(usbd_hid_report_desc), USBD_HID_EP_IN, CFG_TUD_HID_EP_BUFSIZE, 1),

    TUD_RPI_RESET_DESCRIPTOR(USBD_ITF_RPI_RESET, USBD_STR_RPI_RESET),

    /* One virtual cable, in and out. The OUT (host to device) direction is not
     * a feature yet -- midi.c drains and discards it, because an unread bulk
     * OUT endpoint NAKs forever and a DAW sending clock would notice. */
    TUD_MIDI_DESCRIPTOR(USBD_ITF_MIDI, USBD_STR_MIDI,
        USBD_MIDI_EP_OUT, USBD_MIDI_EP_IN, USBD_MIDI_EP_SIZE),
};

/* The array is sized [USBD_DESC_LEN], so a descriptor block added without
 * updating USBD_DESC_LEN truncates at compile time rather than shipping a
 * lying wTotalLength (which fails enumeration cryptically). */
static_assert(sizeof(usbd_desc_cfg) == USBD_DESC_LEN,
              "config descriptor length mismatch");

static char usbd_serial_str[PICO_UNIQUE_BOARD_ID_SIZE_BYTES * 2 + 1];

static const char *const usbd_desc_str[] = {
    [USBD_STR_MANUF] = "Raspberry Pi",
    [USBD_STR_PRODUCT] = "detent",
    [USBD_STR_SERIAL] = usbd_serial_str,
    [USBD_STR_CDC] = "detent CDC",
    [USBD_STR_HID] = "detent HID",
    [USBD_STR_RPI_RESET] = "Reset",
    [USBD_STR_MIDI] = "detent MIDI",
};

const uint8_t *tud_descriptor_device_cb(void) {
    return (const uint8_t *)&usbd_desc_device;
}

const uint8_t *tud_descriptor_configuration_cb(__unused uint8_t index) {
    return usbd_desc_cfg;
}

#define USBD_DESC_STR_MAX (20)

const uint16_t *tud_descriptor_string_cb(uint8_t index, __unused uint16_t langid) {
    static uint16_t desc_str[USBD_DESC_STR_MAX];

    /* The serial is the flash's unique ID, fetched lazily on first request. */
    if (!usbd_serial_str[0]) {
        pico_get_unique_board_id_string(usbd_serial_str, sizeof(usbd_serial_str));
    }

    uint8_t len;
    if (index == 0) {
        desc_str[1] = 0x0409; /* English (US) */
        len = 1;
    } else {
        if (index >= sizeof(usbd_desc_str) / sizeof(usbd_desc_str[0])) {
            return NULL;
        }
        const char *str = usbd_desc_str[index];
        for (len = 0; len < USBD_DESC_STR_MAX - 1 && str[len]; ++len) {
            desc_str[1 + len] = (uint16_t)str[len];
        }
    }

    /* First byte is the total length (header included), second the type. */
    desc_str[0] = (uint16_t)((TUSB_DESC_STRING << 8) | (2 * len + 2));

    return desc_str;
}

const uint8_t *tud_hid_descriptor_report_cb(__unused uint8_t instance) {
    return usbd_hid_report_desc;
}

uint16_t tud_hid_get_report_cb(__unused uint8_t instance, __unused uint8_t report_id,
                               __unused hid_report_type_t report_type,
                               __unused uint8_t *buffer, __unused uint16_t reqlen) {
    /* Nothing to report yet; 0 stalls the request. */
    return 0;
}

void tud_hid_set_report_cb(__unused uint8_t instance, __unused uint8_t report_id,
                           __unused hid_report_type_t report_type,
                           __unused const uint8_t *buffer, __unused uint16_t bufsize) {
    /* Will receive keyboard LED output reports; nothing cares yet. */
}
