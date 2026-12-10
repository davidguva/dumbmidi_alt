#!/bin/sh
# The committed src/app_config.h must match settings.json: a stale header ships silently.
# The generator runs in a copy of the tree, so the working tree is never touched.
set -e
cd "$(dirname "$0")/.."
PY=${PYTHON:-python3}
command -v "$PY" >/dev/null 2>&1 || PY=python
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/tools" "$tmp/src"
cp tools/gen_config.py "$tmp/tools/"
cp settings.json "$tmp/"
"$PY" "$tmp/tools/gen_config.py" >/dev/null
# the line endings are not the header's business: the generator writes LF, a Windows checkout has CRLF
tr -d '\r' < src/app_config.h > "$tmp/committed.h"
tr -d '\r' < "$tmp/src/app_config.h" > "$tmp/generated.h"
if ! diff -u "$tmp/committed.h" "$tmp/generated.h"; then
  echo "src/app_config.h is stale: run python tools/gen_config.py and commit the result" >&2
  exit 1
fi
echo "src/app_config.h matches settings.json"
