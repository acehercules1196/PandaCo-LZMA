#!/usr/bin/env python3
"""gen_vectors.py - legacy XZ fixtures for the bzmr_tests suite.

Produces tests/vectors/*.xz (+ matching .raw files and manifest.txt) so the
C test suite can prove the SDK-side XZ decoder against streams written by
liblzma (the same code 7ZLAF v5/v6 wrote). Fixtures:

  v_plain     LZMA2 only, CRC64 check            (the common legacy case)
  v_delta     Delta(dist=4) + LZMA2, CRC64       (7ZLAF audio blobs)
  v_bcj       X86 BCJ + LZMA2, CRC64             (filter-chain compat)
  v_hugedict  LZMA2 dict_size = 2^30, CRC64      (huge-dict memlimit probe)
  v_big       LZMA2, 3 MiB input                 (multi-slice XZ decode)
  v_empty     empty input                        (zero-length stream)

Deterministic input: 440 Hz sine + seeded noise, 16-bit-PCM style.

Usage:  F:\\Python\\python.exe tests\\gen_vectors.py
"""
import hashlib
import lzma
import math
import os
import random
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "vectors")

RAW_LEN = 200_000
BIG_LEN = 3 * 1024 * 1024


def synth(n: int, seed: int = 20261231) -> bytes:
    """Audio-ish PCM: two sines, drift, seeded noise. Deterministic."""
    rng = random.Random(seed)
    out = bytearray()
    i = 0
    while len(out) < n:
        t = i / 44100.0
        v = (0.6 * math.sin(2 * math.pi * 440.0 * t)
             + 0.25 * math.sin(2 * math.pi * 1320.0 * t + 0.7)
             + 0.1 * math.sin(2 * math.pi * 3.1 * t)
             + (rng.random() - 0.5) * 0.05)
        s = int(max(-32768, min(32767, v * 32767)))
        out += struct.pack("<h", s)
        i += 1
    return bytes(out[:n])


def xz(data: bytes, filters=None, check=lzma.CHECK_CRC64) -> bytes:
    if filters is None:
        filters = [{"id": lzma.FILTER_LZMA2}]
    return lzma.compress(data, format=lzma.FORMAT_XZ, check=check,
                         filters=filters)


def main() -> int:
    os.makedirs(OUT, exist_ok=True)
    raw = synth(RAW_LEN)
    big = synth(BIG_LEN)

    lzma2 = [{"id": lzma.FILTER_LZMA2, "preset": 6}]
    fixtures = {
        "v_plain":   (raw, xz(raw, lzma2)),
        "v_delta":   (raw, xz(raw, [{"id": lzma.FILTER_DELTA, "dist": 4},
                                     {"id": lzma.FILTER_LZMA2, "preset": 6}])),
        "v_bcj":     (raw, xz(raw, [{"id": lzma.FILTER_X86},
                                     {"id": lzma.FILTER_LZMA2, "preset": 6}])),
        "v_hugedict": (raw, xz(raw, [{"id": lzma.FILTER_LZMA2,
                                       "dict_size": 1 << 30}])),
        "v_big":     (big, xz(big, lzma2)),
        "v_empty":   (b"",  xz(b"")),
    }

    lines = ["name\traw_len\txz_len\traw_sha256\txz_sha256"]
    for name, (r, x) in sorted(fixtures.items()):
        rp = os.path.join(OUT, name + ".raw")
        xp = os.path.join(OUT, name + ".xz")
        with open(rp, "wb") as f:
            f.write(r)
        with open(xp, "wb") as f:
            f.write(x)
        rs = hashlib.sha256(r).hexdigest()
        xs = hashlib.sha256(x).hexdigest()
        lines.append(f"{name}\t{len(r)}\t{len(x)}\t{rs}\t{xs}")
        print(f"{name:12s} raw={len(r):>8d}  xz={len(x):>8d}")

    with open(os.path.join(OUT, "manifest.txt"), "w", newline="\n") as f:
        f.write("\n".join(lines) + "\n")
    print(f"manifest + {len(fixtures) * 2} files -> {OUT}")
    return 0


if __name__ == "__main__":
    sys.exit(main())