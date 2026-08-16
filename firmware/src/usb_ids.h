/*
 * USB identity: the numbers a host needs to find this board and open the config
 * interface.
 *
 * A fourth host-parsable header after config.h, storage.h and proto.h, and it
 * exists for the same reason -- scripts/detent_proto.py and the desktop app both
 * have to know these, and protocol/gen_constants.c emits them from here so that
 * nobody hand-copies them into a second language. So: no SDK or TinyUSB
 * includes, and nothing here that a plain host compiler cannot read.
 *
 * Definitions live here; the assertions that tie them to TinyUSB and to the SDK
 * stay in usb_descriptors.c, where those headers are available. Splitting them
 * that way is deliberate -- the checks are worth more where the things being
 * checked against actually exist.
 */

#ifndef DETENT_USB_IDS_H
#define DETENT_USB_IDS_H

/*
 * Keep the Pi's VID/PID even though this is not a Pico: picotool's device
 * auto-detect whitelists exactly 0x2E8A:0x000A (and :0x0009), so any other pair
 * turns every `picotool reboot` into `picotool reboot --vid 0 ...`. The
 * manufacturer string stays "Raspberry Pi" for the same reason -- the VID is
 * theirs, and claiming otherwise under it would be worse than boring.
 *
 * The cost is that these identify every other Pico too, so a host cannot use
 * them alone to decide it has found a detent. The config protocol's HELLO is
 * the arbiter; see proto.h.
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
 * keeps its number and the pinned CMake define does not move. The config
 * protocol's HID interface is appended after MIDI for the same reason.
 */
#define USBD_ITF_CDC       (0) /* occupies interfaces 0 and 1 */
#define USBD_ITF_HID       (2)
#define USBD_ITF_RPI_RESET (3)
#define USBD_ITF_MIDI      (4) /* AudioControl */
#define USBD_ITF_MIDI_MS   (5) /* MIDIStreaming */
#define USBD_ITF_RAWHID    (6) /* the config protocol */
#define USBD_ITF_MAX       (7)

/*
 * The config interface's usage page and usage. Vendor-defined, which is the
 * whole reason the protocol got its own interface: Windows and macOS refuse
 * user-mode access to keyboard collections, and no OS has an opinion about this
 * page. See proto.h.
 *
 * These are recorded here rather than chosen here -- TinyUSB's
 * TUD_HID_REPORT_DESC_GENERIC_INOUT emits exactly this pair, and
 * usb_descriptors.c static_asserts the page against TinyUSB's own
 * HID_USAGE_PAGE_VENDOR so this copy cannot drift from the descriptor a host
 * will actually read.
 */
#define USBD_RAWHID_USAGE_PAGE (0xFF00)
#define USBD_RAWHID_USAGE      (0x01)

#endif /* DETENT_USB_IDS_H */
