#!/usr/bin/env python3
"""
Host side of the detent config protocol -- and the protocol's test harness.

This is the script roadmap step 6 is tested with, and it stays as the harness
forever: the desktop app in step 7 is a second implementation of what is in
here, and `selftest` is what says whether the firmware still honors the wire
contract.

    pip install hidapi

Linux (including WSL2 with the board attached via usbipd-win) needs device
permission. Install this udev rule and replug, or run as root:

    # /etc/udev/rules.d/99-detent.rules
    SUBSYSTEM=="hidraw", ATTRS{idVendor}=="2e8a", ATTRS{idProduct}=="000a", \
        MODE="0660", TAG+="uaccess"
    SUBSYSTEM=="usb", ATTRS{idVendor}=="2e8a", ATTRS{idProduct}=="000a", \
        MODE="0660", TAG+="uaccess"

Both subsystems on purpose: a hidraw-backed hidapi opens /dev/hidrawN, while a
libusb-backed one opens the USB device node and never touches hidraw at all.
Which backend a given `pip install hidapi` gave you is not visible until
something fails to open -- the tell is the path in `list`, `/dev/hidrawN` for
hidraw against `1-1:1.6` for libusb. Under WSL, `TAG+="uaccess"` may do nothing
(it wants systemd-logind seat management); use MODE="0666" there.

A rule only fires when a device appears, so after writing it either replug or
run `sudo udevadm control --reload && sudo udevadm trigger`.

Windows needs neither, and no administrator: the config interface is a plain
vendor-usage HID device. Run the same script with `py detent_proto.py ...`.

    detent_proto.py list                 what it can see, and why it picked one
    detent_proto.py hello                the handshake, decoded
    detent_proto.py dump                 the config, in the console's `d` format
    detent_proto.py dump --slot 2        the same for a stored slot, not loaded
    detent_proto.py bind 0 r0c0 key 0x1e rebind one cell and apply it
    detent_proto.py write p.detent --slot 2  edit a slot the board is not running
    detent_proto.py selftest             the whole contract, refusals included

Everything here that parses a number, names an input, or prints a binding uses
exactly the console's vocabulary. That is deliberate: `dump` output and `d`
output should be diffable, and a spec pasted from either must work in both.
"""

import argparse
import binascii
import json
import pathlib
import struct
import sys
import time

try:
    import hid
except ImportError:
    # Deferred rather than fatal here, so the decoding and formatting in this
    # file stay importable and testable on a machine with no board attached.
    hid = None


def require_hid():
    if hid is None:
        raise SystemExit("no hidapi -- pip install hidapi")
    return hid


class HidDev:
    """One open HID device, over either of the two `hid` modules on PyPI.

    Both `hidapi` (cython: hid.device() then open_path) and `hid` (trezor:
    hid.Device(path=...)) install a module named `hid`, and they disagree on
    how a device is opened and on what a zero read timeout means -- cython's
    read() with timeout 0 calls the *blocking* hid_read and never returns on a
    silent device. Hence: every read here passes an explicit positive timeout,
    and nothing outside this class cares which package is installed.
    """

    def __init__(self, path):
        mod = require_hid()
        if hasattr(mod, "Device"):
            self._dev = mod.Device(path=path)
        else:
            self._dev = mod.device()
            self._dev.open_path(path)

    def write(self, data):
        return self._dev.write(data)

    def read(self, size, timeout_ms):
        got = self._dev.read(size, max(1, int(timeout_ms)))
        return bytes(got) if got else b""

    def close(self):
        self._dev.close()

# --- Wire constants, generated from the firmware headers ------------------
#
# Read from protocol/constants.json rather than typed here. That file is
# produced by protocol/gen_constants.c, which #includes the real config.h,
# storage.h, proto.h and usb_ids.h and prints sizeof and offsetof, so the
# numbers come from the compiler that builds the firmware. scripts/check.sh
# regenerates it and fails on any drift.
#
# This used to be a hand-maintained block, and it was only partly self-checking:
# hello() compares four scalars against the device, but nothing on the wire
# reports a *field offset*. A rearrangement inside detent_config_t that
# preserved its size would have passed the handshake and then written 3288 bytes
# into the wrong places. See protocol/README.md.

_CONSTANTS = pathlib.Path(__file__).resolve().parent.parent / "protocol" / "constants.json"

try:
    _C = json.loads(_CONSTANTS.read_text())
except OSError as exc:
    raise SystemExit(
        f"cannot read {_CONSTANTS}: {exc}\n"
        "Regenerate it with: ./scripts/gen_constants.sh > protocol/constants.json")

_USB, _PROTO, _CFG, _STORAGE, _ENUM = (
    _C["usb"], _C["proto"], _C["config"], _C["storage"], _C["enums"])
_BOARD = _C["board"]

INFO_OFF = _PROTO["info"]

# Which board this checkout's constants describe. Everything else here is
# board-independent wire vocabulary; the geometry under _CFG is not, because
# CONFIG_KEYS and ENC_COUNT size the binding tables. Read board_model /
# board_caps from hello() to learn what is actually on the end of the cable.
BOARD_MODEL = _BOARD["BOARD_MODEL"]
BOARD_NAME = _BOARD["BOARD_NAME"]

# proto_info_t.board_caps: which optional inputs a board really has. An unset
# bit means "not present". The enc_sw binding table exists in every config --
# removing those bytes would move every offset after them -- so the config
# cannot answer this and the handshake has to.
CAP_ENC_SW = _PROTO["PROTO_CAP_ENC_SW"]

VID, PID = _USB["USBD_VID"], _USB["USBD_PID"]

# The usage page the config interface declares. Vendor-defined, so that no OS
# claims the collection for itself the way they claim keyboards.
USAGE_PAGE = _USB["USBD_RAWHID_USAGE_PAGE"]
USAGE = _USB["USBD_RAWHID_USAGE"]
RAWHID_INTERFACE = _USB["USBD_ITF_RAWHID"]

PROTO_VERSION = _PROTO["PROTO_VERSION"]
FRAME_SIZE = _PROTO["PROTO_FRAME_SIZE"]
HEADER_SIZE = _PROTO["PROTO_HEADER_SIZE"]
DATA_SIZE = _PROTO["PROTO_DATA_SIZE"]
CHUNKS = _PROTO["PROTO_CHUNKS"]

CONFIG_VERSION = _CFG["CONFIG_VERSION"]
CONFIG_SIZE = _CFG["CONFIG_SIZE"]
CONFIG_MAGIC = _CFG["CONFIG_MAGIC"]

MODE_COUNT = _CFG["MODE_COUNT"]
CONFIG_KEYS = _CFG["CONFIG_KEYS"]
MATRIX_COLS = _CFG["MATRIX_COLS"]
ENC_COUNT = _CFG["ENC_COUNT"]
MACRO_SLOTS = _CFG["MACRO_SLOTS"]
MACRO_STEPS = _CFG["MACRO_STEPS"]
# A macro step is wider than a binding cell -- it carries both ends of a random
# MACRO_DELAY range. Read the stride rather than assuming the two agree.
SIZEOF_MACRO_STEP = _CFG["SIZEOF_MACRO_STEP"]
SLOT_NONE = _CFG["CONFIG_SLOT_NONE"]
MODE_CYCLE = _CFG["MODE_CYCLE"]
# ACTION_SLOT's sentinels. SLOT_NEXT is 255, the same number as SLOT_NONE above,
# which is a collision of two unrelated namespaces and not a shared meaning.
SLOT_NEXT = _CFG["SLOT_NEXT"]
SLOT_PREV = _CFG["SLOT_PREV"]
STORAGE_SLOTS = _STORAGE["STORAGE_SLOTS"]
STORAGE_NAME_LEN = _STORAGE["STORAGE_NAME_LEN"]

# Field offsets within detent_config_t.
_OFF = _CFG["offsets"]
OFF_KEY = _OFF["OFF_KEY"]
OFF_ENC_CW = _OFF["OFF_ENC_CW"]
OFF_ENC_CCW = _OFF["OFF_ENC_CCW"]
OFF_ENC_SW = _OFF["OFF_ENC_SW"]
OFF_DEFAULT_MODE = _OFF["OFF_DEFAULT_MODE"]
OFF_RESERVED = _OFF["OFF_RESERVED"]
OFF_MACRO = _OFF["OFF_MACRO"]

# Verb name -> wire value, from enum proto_cmd. The short names are this
# script's command line, so they are derived rather than restated: PROTO_CMD_
# comes off and the rest lowercases to exactly what the CLI accepts.
CMD = {name[len("PROTO_CMD_"):].lower(): value
       for name, value in _ENUM["proto_cmd"].items()}

# Wire value -> the name proto.h gives it, for error messages.
STATUS = {value: name[len("PROTO_"):] for name, value in _ENUM["proto_status"].items()}
STATUS_CODE = {name[len("PROTO_"):]: value for name, value in _ENUM["proto_status"].items()}
OK = STATUS_CODE["OK"]
STATUS_INVALID = STATUS_CODE["ERR_INVALID"]  # the one that carries a config_fault_t

# Values generated, wording local. The prose is for humans reading an error and
# has no counterpart in the firmware, so only the numbers are worth generating.
_FAULT_CODE = _ENUM["config_fault_code"]
FAULT = {
    _FAULT_CODE["CONFIG_FAULT_NONE"]: "none",
    _FAULT_CODE["CONFIG_FAULT_HEADER"]: "header",
    _FAULT_CODE["CONFIG_FAULT_ACTION_TYPE"]: "action type",
    _FAULT_CODE["CONFIG_FAULT_ACTION_ARG"]: "action argument",
    _FAULT_CODE["CONFIG_FAULT_MACRO_OP"]: "macro op",
    _FAULT_CODE["CONFIG_FAULT_MACRO_ARG"]: "macro argument",
    _FAULT_CODE["CONFIG_FAULT_SETTING"]: "setting",
    _FAULT_CODE["CONFIG_FAULT_RESERVED"]: "reserved byte",
}

# Short names, keyed off the generated wire values. These words are the console's
# `bind` grammar, not data from the firmware -- protocol/README.md explains why
# the grammar stays reimplemented per language while its numbers do not.
ACTION = {name[len("ACTION_"):]: value for name, value in _ENUM["action_type"].items()}
MACRO_OP = {name[len("MACRO_"):]: value for name, value in _ENUM["macro_op"].items()}

ACTION_NAMES = {
    ACTION["NONE"]: "none",
    ACTION["KEY"]: "key",
    ACTION["CONSUMER"]: "cons",
    ACTION["MACRO"]: "macro",
    ACTION["MIDI_NOTE"]: "note",
    ACTION["MIDI_CC"]: "cc",
    ACTION["MODE"]: "mode",
    ACTION["SLOT"]: "slot",
}

# The four verbs that erase and program a flash sector. Each stalls the device
# for ~50 ms with interrupts off, and no response can leave during that.
SLOW_VERBS = {"save", "use", "erase", "name", "slot_write"}
SLOW_TIMEOUT_MS = 1500
FAST_TIMEOUT_MS = 250


class ProtoError(Exception):
    def __init__(self, verb, status, fault=None):
        self.status, self.fault = status, fault
        text = f"{verb}: {STATUS.get(status, hex(status))}"
        if fault:
            text += f" ({FAULT.get(fault[0], fault[0])} at offset {fault[1]})"
        super().__init__(text)


# --- Transport ------------------------------------------------------------

class Detent:
    """One open config interface. Strictly synchronous: one request, one reply."""

    def __init__(self, dev, path, verbose=False):
        self.dev = dev
        self.path = path
        self.verbose = verbose
        self._seq = 0

    def close(self):
        # Idempotent: selftest reopens the device across a replug, which leaves
        # the caller holding a handle it will close again on the way out.
        if self.dev is not None:
            self.dev.close()
            self.dev = None

    def _drain(self):
        """Discard anything left over from a previous, abandoned exchange."""
        while self.dev.read(FRAME_SIZE, 1):
            pass

    def request(self, verb, arg=0, data=b"", flags=0, raw_cmd=None, expect=OK):
        cmd = CMD[verb] if raw_cmd is None else raw_cmd
        self._seq = (self._seq + 1) & 0xFF
        seq = self._seq

        if len(data) > DATA_SIZE:
            raise ValueError(f"{len(data)} bytes does not fit a frame")
        frame = struct.pack("<BBBBHH", cmd, seq, 0, flags, arg, len(data))
        frame += data.ljust(DATA_SIZE, b"\0")

        self._drain()
        # Byte 0 is hidapi's report-number slot. The device declares no report
        # ID, so it must be 0 and is stripped before anything reaches the wire.
        self.dev.write(b"\0" + frame)

        timeout = SLOW_TIMEOUT_MS if verb in SLOW_VERBS else FAST_TIMEOUT_MS
        deadline = time.monotonic() + timeout / 1000.0
        while time.monotonic() < deadline:
            got = self.dev.read(FRAME_SIZE, int(timeout))
            if not got:
                continue
            r_cmd, r_seq, r_status, r_flags, r_arg, r_len = struct.unpack_from(
                "<BBBBHH", bytes(got))
            if r_seq != seq:
                # An answer to a request we already gave up on. Discarding it
                # here is the whole reason the frame carries a sequence number:
                # without it every timeout leaves the channel one frame out of
                # phase, and the next reply looks like corruption.
                if self.verbose:
                    print(f"  (dropped stale reply seq={r_seq})", file=sys.stderr)
                continue

            payload = bytes(got)[HEADER_SIZE:HEADER_SIZE + r_len]
            if self.verbose:
                print(f"  {verb} -> {STATUS.get(r_status, hex(r_status))} "
                      f"arg={r_arg} len={r_len}", file=sys.stderr)
            if expect is not None and r_status != expect:
                fault = None
                if r_status == STATUS_INVALID and r_len >= 4:
                    fault = struct.unpack_from("<HH", payload)
                raise ProtoError(verb, r_status, fault)
            return r_status, r_arg, payload

        raise TimeoutError(f"{verb}: no reply in {timeout} ms")

    # --- Verbs ---

    def hello(self, check=True):
        _, _, data = self.request("hello")
        info = decode_info(data)
        if check:
            mismatches = [
                (n, got, want) for n, got, want in (
                    ("protocol version", info["proto_version"], PROTO_VERSION),
                    ("config version", info["config_version"], CONFIG_VERSION),
                    ("config size", info["config_size"], CONFIG_SIZE),
                    ("frame size", info["frame_size"], FRAME_SIZE),
                ) if got != want
            ]
            if mismatches:
                detail = "; ".join(f"{n}: device {g}, this checkout {w}"
                                   for n, g, w in mismatches)
                # These four come from protocol/constants.json now, which is
                # generated from the headers in this checkout and checked for
                # drift by scripts/check.sh. So a mismatch here is not a stale
                # copy any more -- it means the board is running different
                # firmware than this tree builds. Reflash it, or check out the
                # revision it was built from.
                raise SystemExit(
                    f"the board is not running this firmware -- {detail}\n"
                    "Reflash it, or switch to the revision it was built from.")
        return info

    def status(self):
        return decode_info(self.request("status")[2])

    def slot_info(self, slot):
        return decode_slot(self.request("slot_info", arg=slot)[2])

    def read_config(self):
        """The live config -- what the board is running right now."""
        return self._drain(*self.request("read_begin")[1:])

    def read_slot(self, slot):
        """A stored slot's config, without loading it over the live one.

        The board goes on running whatever it was running; this is how a host
        edits the profile in slot 2 while slot 0 plays.
        """
        return self._drain(*self.request("slot_read_begin", arg=slot)[1:])

    def _drain(self, size, data):
        """Pull the staged snapshot down in chunks and check its CRC.

        Shared by both read verbs, because past the BEGIN frame they are the
        same transfer -- the device stages into one buffer either way.
        """
        want_crc = struct.unpack_from("<I", data)[0]
        if size != CONFIG_SIZE:
            raise SystemExit(f"device staged {size} bytes, expected {CONFIG_SIZE}")

        out = bytearray()
        for i in range(CHUNKS):
            _, idx, chunk = self.request("read_chunk", arg=i)
            if idx != i:
                raise SystemExit(f"asked for chunk {i}, got {idx}")
            out += chunk
        if len(out) != CONFIG_SIZE:
            raise SystemExit(f"assembled {len(out)} bytes, expected {CONFIG_SIZE}")
        got_crc = binascii.crc32(bytes(out)) & 0xFFFFFFFF
        if got_crc != want_crc:
            raise SystemExit(f"CRC mismatch: device said {want_crc:#010x}, "
                             f"assembled {got_crc:#010x}")
        return bytes(out)

    def write_config(self, blob, crc=None):
        """Stage a config. Nothing changes on the device until apply()."""
        if len(blob) != CONFIG_SIZE:
            raise ValueError(f"{len(blob)} bytes, expected {CONFIG_SIZE}")
        if crc is None:
            crc = binascii.crc32(blob) & 0xFFFFFFFF
        self.request("write_begin", arg=len(blob), data=struct.pack("<I", crc))
        for i in range(CHUNKS):
            piece = blob[i * DATA_SIZE:(i + 1) * DATA_SIZE]
            self.request("write_chunk", arg=i, data=piece)

    def apply(self):
        self.request("apply")

    def write_slot(self, slot, blob=None):
        """Commit the staged config straight into a slot's flash.

        The write-side twin of read_slot(), and an alternative to apply()
        rather than a step after it: the live config, the active slot and the
        boot slot all stay exactly where they are. That is what makes it not
        `save`, which persists what the board is *running*.
        """
        if blob is not None:
            self.write_config(blob)
        self.request("slot_write", arg=slot)


# --- Payload decoding -----------------------------------------------------

def decode_info(data):
    (proto_v, cfg_v, cfg_size, frame_size,
     mode_count, key_count, enc_count, macro_slots, macro_steps,
     slot_count, boot_slot, active_slot,
     active_mode, storage_ok, input_idle, xfer_state,
     rx_dropped, _reserved) = struct.unpack_from("<HHHH12BHH", data)
    info = {
        "proto_version": proto_v, "config_version": cfg_v,
        "config_size": cfg_size, "frame_size": frame_size,
        "mode_count": mode_count, "key_count": key_count,
        "enc_count": enc_count, "macro_slots": macro_slots,
        "macro_steps": macro_steps, "slot_count": slot_count,
        "boot_slot": boot_slot, "active_slot": active_slot,
        "active_mode": active_mode, "storage_ok": storage_ok,
        "input_idle": input_idle, "xfer_state": xfer_state,
        "rx_dropped": rx_dropped,
        "board_id": data[24:32].hex(),
    }

    # The board description is appended past board_id, so a firmware built
    # before it existed simply sends a shorter payload. Absent reads as an
    # unknown model with no optional hardware, which is the safe assumption.
    off, name_len = INFO_OFF["board_model"], INFO_OFF["board_name_len"]
    if len(data) > off:
        info["board_model"] = data[off]
        info["board_caps"] = data[INFO_OFF["board_caps"]]
        raw = data[INFO_OFF["board_name"]:INFO_OFF["board_name"] + name_len]
        info["board_name"] = raw.split(b"\0")[0].decode("ascii", "replace")
    else:
        info["board_model"] = 0
        info["board_caps"] = 0
        info["board_name"] = ""
    return info


def decode_slot(data):
    slot, valid, is_boot, is_active, payload_size, _r, seq = struct.unpack_from(
        "<BBBBHHI", data)
    name = data[12:12 + STORAGE_NAME_LEN].split(b"\0")[0].decode("ascii", "replace")
    return {"slot": slot, "valid": bool(valid), "is_boot": bool(is_boot),
            "is_active": bool(is_active), "payload_size": payload_size,
            "seq": seq, "name": name}


# --- Config accessors -----------------------------------------------------
#
# The config is handled as raw bytes, never as a parsed object: a round trip has
# to be byte-identical, and the surest way to keep it that way is to never
# rebuild the struct.

def cell_offset(table, mode, index):
    base = {"key": OFF_KEY, "cw": OFF_ENC_CW, "ccw": OFF_ENC_CCW,
            "sw": OFF_ENC_SW}[table]
    span = CONFIG_KEYS if table == "key" else ENC_COUNT
    return base + (mode * span + index) * 4


def macro_offset(slot, step):
    return OFF_MACRO + (slot * MACRO_STEPS + step) * SIZEOF_MACRO_STEP


def get_step(blob, slot, step):
    """One macro step as (op, arg8, arg16, arg16b)."""
    return struct.unpack_from("<BBHH", blob, macro_offset(slot, step))


def set_step(blob, slot, step, cell):
    out = bytearray(blob)
    struct.pack_into("<BBHH", out, macro_offset(slot, step), *cell)
    return bytes(out)


def get_cell(blob, table, mode, index):
    off = cell_offset(table, mode, index)
    return struct.unpack_from("<BBH", blob, off)


def set_cell(blob, table, mode, index, cell):
    out = bytearray(blob)
    struct.pack_into("<BBH", out, cell_offset(table, mode, index), *cell)
    return bytes(out)


def parse_input(name):
    """'r0c0' / 'k5' / 'e0cw' -> (table, index). The console's vocabulary."""
    name = name.lower()
    if name.startswith("r") and "c" in name:
        row, col = name[1:].split("c", 1)
        row, col = int(row), int(col)
        if col >= MATRIX_COLS or row * MATRIX_COLS + col >= CONFIG_KEYS:
            raise ValueError(f"no such key: {name}")
        return "key", row * MATRIX_COLS + col
    if name.startswith("k"):
        idx = int(name[1:])
        if idx >= CONFIG_KEYS:
            raise ValueError(f"no such key: {name}")
        return "key", idx
    if name.startswith("e"):
        for suffix in ("ccw", "cw", "sw"):
            if name.endswith(suffix):
                idx = int(name[1:-len(suffix)])
                if idx >= ENC_COUNT:
                    raise ValueError(f"no such encoder: {name}")
                return suffix, idx
    raise ValueError(f"cannot read '{name}' as an input name")


def parse_number(token, limit):
    """Decimal, or hex with an explicit 0x -- never octal, never bare hex.
    The console refuses the same things for the same reason."""
    text = token.lower()
    if text.startswith("0x"):
        value = int(text[2:], 16)
    elif text.isdigit():
        value = int(text, 10)
    else:
        raise ValueError(f"'{token}' is not a number (hex needs an explicit 0x)")
    if value > limit:
        raise ValueError(f"{token} is out of range (max {limit})")
    return value


def parse_action(tokens):
    """A `bind` spec -> a 4-byte cell. Mirrors console.c's parse_action()."""
    verb, args = tokens[0].lower(), tokens[1:]

    def arity(form):
        raise ValueError(f"usage: {form}")

    if verb == "none":
        return (ACTION["NONE"], 0, 0)
    if verb == "key":
        if len(args) == 1:
            return (ACTION["KEY"], 0, parse_number(args[0], 0xFF))
        if len(args) == 2:
            return (ACTION["KEY"], parse_number(args[0], 0xFF),
                    parse_number(args[1], 0xFF))
        arity("key <keycode>   or   key <modifiers> <keycode>")
    if verb == "cons":
        if len(args) != 1:
            arity("cons <usage>")
        return (ACTION["CONSUMER"], 0, parse_number(args[0], 0xFFFF))
    if verb == "macro":
        if len(args) != 1:
            arity("macro <slot>")
        return (ACTION["MACRO"], parse_number(args[0], MACRO_SLOTS - 1), 0)
    if verb == "note":
        if len(args) == 1:
            return (ACTION["MIDI_NOTE"], 0, parse_number(args[0], 127))
        if len(args) == 2:
            return (ACTION["MIDI_NOTE"], parse_number(args[1], 127),
                    parse_number(args[0], 127))
        arity("note <note>   or   note <note> <velocity>")
    if verb == "cc":
        if len(args) != 2:
            arity("cc <cc> <value>")
        return (ACTION["MIDI_CC"], parse_number(args[0], 127),
                parse_number(args[1], 127))
    if verb == "mode":
        if len(args) != 1:
            arity("mode <mode>   or   mode cycle")
        if args[0].lower() == "cycle":
            return (ACTION["MODE"], MODE_CYCLE, 0)
        return (ACTION["MODE"], parse_number(args[0], MODE_COUNT - 1), 0)
    if verb == "slot":
        if len(args) != 1:
            arity("slot <slot>   or   slot next|prev")
        # Both words before the number, the way `cycle` is: the sentinels are
        # 254 and 255, past what parse_number's bound would let through.
        word = args[0].lower()
        if word == "next":
            return (ACTION["SLOT"], SLOT_NEXT, 0)
        if word == "prev":
            return (ACTION["SLOT"], SLOT_PREV, 0)
        return (ACTION["SLOT"], parse_number(args[0], STORAGE_SLOTS - 1), 0)
    raise ValueError(f"unknown action '{verb}'")


def format_action(cell):
    """The exact text console.c's print_action() emits, so `dump` and `d` are
    diffable and either one's output pastes into either one's `bind`."""
    kind, arg8, arg16 = cell
    if kind == ACTION["NONE"]:
        return "none"
    if kind == ACTION["KEY"]:
        return f"key   0x{arg8:02x} 0x{arg16:02x}"
    if kind == ACTION["CONSUMER"]:
        return f"cons  0x{arg16:04x}"
    if kind == ACTION["MACRO"]:
        return f"macro {arg8}"
    if kind == ACTION["MIDI_NOTE"]:
        return f"note  {arg16} {arg8}"
    if kind == ACTION["MIDI_CC"]:
        return f"cc    {arg8} {arg16}"
    if kind == ACTION["MODE"]:
        return "mode  cycle" if arg8 == MODE_CYCLE else f"mode  {arg8}"
    if kind == ACTION["SLOT"]:
        if arg8 == SLOT_NEXT:
            return "slot  next"
        if arg8 == SLOT_PREV:
            return "slot  prev"
        return f"slot  {arg8}"
    return f"type={kind} (unimplemented)"


# --- Enumeration ----------------------------------------------------------

def candidates(vid, pid, serial=None):
    """Score every HID interface on the board, most likely first.

    No single field is portable: macOS reports interface_number as -1 because
    IOKit does not expose it, while usage_page is populated on Linux, Windows
    and macOS alike. So the usage page leads, the interface number is a
    fallback, and a HELLO round trip is the final arbiter.
    """
    found = []
    for entry in require_hid().enumerate(vid, pid):
        if serial and entry.get("serial_number") != serial:
            continue
        if entry.get("usage_page") == USAGE_PAGE and entry.get("usage") == USAGE:
            score, why = 2, f"vendor usage page {USAGE_PAGE:#06x}"
        elif entry.get("interface_number") == RAWHID_INTERFACE:
            score, why = 1, f"interface {RAWHID_INTERFACE}"
        else:
            score, why = 0, "not the config interface"
        found.append((score, why, entry))
    found.sort(key=lambda e: -e[0])
    return found


def open_device(args):
    ranked = candidates(args.vid, args.pid, args.serial)
    if not ranked:
        raise SystemExit(
            f"no {args.vid:#06x}:{args.pid:#06x} found.\n"
            "On WSL2 the board needs usbipd-win attach; on Linux it needs "
            "hidraw permission (see the udev rule in this file's docstring).")

    tried = []
    for score, why, entry in ranked:
        if score == 0 and not args.path:
            continue
        path = entry["path"]
        if args.path and path != args.path.encode():
            continue
        try:
            dev = HidDev(path)
        except Exception as exc:
            # On Windows the keyboard interface refuses to open for a
            # non-elevated process. That is "not this one", not a failure.
            tried.append(f"  {path!r}: {exc}")
            continue
        link = Detent(dev, path, args.verbose)
        try:
            info = link.hello(check=False)
            if info["proto_version"] == PROTO_VERSION:
                link.hello()  # now enforce every version and size field
                return link
            tried.append(f"  {path!r}: protocol version {info['proto_version']}")
        except Exception as exc:
            tried.append(f"  {path!r}: {exc}")
        link.close()

    raise SystemExit("found the board but no interface answered a HELLO:\n" +
                     "\n".join(tried or ["  (nothing openable)"]))


# --- Commands -------------------------------------------------------------

def cmd_list(args):
    ranked = candidates(args.vid, args.pid, args.serial)
    if not ranked:
        print(f"no {args.vid:#06x}:{args.pid:#06x} found")
        return 1
    for score, why, entry in ranked:
        mark = {2: "->", 1: "? ", 0: "  "}[score]
        print(f"{mark} {entry['path'].decode(errors='replace')}")
        print(f"     usage {entry.get('usage_page', 0):#06x}/"
              f"{entry.get('usage', 0):#04x}  "
              f"interface {entry.get('interface_number')}  "
              f"serial {entry.get('serial_number')}")
        print(f"     {why}")
    return 0


def print_info(info):
    print(f"protocol v{info['proto_version']}, config v{info['config_version']}, "
          f"{info['config_size']} bytes in {CHUNKS} chunks")
    print(f"board {info['board_id']} -- {info['board_name'] or 'unknown model'} "
          f"(model {info['board_model']})")
    print(f"geometry: {info['key_count']} keys, {info['enc_count']} encoders, "
          f"{info['mode_count']} modes, "
          f"{info['macro_slots']}x{info['macro_steps']} macro steps")
    # Room for vs. present. The enc_sw cells exist either way.
    print("encoder shaft switches: "
          + ("yes" if info["board_caps"] & CAP_ENC_SW else "no (enc_sw is config only)"))
    active = ("defaults" if info["active_slot"] == SLOT_NONE
              else f"slot {info['active_slot']}")
    print(f"active: {active}, mode {info['active_mode']}, "
          f"boot slot {info['boot_slot']} of {info['slot_count']}")
    state = ["idle", "reading", "writing", "staged"]
    print(f"storage {'ok' if info['storage_ok'] else 'UNAVAILABLE'}, "
          f"input {'idle' if info['input_idle'] else 'BUSY'}, "
          f"transfer {state[info['xfer_state']]}, "
          f"{info['rx_dropped']} frames dropped")


def cmd_hello(args, link):
    print_info(link.hello())
    return 0


def cmd_status(args, link):
    print_info(link.status())
    return 0


def cmd_slots(args, link):
    info = link.hello()
    for i in range(info["slot_count"]):
        s = link.slot_info(i)
        flags = "".join(c for c, on in
                        (("b", s["is_boot"]), ("a", s["is_active"])) if on)
        if s["valid"]:
            print(f"  {s['slot']} [{flags:<2}] {s['payload_size']} bytes, "
                  f"seq {s['seq']}" + (f'  "{s["name"]}"' if s["name"] else ""))
        else:
            print(f"  {s['slot']} [{flags:<2}] empty")
    return 0


def cmd_read(args, link):
    blob = link.read_config() if args.slot is None else link.read_slot(args.slot)
    where = "live config" if args.slot is None else f"slot {args.slot}"
    print(f"read {len(blob)} bytes from the {where}, "
          f"crc {binascii.crc32(blob) & 0xFFFFFFFF:#010x}")
    if args.out:
        with open(args.out, "wb") as fh:
            fh.write(blob)
        print(f"wrote {args.out}")
    return 0


def cmd_write(args, link):
    with open(args.file, "rb") as fh:
        blob = fh.read()
    link.write_config(blob)
    print(f"staged {len(blob)} bytes")
    if args.slot is not None:
        # Straight into flash, and the board goes on running what it was
        # running -- so --apply has nothing left to mean here.
        link.write_slot(args.slot)
        print(f"wrote slot {args.slot}; the board is still running "
              "what it was running")
    elif args.apply:
        link.apply()
        print("applied")
    return 0


def cmd_dump(args, link):
    blob = link.read_config() if args.slot is None else link.read_slot(args.slot)
    info = link.status()

    magic, version, size = struct.unpack_from("<IHH", blob)
    if args.slot is None:
        active = ("defaults" if info["active_slot"] == SLOT_NONE
                  else f"slot {info['active_slot']}")
    else:
        # Say which slot was read, not which one is running -- the whole point
        # of --slot is that those two can differ.
        active = f"slot {args.slot} (stored; not loaded)"
    print(f"config: magic={'ok' if magic == CONFIG_MAGIC else 'BAD'} v{version} "
          f"size={size} (built {CONFIG_SIZE}), from {active}")
    mode, ch, vel, rel = struct.unpack_from("<BBBB", blob, OFF_DEFAULT_MODE)
    print(f"  default mode {mode}, midi ch {ch + 1} vel {vel} "
          f"cc {'relative' if rel else 'absolute'}")

    names = ["hid", "midi"]
    for m in range(MODE_COUNT):
        # Which mode is live is a fact about the board, not about a config
        # sitting in flash, so a stored slot gets no marker.
        tag = ("  <- active"
               if args.slot is None and m == info["active_mode"] else "")
        print(f"  mode {m} ({names[m] if m < len(names) else '?'}){tag}")
        for i in range(CONFIG_KEYS):
            cell = get_cell(blob, "key", m, i)
            print(f"    r{i // MATRIX_COLS}c{i % MATRIX_COLS}  {format_action(cell)}")
        for i in range(ENC_COUNT):
            for table, label in (("cw", "cw "), ("ccw", "ccw"), ("sw", "sw ")):
                cell = get_cell(blob, table, m, i)
                print(f"    enc{i} {label} {format_action(cell)}")

    parts = []
    for s in range(MACRO_SLOTS):
        steps = 0
        while steps < MACRO_STEPS:
            op = blob[OFF_MACRO + (s * MACRO_STEPS + steps) * SIZEOF_MACRO_STEP]
            if op == MACRO_OP["END"]:
                break
            steps += 1
        if steps:
            parts.append(f" {s}:{steps} steps")
    print("  macros:" + ("".join(parts) if parts else " none"))
    return 0


def cmd_get(args, link):
    table, index = parse_input(args.input)
    blob = link.read_config()
    print(format_action(get_cell(blob, table, args.mode, index)))
    return 0


def cmd_bind(args, link):
    table, index = parse_input(args.input)
    cell = parse_action(args.spec)
    blob = link.read_config()
    updated = set_cell(blob, table, args.mode, index, cell)
    if updated == blob:
        print("unchanged")
        return 0
    link.write_config(updated)
    link.apply()
    print(f"mode {args.mode} {args.input} = {format_action(cell)}")
    return 0


def cmd_simple(args, link):
    """The verbs that are one frame and take at most a slot number."""
    verb = args.command
    arg = getattr(args, "slot", 0) or 0
    data = b""
    if verb == "name":
        data = args.text.encode("ascii")[:STORAGE_NAME_LEN]
    link.request(verb, arg=arg, data=data)
    print("ok")
    return 0


# --- Self-test ------------------------------------------------------------

class Checker:
    def __init__(self):
        self.failed = 0
        self.n = 0

    def check(self, what, ok, detail=""):
        self.n += 1
        if ok:
            print(f"  ok   {what}")
        else:
            self.failed += 1
            print(f"  FAIL {what}{': ' + detail if detail else ''}")
        return ok

    def refuses(self, what, want, fn):
        """The verb must fail, and fail with exactly this status."""
        try:
            fn()
        except ProtoError as exc:
            return self.check(what, exc.status == want,
                              f"wanted {STATUS[want]}, got {STATUS.get(exc.status)}")
        except Exception as exc:
            return self.check(what, False, f"wanted {STATUS[want]}, got {exc!r}")
        return self.check(what, False, f"wanted {STATUS[want]}, but it succeeded")


def cmd_selftest(args, link):
    c = Checker()
    bad = STATUS_INVALID

    print("handshake")
    info = link.hello()
    c.check("versions and sizes agree", True)
    # The board this checkout describes has to be the board on the cable: the
    # geometry in constants.json sizes the binding tables, so talking to a
    # different model means every offset below is being read into the wrong
    # struct. hello() cannot catch that -- sizeof would have to differ -- so
    # check the model explicitly.
    c.check("board model matches this checkout",
            info["board_model"] == BOARD_MODEL,
            f"built for {BOARD_NAME} (model {BOARD_MODEL}), found "
            f"{info['board_name'] or 'unknown'} (model {info['board_model']})")
    c.check("shaft switches agree with the build",
            bool(info["board_caps"] & CAP_ENC_SW) == bool(_BOARD["BOARD_HAS_ENC_SW"]))
    c.check("storage is available", info["storage_ok"] == 1,
            "the firmware image reaches into the config region")
    if not c.check("no input is held", info["input_idle"] == 1,
                   "take your hands off the board and rerun"):
        return 1

    print("\nslots")
    for i in range(info["slot_count"]):
        s = link.slot_info(i)
        c.check(f"slot {i} readable",
                s["slot"] == i and (not s["valid"] or s["payload_size"] == CONFIG_SIZE))

    print("\nread")
    first = link.read_config()
    c.check("assembles to the right size", len(first) == CONFIG_SIZE)
    magic, version, size = struct.unpack_from("<IHH", first)
    c.check("header is a config", magic == CONFIG_MAGIC and
            version == CONFIG_VERSION and size == CONFIG_SIZE)
    c.check("a second read is byte-identical", link.read_config() == first)

    print("\nrefusals")
    c.refuses("undersized WRITE_BEGIN", STATUS_CODE["ERR_SIZE"],
              lambda: link.request("write_begin", arg=2000, data=b"\0" * 4))
    c.refuses("APPLY with nothing staged", STATUS_CODE["ERR_SEQUENCE"],
              lambda: link.request("apply"))
    c.refuses("unknown command", STATUS_CODE["ERR_CMD"],
              lambda: link.request("hello", raw_cmd=0x7F))
    c.refuses("non-zero reserved flags", STATUS_CODE["ERR_FLAGS"],
              lambda: link.request("status", flags=1))
    c.refuses("slot 9", STATUS_CODE["ERR_ARG"], lambda: link.request("save", arg=9))

    def out_of_order():
        link.request("write_begin", arg=CONFIG_SIZE, data=struct.pack("<I", 0))
        link.request("write_chunk", arg=0, data=first[:DATA_SIZE])
        link.request("write_chunk", arg=2, data=first[2 * DATA_SIZE:3 * DATA_SIZE])
    c.refuses("a skipped write chunk", STATUS_CODE["ERR_SEQUENCE"], out_of_order)

    def interleaved():
        link.request("write_begin", arg=CONFIG_SIZE, data=struct.pack("<I", 0))
        link.request("write_chunk", arg=0, data=first[:DATA_SIZE])
        link.request("read_begin")  # seizes the buffer, abandoning the write
        link.request("write_chunk", arg=1, data=first[DATA_SIZE:2 * DATA_SIZE])
    c.refuses("a read interleaved into a write", STATUS_CODE["ERR_SEQUENCE"], interleaved)
    link.request("abort")

    def wrong_crc():
        link.write_config(first, crc=0xDEADBEEF)
        link.apply()
    c.refuses("a payload that fails its CRC", STATUS_CODE["ERR_CRC"], wrong_crc)
    c.check("the config survived the bad CRC", link.read_config() == first)

    # Each of these must be named precisely: the offset is how a configurator
    # points at the cell the user got wrong.
    for what, mutate, off in (
        # 99 is deliberately not a value of enum action_type, and must stay a
        # literal for that reason -- naming it would imply it exists.
        ("an unknown action type", lambda b: set_cell(b, "key", 0, 0, (99, 0, 0)), OFF_KEY),
        ("a keycode above 0xFF",
         lambda b: set_cell(b, "key", 0, 0, (ACTION["KEY"], 0, 0x11E)), OFF_KEY),
        ("a non-zero reserved byte",
         lambda b: b[:OFF_RESERVED] + b"\x01" + b[OFF_RESERVED + 1:], OFF_RESERVED),
        ("an unknown macro op",
         lambda b: b[:OFF_MACRO] + b"\x63" + b[OFF_MACRO + 1:], OFF_MACRO),
        ("a profile slot past the end",
         lambda b: set_cell(b, "key", 0, 0, (ACTION["SLOT"], STORAGE_SLOTS, 0)), OFF_KEY),
    ):
        def attempt(m=mutate):
            link.write_config(m(first))
            link.apply()
        try:
            attempt()
            c.check(f"rejects {what}", False, "it was accepted")
        except ProtoError as exc:
            c.check(f"rejects {what} at offset {off}",
                    exc.status == bad and exc.fault and exc.fault[1] == off,
                    f"got {STATUS.get(exc.status)} fault {exc.fault}")

    c.refuses("SLOT_READ_BEGIN on slot 9", STATUS_CODE["ERR_ARG"],
              lambda: link.request("slot_read_begin", arg=9))
    c.refuses("SLOT_WRITE on slot 9", STATUS_CODE["ERR_ARG"],
              lambda: link.request("slot_write", arg=9))
    # Slot before staged-ness: a nonsense argument is answered whatever state
    # the transfer is in, which is the order every other slot verb uses.
    c.refuses("SLOT_WRITE with nothing staged", STATUS_CODE["ERR_SEQUENCE"],
              lambda: link.request("slot_write", arg=0))

    empty = next((i for i in range(info["slot_count"])
                  if not link.slot_info(i)["valid"]), None)
    if empty is not None:
        c.refuses(f"loading empty slot {empty}", STATUS_CODE["ERR_SLOT_EMPTY"],
                  lambda: link.request("load", arg=empty))
        c.refuses(f"reading empty slot {empty}", STATUS_CODE["ERR_SLOT_EMPTY"],
                  lambda: link.request("slot_read_begin", arg=empty))

        # A read that changes nothing on the device must not be able to destroy
        # a transfer in progress. Unlike LOAD, SLOT_READ_BEGIN refuses before it
        # seizes the staging buffer -- so the read underneath survives it.
        link.request("read_begin")
        try:
            link.request("slot_read_begin", arg=empty)
        except ProtoError:
            pass
        _, idx, _ = link.request("read_chunk", arg=0)
        c.check("a refused slot read leaves a read in progress alone", idx == 0)
        link.request("abort")

    filled = next((i for i in range(info["slot_count"])
                   if link.slot_info(i)["valid"]), None)
    if filled is not None:
        stored = link.read_slot(filled)
        c.check(f"slot {filled} reads without being loaded",
                len(stored) == CONFIG_SIZE and
                struct.unpack_from("<I", stored)[0] == CONFIG_MAGIC)
        c.check("a second slot read is byte-identical", link.read_slot(filled) == stored)
        # The whole point of the verb: nothing about what the board is running
        # moved to let us look at a slot.
        after = link.status()
        c.check("reading a slot did not load it",
                after["active_slot"] == info["active_slot"] and
                link.read_config() == first)

    if not args.destructive:
        print(f"\n{c.n - c.failed}/{c.n} passed "
              f"(no config was changed; add --destructive to exercise flash)")
        return 1 if c.failed else 0

    # --- flash ---
    #
    # Everything below writes flash, so it works on a slot it is allowed to
    # destroy and puts the board back exactly as it found it. An earlier version
    # used slot 0 unconditionally and "restored" by writing the compiled
    # defaults, which quietly destroys whatever was actually in slot 0 -- on the
    # first board it ran against, a rebound r3c3. Never assume a slot is
    # expendable, and never assume the defaults are what was there.
    slots = [link.slot_info(i) for i in range(info["slot_count"])]
    if args.slot is not None:
        target = args.slot
    else:
        target = next((s["slot"] for s in slots if not s["valid"]), None)
        if target is None:
            print("\nevery slot holds a config, so none is safe to overwrite.\n"
                  "Name one explicitly with --slot N if you are sure.")
            return 1
    was_occupied = slots[target]["valid"]
    boot_slot = info["boot_slot"]
    print(f"\nflash (slot {target}, "
          f"{'OCCUPIED -- will be restored' if was_occupied else 'empty'})")

    # Capture the live config, then the target slot's contents -- directly now,
    # rather than loading the slot over the live config and putting it back.
    # SLOT_READ_BEGIN exists so that a backup costs the board nothing.
    live = link.read_config()
    backup = link.read_slot(target) if was_occupied else None

    changed = set_cell(live, "key", 0, 0, (1, 0, 0x1E))  # HID_KEY_1
    # A random wait is the widest thing the config can hold, and the only field
    # the console cannot edit. Putting one in here means both ends of the range
    # have to survive the wire and the flash round trip that follows.
    changed = set_step(changed, 0, 0, (MACRO_OP["DELAY"], 0, 200, 2000))
    link.write_config(changed)
    link.apply()
    c.check("apply changed the live config", link.read_config() == changed)
    c.check("a random wait survived the round trip",
            get_step(link.read_config(), 0, 0) == (MACRO_OP["DELAY"], 0, 200, 2000))

    before_seq = slots[target]["seq"]
    link.request("save", arg=target)
    info2 = link.slot_info(target)
    c.check(f"save wrote slot {target}", info2["valid"] and
            info2["payload_size"] == CONFIG_SIZE)
    c.check("the slot's write counter advanced", info2["seq"] > before_seq,
            f"{before_seq} -> {info2['seq']}")

    link.request("defaults")
    c.check("defaults took effect in RAM", link.read_config() != changed)
    link.request("load", arg=target)
    c.check("the saved slot reads back byte-identical", link.read_config() == changed,
            "what came out of flash is not what went in")

    # --- editing a slot without loading it ---
    #
    # The verb pair this whole feature is for, and hardware is the only place
    # the claim can actually be proven: flash moved, RAM did not.
    running = link.read_config()
    running_slot = link.status()["active_slot"]
    edited = set_cell(changed, "key", 0, 1, (1, 0, 0x1F))  # HID_KEY_2
    seq_before = link.slot_info(target)["seq"]
    link.write_slot(target, edited)
    c.check(f"slot {target} took the edit", link.read_slot(target) == edited)
    c.check("the live config did not move", link.read_config() == running)
    # The distinction from SAVE, which would have re-homed the active slot here.
    c.check("the active slot did not move",
            link.status()["active_slot"] == running_slot)
    c.check("the slot's write counter advanced once",
            link.slot_info(target)["seq"] == seq_before + 1)

    c.refuses("a slot write whose payload fails its CRC", STATUS_CODE["ERR_CRC"],
              lambda: (link.write_config(edited, crc=0xDEADBEEF),
                       link.request("slot_write", arg=target)))
    c.check("the slot survived the bad CRC", link.read_slot(target) == edited)

    def bad_slot_write():
        link.write_config(set_cell(edited, "key", 0, 0, (99, 0, 0)))
        link.request("slot_write", arg=target)
    try:
        bad_slot_write()
        c.check("a slot write validates before it commits", False, "it was accepted")
    except ProtoError as exc:
        c.check(f"a slot write rejects a bad cell at offset {OFF_KEY}",
                exc.status == bad and exc.fault and exc.fault[1] == OFF_KEY,
                f"got {STATUS.get(exc.status)} fault {exc.fault}")
    c.check("nothing reached flash before validation",
            link.read_slot(target) == edited)

    # Put the slot back where the save test left it, so the stress count below
    # and the restore at the end both still line up.
    link.write_slot(target, changed)

    print(f"\nstress: 50 saves to slot {target}")
    t0 = time.time()
    for _ in range(50):
        link.request("save", arg=target)
    seq_after = link.slot_info(target)["seq"]
    c.check("50 flash writes, each ~50 ms with interrupts off",
            seq_after >= info2["seq"] + 50, f"seq {info2['seq']} -> {seq_after}")
    c.check("the device still answers after them", link.hello()["proto_version"] == 1)
    c.check("the slot is still readable", link.slot_info(target)["valid"])
    print(f"  ({time.time() - t0:.1f}s)")

    print("\nrestore")
    if was_occupied:
        link.write_config(backup)
        link.apply()
        link.request("save", arg=target)
        c.check(f"slot {target} is back to what it held", link.read_config() == backup)
    else:
        link.request("erase", arg=target)
        c.check(f"slot {target} is empty again", not link.slot_info(target)["valid"])

    # `use` is the only verb here that moves persistent state the board boots
    # from, so it is checked last and put straight back.
    if boot_slot != SLOT_NONE and any(s["valid"] for s in slots):
        link.request("use", arg=boot_slot)
        c.check("the boot slot is unchanged", link.hello()["boot_slot"] == boot_slot)

    link.write_config(live)
    link.apply()
    c.check("the live config is what it was at the start", link.read_config() == live)
    link.close()

    print(f"\n{c.n - c.failed}/{c.n} passed")
    return 1 if c.failed else 0


# --- CLI ------------------------------------------------------------------

def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.split("\n")[1],
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--vid", type=lambda s: int(s, 0), default=VID)
    p.add_argument("--pid", type=lambda s: int(s, 0), default=PID)
    p.add_argument("--serial", help="pick one board when two are attached")
    p.add_argument("--path", help="open exactly this hidraw path")
    p.add_argument("-v", "--verbose", action="store_true",
                   help="trace every frame to stderr")
    sub = p.add_subparsers(dest="command", required=True)

    sub.add_parser("list", help="enumerate candidates and say why each was picked")
    sub.add_parser("hello", help="the handshake, decoded")
    sub.add_parser("status", help="the same, without resetting a transfer")
    sub.add_parser("slots", help="the profile slot directory")
    d = sub.add_parser("dump", help="the config, in the console's `d` format")
    d.add_argument("--slot", type=int,
                   help="dump this stored slot instead of the live config")
    sub.add_parser("apply", help="commit whatever is staged")
    sub.add_parser("abort", help="discard whatever is staged")
    sub.add_parser("defaults", help="reload the compiled defaults (RAM only)")

    r = sub.add_parser("read", help="read the config")
    r.add_argument("-o", "--out", help=f"save the raw {CONFIG_SIZE} bytes here")
    r.add_argument("--slot", type=int,
                   help="read this stored slot instead of the live config, "
                        "without loading it")

    w = sub.add_parser("write", help="write a config back")
    w.add_argument("file")
    w.add_argument("--apply", action="store_true", help="commit it as well")
    w.add_argument("--slot", type=int,
                   help="commit into this slot's flash instead of the live "
                        "config, leaving what the board is running alone")

    for verb, helptext in (("save", "persist the live config to a slot"),
                           ("load", "load a slot into the live config"),
                           ("use", "load a slot and boot from it"),
                           ("erase", "erase a slot")):
        s = sub.add_parser(verb, help=helptext)
        s.add_argument("slot", type=int)

    n = sub.add_parser("name", help="label a slot")
    n.add_argument("slot", type=int)
    n.add_argument("text")

    g = sub.add_parser("get", help="show one binding")
    g.add_argument("mode", type=int)
    g.add_argument("input")

    b = sub.add_parser("bind", help="rebind one input and apply it")
    b.add_argument("mode", type=int)
    b.add_argument("input")
    b.add_argument("spec", nargs="+")

    t = sub.add_parser("selftest", help="the whole wire contract")
    t.add_argument("--destructive", action="store_true",
                   help="also exercise flash, on an empty slot unless --slot says otherwise")
    t.add_argument("--slot", type=int, default=None,
                   help="which slot the flash tests may use; it is backed up and "
                        "restored if it holds anything")

    args = p.parse_args(argv)

    if args.command == "list":
        return cmd_list(args)

    link = open_device(args)
    try:
        handlers = {
            "hello": cmd_hello, "status": cmd_status, "slots": cmd_slots,
            "read": cmd_read, "write": cmd_write, "dump": cmd_dump,
            "get": cmd_get, "bind": cmd_bind, "selftest": cmd_selftest,
        }
        handler = handlers.get(args.command, cmd_simple)
        return handler(args, link)
    except ProtoError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1
    except TimeoutError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1
    finally:
        link.close()


if __name__ == "__main__":
    sys.exit(main())
