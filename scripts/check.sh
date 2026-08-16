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

# protocol/constants.json is committed so that clients work without a C
# toolchain, which means it can go stale. This is the check that stops that: it
# regenerates from the headers and fails on any difference. Without it the
# committed file is just one more copy of the constants to forget about, which
# is the exact problem it was added to solve.
echo
echo "=== protocol constants ==="
if ./scripts/gen_constants.sh | diff -u protocol/constants.json -; then
    echo "constants.json matches the firmware headers"
else
    echo >&2
    echo "constants.json is stale. Regenerate it in the same commit as the" >&2
    echo "header change that moved it:" >&2
    echo "    ./scripts/gen_constants.sh > protocol/constants.json" >&2
    exit 1
fi

# The app, when it has been installed. Skipped rather than failed on a machine
# with no node_modules, because the firmware half of this script must stay
# runnable without a JavaScript toolchain -- that is the whole reason
# constants.json is committed.
echo
echo "=== app ==="
if [ -d app/node_modules ]; then
    (cd app && npm run --silent typecheck && npm run --silent test)
else
    echo "skipped: app/node_modules is missing (run 'npm install' in app/)"
fi
