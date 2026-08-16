/**
 * The WebHID implementation of `Transport`.
 *
 * The firmware's config interface is a vendor usage page (0xFF00), usage 0x01,
 * with a 64-byte Input report and a 64-byte Output report and **no report ID**.
 * That shape is what makes this possible at all: Windows and macOS both refuse
 * user-mode access to keyboard and mouse collections, and a vendor page is the
 * one thing no OS claims. `firmware/src/proto.h` says so at the top, and
 * `usb_descriptors.c` names WebHID as an intended client.
 *
 * No report ID means report ID **0** here: `sendReport(0, data)`, and incoming
 * events arrive with `reportId === 0`.
 *
 * Requirements a caller has to satisfy, none of which this file can fix:
 *   - A secure context. `https://` or `localhost`; `file://` is not one, so
 *     opening the built page straight off disk gives `navigator.hid === undefined`.
 *   - A user gesture. `requestDevice` must be called from a click. There is no
 *     way to reconnect silently on page load the first time; after the user has
 *     granted a device once, `getDevices()` returns it without a prompt.
 *   - On Linux, permission on the hidraw node. Chrome opens `/dev/hidrawN` like
 *     anything else, so it needs the same udev rule `scripts/detent_proto.py`
 *     documents.
 */

import { PID, RAWHID_INTERFACE, USAGE, USAGE_PAGE, VID } from "./constants";
import { TransportError, type Transport } from "./transport";

/*
 * Minimal WebHID declarations. TypeScript's DOM lib does not carry them, and
 * pulling a package in for four interfaces would be a dependency to keep pinned
 * for no gain. Only what this file touches is declared.
 */
interface HIDCollectionInfo {
  usagePage?: number;
  usage?: number;
}

interface HIDDevice extends EventTarget {
  readonly opened: boolean;
  readonly productName: string;
  readonly collections: readonly HIDCollectionInfo[];
  open(): Promise<void>;
  close(): Promise<void>;
  /* The real signature takes a BufferSource, but that resolves to a view over
   * a plain ArrayBuffer, and a Uint8Array is typed over ArrayBufferLike --
   * which includes SharedArrayBuffer and so does not satisfy it. Narrowing the
   * declaration to what this file actually passes is both accurate and simpler
   * than casting at the call site. */
  sendReport(reportId: number, data: Uint8Array): Promise<void>;
}

interface HIDInputReportEvent extends Event {
  readonly device: HIDDevice;
  readonly reportId: number;
  readonly data: DataView;
}

interface HIDDeviceFilter {
  vendorId?: number;
  productId?: number;
  usagePage?: number;
  usage?: number;
}

interface HID extends EventTarget {
  getDevices(): Promise<HIDDevice[]>;
  requestDevice(options: { filters: HIDDeviceFilter[] }): Promise<HIDDevice[]>;
}

function hid(): HID {
  const api = (navigator as unknown as { hid?: HID }).hid;
  if (!api) {
    throw new TransportError(
      "WebHID is unavailable. It needs a Chromium browser (Chrome, Edge, Brave) " +
        "on a secure origin -- https or localhost. Firefox and Safari do not " +
        "implement it, and file:// is not a secure context.",
    );
  }
  return api;
}

/** True if this browser could possibly work, for a friendlier landing page. */
export function webhidSupported(): boolean {
  return typeof navigator !== "undefined" && "hid" in navigator;
}

/*
 * Filter on the usage page as well as VID/PID.
 *
 * VID/PID alone are the stock Pico ones (see firmware/src/usb_ids.h), so they
 * match plenty of boards that are not this one, and this device exposes several
 * collections of its own. The usage page narrows the chooser to the config
 * interface. It still is not proof -- a HELLO round trip is what actually
 * establishes that this is a detent, which is exactly what `client.hello()` is
 * for.
 */
const FILTERS: HIDDeviceFilter[] = [
  { vendorId: VID, productId: PID, usagePage: USAGE_PAGE, usage: USAGE },
];

function hasConfigCollection(device: HIDDevice): boolean {
  return device.collections.some((c) => c.usagePage === USAGE_PAGE && c.usage === USAGE);
}

/**
 * Prompt the user to pick a board. Must be called from a user gesture; browsers
 * reject it otherwise, and the rejection is indistinguishable from the user
 * cancelling.
 */
export async function requestDevice(): Promise<WebHIDTransport | null> {
  const devices = await hid().requestDevice({ filters: FILTERS });
  const device = devices.find(hasConfigCollection) ?? devices[0];
  if (!device) {
    return null; // the user dismissed the chooser
  }
  return open(device);
}

/**
 * Devices the user has already granted, openable with no prompt. This is what
 * makes a reload seamless on a return visit.
 */
export async function grantedDevices(): Promise<HIDDevice[]> {
  if (!webhidSupported()) {
    return [];
  }
  return (await hid().getDevices()).filter(hasConfigCollection);
}

export async function open(device: HIDDevice): Promise<WebHIDTransport> {
  if (!device.opened) {
    try {
      await device.open();
    } catch (cause) {
      throw new TransportError(
        `cannot open the device: ${String(cause)}. On Linux this is usually the ` +
          `hidraw permission -- see the udev rule in scripts/detent_proto.py.`,
        { cause },
      );
    }
  }
  return new WebHIDTransport(device);
}

export class WebHIDTransport implements Transport {
  readonly label: string;

  #device: HIDDevice;
  #receive: ((frame: Uint8Array) => void) | null = null;
  #onInput: (event: Event) => void;

  constructor(device: HIDDevice) {
    this.#device = device;
    this.label = device.productName || `${VID.toString(16)}:${PID.toString(16)}`;

    this.#onInput = (event: Event) => {
      const report = event as HIDInputReportEvent;
      // The config interface declares no report ID, which WebHID surfaces as 0.
      // Anything else came from one of the board's other collections and is not
      // ours; dropping it silently is correct, not defensive.
      if (report.reportId !== 0 || !this.#receive) {
        return;
      }
      const { buffer, byteOffset, byteLength } = report.data;
      this.#receive(new Uint8Array(buffer, byteOffset, byteLength));
    };
    device.addEventListener("inputreport", this.#onInput);
  }

  setReceiver(receive: (frame: Uint8Array) => void): void {
    this.#receive = receive;
  }

  async send(frame: Uint8Array): Promise<void> {
    try {
      await this.#device.sendReport(0, frame);
    } catch (cause) {
      throw new TransportError(`send failed: ${String(cause)}`, { cause });
    }
  }

  async close(): Promise<void> {
    this.#device.removeEventListener("inputreport", this.#onInput);
    this.#receive = null;
    if (this.#device.opened) {
      await this.#device.close();
    }
  }
}

/** Exported only so the UI can show which interface it expects, in a diagnostic. */
export const EXPECTED_INTERFACE = RAWHID_INTERFACE;
