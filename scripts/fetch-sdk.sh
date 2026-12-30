#!/bin/sh
# Fetch and verify the pinned LZMA SDK 26.07. Public domain (Igor Pavlov).
set -eu
cd "$(dirname "$0")/.."
URL="https://github.com/ip7z/7zip/releases/download/26.07/lzma2607.7z"
SHA="bdea43c68b8b9aabe38b7c7f4ceac5a837ff3bfffa0fa69cdf71f17e3334b609"
mkdir -p vendor/original
[ -f vendor/original/lzma2607.7z ] || curl -L -o vendor/original/lzma2607.7z "$URL"
echo "$SHA  vendor/original/lzma2607.7z" | sha256sum -c -
if [ ! -d vendor/lzma-sdk-26.07 ]; then
  SEVENZ=$(command -v 7zz || command -v 7z || true)
  [ -n "$SEVENZ" ] || { echo "need a 7z tool (7zz or 7z) to extract the SDK" >&2; exit 1; }
  mkdir -p vendor/lzma-sdk-26.07
  "$SEVENZ" x -y -ovendor/lzma-sdk-26.07 vendor/original/lzma2607.7z >/dev/null
fi
echo "OK: SDK 26.07 verified and extracted to vendor/lzma-sdk-26.07/"
