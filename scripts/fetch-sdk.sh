#!/bin/sh
# Fetch and verify the pinned LZMA SDK 26.07. Public domain (Igor Pavlov).
set -eu
cd "$(dirname "$0")/.."
URL="https://github.com/ip7z/7zip/releases/download/26.07/lzma2607.7z"
SHA="bdea43c68b8b9aabe38b7c7f4ceac5a837ff3bfffa0fa69cdf71f17e3334b609"
mkdir -p vendor/original
[ -f vendor/original/lzma2607.7z ] || curl -L -o vendor/original/lzma2607.7z "$URL"
echo "$SHA  vendor/original/lzma2607.7z" | sha256sum -c -
# Sentinel files, not just the directory: a partial/interrupted extraction
# must be redone, and an incomplete SDK must fail here, not in CMake.
if [ ! -f vendor/lzma-sdk-26.07/C/LzmaEnc.c ] || [ ! -f vendor/lzma-sdk-26.07/C/LzmaLib.h ]; then
  SEVENZ=$(command -v 7zz || command -v 7z || true)
  [ -n "$SEVENZ" ] || { echo "ERROR: need a 7z tool (7zz or 7z) on PATH to extract the SDK - install p7zip / 7-Zip first" >&2; exit 1; }
  rm -rf vendor/lzma-sdk-26.07
  mkdir -p vendor/lzma-sdk-26.07
  "$SEVENZ" x -y -ovendor/lzma-sdk-26.07 vendor/original/lzma2607.7z >/dev/null
  [ -f vendor/lzma-sdk-26.07/C/LzmaEnc.c ] && [ -f vendor/lzma-sdk-26.07/C/LzmaLib.h ] || { echo "ERROR: SDK extraction incomplete: vendor/lzma-sdk-26.07/C/LzmaEnc.c or C/LzmaLib.h missing" >&2; exit 1; }
fi
SPEC_URL="https://www.7-zip.org/a/lzma-specification.7z"
SPEC_SHA="4529aca392d6b9598f72086e7d136b1e05d2863bf7a757836d3fd4f49e623b58"
[ -f vendor/original/lzma-specification.7z ] || curl -L -o vendor/original/lzma-specification.7z "$SPEC_URL"
echo "$SPEC_SHA  vendor/original/lzma-specification.7z" | sha256sum -c -
if [ ! -f vendor/lzma-specification/examples/a.lzma ]; then
  SEVENZ=$(command -v 7zz || command -v 7z || true)
  [ -n "$SEVENZ" ] || { echo "ERROR: need a 7z tool (7zz or 7z) on PATH to extract the specification archive" >&2; exit 1; }
  rm -rf vendor/lzma-specification
  mkdir -p vendor/lzma-specification
  "$SEVENZ" x -y -ovendor/lzma-specification vendor/original/lzma-specification.7z >/dev/null
  [ -f vendor/lzma-specification/examples/a.lzma ] || { echo "ERROR: specification extraction incomplete: examples/a.lzma missing" >&2; exit 1; }
fi
echo "OK: SDK 26.07 verified and extracted to vendor/lzma-sdk-26.07/"
echo "OK: LZMA specification + test vectors in vendor/lzma-specification/"
