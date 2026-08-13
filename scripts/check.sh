#!/usr/bin/env bash
# Configure and build every preset. This is the definition of green.
#
# The first run downloads the Pico SDK with all of its submodules (~330 MB) into
# .deps/ and builds picotool from source, which takes several minutes. It also
# reconfigures itself once part way through -- that is picotool's
# picotoolForceReconfigure target by design, not a failure.
set -euo pipefail

cd "$(dirname "$0")/.."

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
