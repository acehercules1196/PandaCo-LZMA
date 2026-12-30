#!/bin/sh
# Build the SDK's own LzmaUtil, unmodified, via its own makefile.gcc.
set -eu
cd "$(dirname "$0")/.."
make -C vendor/lzma-sdk-26.07/C/Util/Lzma -f makefile.gcc -j4 >/dev/null
mkdir -p build/baseline
cp vendor/lzma-sdk-26.07/C/Util/Lzma/_o/7lzma build/baseline/lzma
echo "Built build/baseline/lzma"
