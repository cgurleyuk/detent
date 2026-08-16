#!/usr/bin/env bash
# Print the firmware's wire constants as JSON, on stdout.
#
# One script for both jobs, so they cannot disagree about how the file is made:
#
#   ./scripts/gen_constants.sh > protocol/constants.json   # update it
#   ./scripts/gen_constants.sh | diff -u protocol/constants.json -   # check it
#
# The second is what scripts/check.sh runs. Nothing here is written into the
# tree: the binary goes to a temp dir and the JSON goes to stdout, so a failed
# check never leaves a half-updated file behind.
set -euo pipefail

cd "$(dirname "$0")/.."

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

# Host compiler, not the cross one: this program runs here, and it links
# nothing. The four headers it includes are kept SDK-free precisely so that a
# plain cc can read them -- see the comment at the top of config.h.
"${CC:-cc}" -std=c11 -Wall -Wextra -Wshadow \
    -I firmware/src \
    -o "$tmp/gen_constants" protocol/gen_constants.c

"$tmp/gen_constants"
