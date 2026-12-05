#!/bin/sh
# Basic Store package validation without the rocknixds-store binary.
set -eu
SELF_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ZIP=${1:-}
[ -n "$ZIP" ] && [ -f "$ZIP" ] || { echo "usage: $0 <Bilinana-x.y.z-aarch64.zip>" >&2; exit 2; }
python3 - "$ZIP" "$SELF_DIR/catalog-entry.json" "$SELF_DIR/../VERSION" <<'PY'
import json, sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
names = set(z.namelist())
app = json.load(open(sys.argv[2]))
must = ["Bilinana/launch.sh", "Bilinana/bin/bilinana", "Bilinana/VERSION",
        "Bilinana/fonts.conf", "Bilinana/assets/icon-256.png",
        "Bilinana/assets/ca.pem", "Bilinana/lib/mpv/libmpv.so.2"]
missing = [n for n in must if n not in names]
if missing:
    raise SystemExit("missing: " + ", ".join(missing))
ver = z.read("Bilinana/VERSION").decode().strip()
if ver != open(sys.argv[3]).read().strip():
    raise SystemExit("VERSION mismatch: %s" % ver)
print("ok: %s (%s), %d entries" % (sys.argv[1], ver, len(names)))
PY
