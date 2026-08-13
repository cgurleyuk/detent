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
)

target_include_directories(detent_fw PRIVATE src)

# Kept deliberately modest, and without -Werror: SDK and TinyUSB sources compile
# into this target and inherit these flags, so anything stricter (-Wconversion,
# -Wundef) produces pages of warnings from code we do not own.
target_compile_options(detent_fw PRIVATE -Wall -Wextra -Wshadow)

target_link_libraries(detent_fw PRIVATE
    pico_stdlib         # hardware_gpio, pico_time, pico_stdio, pico_runtime, ...
    hardware_watchdog   # watchdog_reboot()
    pico_bootrom        # reset_usb_boot()
)

pico_enable_stdio_usb(detent_fw 1)
# Required: pico_stdio has option(PICO_STDIO_UART "Globally enable stdio UART" 1),
# so UART stdio is linked by default -- and GPIO0/1 are COL0/COL1 here.
pico_enable_stdio_uart(detent_fw 0)

pico_set_program_name(detent_fw "detent")
pico_set_program_description(detent_fw "4x4 matrix + 2x EC11 USB CDC console")
pico_set_program_version(detent_fw "0.1.0")

# Generates the .uf2 (and .bin/.dis). Needs picotool, which is fetched and built
# automatically on the first configure if not installed.
pico_add_extra_outputs(detent_fw)
