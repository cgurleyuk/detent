#!/usr/bin/env bash
# Configure and build every preset. This is the definition of green.
#
# The first run downloads the Pico SDK with all of its submodules (~330 MB) into
# firmware/.deps/ and builds picotool from source, which takes several minutes.
# It also reconfigures itself once part way through -- that is picotool's
# picotoolForceReconfigure target by design, not a failure. The built tree
# settles at roughly 700 MB, so do not expect the download size on disk.
set -euo pipefail

# Anchored at the repo root, not at firmware/, because this script now drives
# more than one tree: the firmware build below, and (from step 7 onward) the
# protocol constants check and the app's tests. Each one runs in a subshell so
# the root stays the reference point for the next.
cd "$(dirname "$0")/.."

(
    cd firmware

    for preset in dev release; do
        echo "=== configure $preset ==="
        cmake --preset "$preset"
        echo "=== build $preset ==="
        cmake --build --preset "$preset"
    done

    echo
    echo "=== artifacts ==="
    ls -la build/dev/detent_fw.uf2 build/release/detent_fw.uf2
    arm-none-eabi-size build/dev/detent_fw.elf
)
