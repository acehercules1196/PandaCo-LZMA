#!/bin/sh
# PandaCo baseline round-trip test.
# Requires the SDK baseline binary: scripts/build-baseline.sh first.
set -eu
cd "$(dirname "$0")/.."
LZMA=build/baseline/lzma
[ -x "$LZMA" ] || { echo "FAIL: missing $LZMA - run scripts/build-baseline.sh first" >&2; exit 1; }
[ -f vendor/lzma-specification/examples/a.lzma ] || { echo "FAIL: missing vendor/lzma-specification/examples/ - run scripts/fetch-sdk.sh first (it fetches the SDK and the specification test vectors)" >&2; exit 1; }
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
# 1. byte-exact round-trip on generated data
head -c 2000000 /dev/urandom > "$TMP/raw.bin"
cat README.md docs/DESIGN.md >> "$TMP/raw.bin"
"$LZMA" e "$TMP/raw.bin" "$TMP/raw.lzma" >/dev/null
"$LZMA" d "$TMP/raw.lzma" "$TMP/out.bin" >/dev/null
cmp "$TMP/raw.bin" "$TMP/out.bin"
# 2. spec example decodes byte-exact
"$LZMA" d vendor/lzma-specification/examples/a.lzma "$TMP/a.txt" >/dev/null
cmp vendor/lzma-specification/examples/a.txt "$TMP/a.txt"
# 3. corrupt spec example must be rejected
if "$LZMA" d vendor/lzma-specification/examples/bad_corrupted.lzma "$TMP/bad.txt" >/dev/null 2>&1; then
  echo "FAIL: bad_corrupted.lzma was accepted" >&2; exit 1
fi
echo "roundtrip: PASS"
