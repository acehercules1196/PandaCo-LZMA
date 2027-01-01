#!/usr/bin/env python3
"""make_corpora.py - deterministic Phase 1 bench corpora (bench/corpora/).

The 30 Dec 2026 corpora (binary.tar, code.tar) live on the PandaBot VM and
are not shipped. This generator makes equivalent, reproducible files here:
fixed seeds, no clock, no randomness library. SHA-256 of every file is
printed so the bench report can record them.

  audio_sine_8m.bin   8 MiB int16-LE, 3 harmonics + vibrato (DAW payload)
  audio_noisy_8m.bin  same + deterministic +-300 noise (realistic audio)
  code_8m.txt         repo source/docs concatenated until 8 MiB
  mixed_8m.bin        8 MiB of 4 KiB structured records (DAW-project-like)

Run: python bench/make_corpora.py
"""
import hashlib
import math
import os
import pathlib
import struct
import sys

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parent
CORPORA = HERE / "corpora"
SIZE = 8 * 1024 * 1024


class Lcg:
    """Deterministic 64-bit LCG (mmix64 constants), same family as rng64()."""

    def __init__(self, seed: int):
        self.s = seed & 0xFFFFFFFFFFFFFFFF

    def next(self) -> int:
        self.s = (self.s * 6364136223846793005 + 1442695040888963407) & 0xFFFFFFFFFFFFFFFF
        return self.s >> 11


def audio_sine(n_bytes: int) -> bytes:
    """int16-LE: three harmonics of 220 Hz @ 44.1 kHz with slow vibrato."""
    n = n_bytes // 2
    out = bytearray(n_bytes)
    sr = 44100.0
    for i in range(n):
        t = i / sr
        vib = 1.0 + 0.002 * math.sin(2 * math.pi * 0.7 * t)
        s = (0.60 * math.sin(2 * math.pi * 220.0 * vib * t)
             + 0.30 * math.sin(2 * math.pi * 440.0 * vib * t + 0.5)
             + 0.15 * math.sin(2 * math.pi * 880.0 * vib * t + 1.1))
        v = int(s * 32000.0)
        if v > 32767:
            v = 32767
        elif v < -32768:
            v = -32768
        struct.pack_into("<h", out, 2 * i, v)
    return bytes(out)


def audio_noisy(n_bytes: int) -> bytes:
    base = bytearray(audio_sine(n_bytes))
    rng = Lcg(0xA0D10_2026_1231)
    for i in range(0, n_bytes - 1, 2):
        noise = (rng.next() % 601) - 300
        v = struct.unpack_from("<h", base, i)[0] + noise
        if v > 32767:
            v = 32767
        elif v < -32768:
            v = -32768
        struct.pack_into("<h", base, i, v)
    return bytes(base)


def code_corpus() -> bytes:
    parts = []
    total = 0
    dirs = ["src", "include", "tests", "docs", "bench", "scripts"]
    files = []
    for d in dirs:
        p = ROOT / d
        if not p.is_dir():
            continue
        files.extend(sorted(q for q in p.rglob("*") if q.is_file()
                            and q.suffix in (".c", ".h", ".py", ".md",
                                             ".txt", ".bat", ".ps1", ".sh",
                                             ".cmd", ".json")))
    for f in files:
        try:
            b = f.read_bytes()
        except OSError:
            continue
        parts.append("-- {0}\n".format(f.relative_to(ROOT).as_posix()).encode())
        parts.append(b)
        parts.append(b"\n")
        total += sum(len(x) for x in parts[-3:])
        if total >= SIZE:
            break
    # pad deterministically with newlines if the tree was short
    while total < SIZE:
        chunk = b"\n" * min(65536, SIZE - total)
        parts.append(chunk)
        total += len(chunk)
    return b"".join(parts)[:SIZE]


def mixed_corpus(n_bytes: int) -> bytes:
    """4 KiB records: 16 B header, 2000 B sine, 1994 B structured LCG,
    86 B text tail. DAW-project-ish mix of compressible + semi-random."""
    nrec = n_bytes // 4096
    out = bytearray(n_bytes)
    rng = Lcg(0xB16C)
    for r in range(nrec):
        off = r * 4096
        struct.pack_into("<IIHH", out, off, 0x5A4C5A32, r, 0x1234, 0x0002)
        # 2000 B sine block (1000 samples)
        for i in range(1000):
            t = (r * 1000 + i) / 44100.0
            s = 0.7 * math.sin(2 * math.pi * 110.0 * t) + 0.25 * math.sin(2 * math.pi * 330.0 * t)
            v = int(s * 32000.0)
            v = max(-32768, min(32767, v))
            struct.pack_into("<h", out, off + 16 + 2 * i, v)
        # 1994 B structured: LCG words with occasional zero runs (sparse-ish)
        p = off + 16 + 2000
        for w in range(498):
            v = rng.next() & 0xFFFFFFFF
            if (w % 17) == 0:
                v = 0
            struct.pack_into("<I", out, p + 4 * w, v)
        # 88 B text tail: record id (16 + 2000 + 1992 + 88 = 4096).
        # Built to exactly 88 bytes: a shorter RHS in slice assignment
        # would silently shrink the bytearray.
        tail = "rec {0:06d} off={1:010d} pad".format(r, off).encode()
        tail += b"-" * (88 - len(tail) - 1) + b"\n"
        out[p + 4 * 498: p + 4 * 498 + 88] = tail
    return bytes(out)


def main() -> int:
    CORPORA.mkdir(parents=True, exist_ok=True)
    files = {
        "audio_sine_8m.bin": audio_sine(SIZE),
        "audio_noisy_8m.bin": audio_noisy(SIZE),
        "code_8m.txt": code_corpus(),
        "mixed_8m.bin": mixed_corpus(SIZE),
    }
    print("corpus            bytes      sha256")
    for name, data in files.items():
        p = CORPORA / name
        p.write_bytes(data)
        h = hashlib.sha256(data).hexdigest()
        print("{0:<18} {1:>9}  {2}".format(name, len(data), h))
    return 0


if __name__ == "__main__":
    sys.exit(main())