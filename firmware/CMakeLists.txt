cmake_minimum_required(VERSION 3.25)

# ---------------------------------------------------------------------------
# Everything in this block MUST come before include(pico_sdk_import.cmake).
# That include chains into pico_sdk_init.cmake -> cmake/pico_pre_load_platform.cmake
# -> cmake/generic_board.cmake -> cmake/pico_pre_load_toolchain.cmake, all of
# which run before project() and consume these variables.
#
# Each assignment is guarded with if (NOT VAR) so that -DVAR=... on the command
# line still wins: an unguarded normal variable would shadow the cache entry.
# ---------------------------------------------------------------------------

if (NOT PICO_SDK_FETCH_FROM_GIT)
    set(PICO_SDK_FETCH_FROM_GIT ON)
endif()
if (NOT PICO_SDK_FETCH_FROM_GIT_TAG)
    # Required, not cosmetic: pico_sdk_import.cmake silently defaults this to
    # "master" when it is unset.
    set(PICO_SDK_FETCH_FROM_GIT_TAG "2.3.0")
endif()

# Shared dependency cache, gitignored. The SDK fetch pulls all of its submodules
# (tinyusb, lwip, mbedtls, btstack, cyw43) -- roughly 330 MB, once. Keeping it
# out of build/<preset>/_deps means every preset reuses one copy instead of
# paying for its own. Override with -DDETENT_DEPS_DIR=$ENV{HOME}/.cache/pico to
# share it across projects.
if (NOT DETENT_DEPS_DIR)
    set(DETENT_DEPS_DIR "${CMAKE_CURRENT_LIST_DIR}/.deps")
endif()
if (NOT PICO_SDK_FETCH_FROM_GIT_PATH)
    set(PICO_SDK_FETCH_FROM_GIT_PATH "${DETENT_DEPS_DIR}")
endif()
if (NOT PICOTOOL_FETCH_FROM_GIT_PATH)
    # Also suppresses Findpicotool.cmake's "no installed picotool" warning.
    #
    # Note: the picotool the SDK builds here is configured with
    # PICOTOOL_NO_LIBUSB=1, so it can generate UF2s but cannot talk to a device.
    # For `picotool load` / `picotool reboot -f -u`, install picotool 2.3.0
    # separately with libusb; find_package will then prefer that one.
    set(PICOTOOL_FETCH_FROM_GIT_PATH "${DETENT_DEPS_DIR}")
endif()

if (NOT PICO_BOARD)
    set(PICO_BOARD detent)
endif()
# generic_board.cmake looks for "${dir}/${PICO_BOARD}.h" in each entry and
# appends the SDK's own boards directory last, so ours takes precedence.
list(APPEND PICO_BOARD_HEADER_DIRS "${CMAKE_CURRENT_LIST_DIR}/boards")

# Read when pico_sdk_init() processes pico_stdio_usb. 0 == never block in
# stdio_usb_init() waiting for a host to open the port.
if (NOT DEFINED PICO_STDIO_USB_CONNECT_WAIT_TIMEOUT_MS)
    set(PICO_STDIO_USB_CONNECT_WAIT_TIMEOUT_MS 0)
endif()

# TinyUSB log level. Must be pinned: lib/tinyusb/hw/bsp/rp2040/family.cmake
# defaults CFG_TUSB_DEBUG to 1 whenever CMAKE_BUILD_TYPE is Debug, and TinyUSB's
# tu_printf is plain printf when CFG_TUSB_DEBUG_PRINTF is unset. Our stdout *is*
# the CDC port TinyUSB is servicing, so that would both bury the event stream in
# USB stack chatter and re-enter stdio_usb from inside tud_task().
if (NOT DEFINED LOG)
    set(LOG 0)
endif()

include(pico_sdk_import.cmake)

project(detent C CXX ASM)

# Explicit C11. This is the main gcc-15 mitigation: GCC 15 defaults C to gnu23,
# and SDK sources are compiled *into* our target (the SDK uses INTERFACE
# target_sources), so they inherit whatever standard we set here.
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

pico_sdk_init()

add_executable(detent_fw
    src/main.c
    src/matrix.c
    src/encoder.c
    src/events.c
    src/console.c
    src/config.c
    src/storage.c
    src/actions.c
    src/hid.c
    src/midi.c
    src/rawhid.c
    src/proto.c
    src/usb_descriptors.c
)

target_include_directories(detent_fw PRIVATE src)

# Kept deliberately modest, and without -Werror: SDK and TinyUSB sources compile
# into this target and inherit these flags, so anything stricter (-Wconversion,
# -Wundef) produces pages of warnings from code we do not own.
target_compile_options(detent_fw PRIVATE -Wall -Wextra -Wshadow)

# Composite-device seam: pico_stdio_usb keeps owning all USB runtime --
# tusb_init(), the background tud_task() IRQ, CDC stdio, both reset paths --
# and only the descriptors and TinyUSB feature config are ours. Deliberately
# NOT linking tinyusb_device: that defines LIB_TINYUSB_DEVICE, which flips
# stdio_usb into "application owns TinyUSB" mode (no tusb_init, no IRQ task,
# every PICO_ENABLE_USB_RESET_* default zeroed).
target_compile_definitions(detent_fw PRIVATE
    # Compiles the SDK's stdio_usb_descriptors.c to an empty unit so that
    # src/usb_descriptors.c replaces it. The safety net is the linker:
    # forgetting either side fails on duplicate or missing tud_descriptor_*.
    PICO_STDIO_USB_USE_DEFAULT_DESCRIPTORS=0
    # tusb_option.h includes this INSTEAD of pico_stdio_usb's tusb_config.h,
    # so the file must be complete, not a delta. Found via the src include dir.
    CFG_TUSB_CONFIG_FILE="detent_tusb_config.h"
    # Which interface the MS OS 2.0 descriptor points Windows' WinUSB at.
    # Silently defaults to 2 (usb_reset_config.h), but HID sits at 2 here and
    # the reset interface at 3. Wrong value = WinUSB binds to the HID
    # interface: keyboard dead on Windows while Linux looks fine.
    # usb_descriptors.c static_asserts this against the descriptor table.
    PICO_USB_RESET_MS_OS_20_DESCRIPTOR_ITF=3
    # Required for flash_safe_execute() to do anything: it has to know the other
    # core is not running from flash, and without pico_multicore it cannot find
    # out. This firmware never launches core 1. Omit it and every config write
    # returns PICO_ERROR_NOT_PERMITTED -- or asserts, since
    # PICO_FLASH_ASSERT_ON_UNSAFE defaults to 1.
    PICO_FLASH_ASSUME_CORE1_SAFE=1
)

target_link_libraries(detent_fw PRIVATE
    pico_stdlib         # hardware_gpio, pico_time, pico_stdio, pico_runtime, ...
    hardware_watchdog   # watchdog_reboot()
    pico_bootrom        # reset_usb_boot()
    hardware_flash      # flash_range_erase() / flash_range_program()
    pico_flash          # flash_safe_execute()
    pico_unique_id      # the board ID in the protocol handshake
    pico_rand           # get_rand_32() for a MACRO_DELAY with a random range
)

pico_enable_stdio_usb(detent_fw 1)
# Required: pico_stdio has option(PICO_STDIO_UART "Globally enable stdio UART" 1),
# so UART stdio is linked by default -- and GPIO0/1 are COL0/COL1 here.
pico_enable_stdio_uart(detent_fw 0)

pico_set_program_name(detent_fw "detent")
pico_set_program_description(detent_fw "4x4 matrix + 2x EC11, USB CDC console + HID + MIDI")
pico_set_program_version(detent_fw "0.1.0")

# Generates the .uf2 (and .bin/.dis). Needs picotool, which is fetched and built
# automatically on the first configure if not installed.
pico_add_extra_outputs(detent_fw)
