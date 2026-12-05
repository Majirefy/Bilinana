#!/bin/sh
# Manual Ports entry. The Store creates its own tile entry and ignores this file.
SELF_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
exec "$SELF_DIR/Bilinana/launch.sh" "$@"
