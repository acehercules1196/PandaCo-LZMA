# PandaCo LZMA — Design and "better than XZ" targets

No target counts as met until the bench harness reproduces it. Same machine,
same files, same dictionary, median of 5 runs.

## 1. Compression ratio
- Optimal-parsing encoder mode beyond SDK `LzmaEnc`: price-based parsing with
  full rep-match / short-rep cost modelling at high presets.
- Match finder: keep SDK bt4, add a radix / hash-chain hybrid for mid presets
  and a lazy-deep search for `-9e`-class presets.
- Larger effective dictionaries (up to 1.5 GiB like xz `--dict=1536MiB`, and
  test 4 GiB on 64-bit) with memory use reported honestly per preset.
- Per-block dictionary reset choice for LZMA2 chunks (solid vs independent)
  chosen by measured gain, not fixed policy.

## 2. Speed
- Encode: multithreaded LZMA2 — split into independent chunks across all cores
  (like xz `-T0`, target: encode ≥ 90% of xz `-T0` speed at matched presets).
  (SDK MtCoder path audited, then replaced if scaling < 80% at 4 threads).
- Decode: multithreaded LZMA2 (like xz `-T0`, decode of chunked files).
- Match finder in the encoder is the bottleneck to profile first; SIMD for
  match verification and CRC, not premature vectorised parsing.
- `pandaco_xz`-compatible CLI where it does not hurt: `pandaco e|d|t|l`,
  streaming stdin/stdout, `.xz`-format-compatible output where applicable.

## 3. Compatibility
- `.xz` output: match xz format semantics, test suite includes `xz -t` checks
  and `xz -l` metadata equivalence on our own files.
- `.lzma` (alone) format supported for legacy; note: no `.7z` in v1.
- CLI flags: mirror xz where sensible (`-0`..`-9`, `-e`, `-T`, `-k`, `-c`,
  `-v`, `--check=crc64|sha256`, `--format=xz|lzma`).
- Stable ABI from 1.0; versioned symbols on Linux.

## 4. API and CLI
- **Library name: `libbamboozmr`** (30 Dec 2026 — bamboo + ooze + ZMR: the panda's food, Ace's slime, and the range coder, with a nod to "bamboozle". Picked by Ace from the full candidate list and agreed by Benjamin). Build target `bamboozmr`, producing `libbamboozmr.a` / `libbamboozmr.so` on POSIX and `bamboozmr.dll` / `bamboozmr.lib` on Windows; pkg-config file `libbamboozmr.pc`, CMake package `Bamboozmr`.
  The ZMR tail is deliberate and technically accurate: LZMA's entropy coder has always been a range encoder (range coding being the patent-free implementation of arithmetic coding) — there was never an official "LZMR" rename upstream, but our coder is a range coder and the name says so.
  The public header and C API prefix stay `pandaco` (`pandaco.h`, `pandaco_*`) — the library's file name and the API namespace are deliberately separate, as with liblzma's `lzma.h`.
- Clean C11 streaming API in `include/pandaco/pandaco.h`: init once, no global
  state, no hidden allocations; errors as `pandaco_result` (0 ok, < 0 fail).
- CLI `pandaco` mirrors xz flags; library `libpandaco` shares the same core.
- Rust bindings after the C API is stable; Python via `ctypes` first, `PyO3`
  later if demand warrants.

## 5. Safety
- C: `-Wall -Wextra -Werror`, ASan/UBSan/MSan in CI for the test suite.
- Rust: no `unsafe` blocks in our components.
- Fuzzing: round-trip, delta, and malformed-header corpora; every crash is a
  blocker until fixed.
- All external input is length-checked before parsing; no `malloc` without
  size validation; dictionary size clamped to available memory.

## 6. Presets, benchmark protocol, roadmap
| Preset | Dict | Mode | Notes |
|---|---|---|---|
| `-0`..`-6` | 256 KiB–8 MiB | Fast | Match xz fast presets |
| `-7`..`-9` | 8–64 MiB | Normal | Match xz normal presets |
| `-9e` | 64 MiB | Extreme | Optimal parsing, lazy-deep search |

Benchmark corpora: enwik9 (1 GiB), silesia (211 MiB), linux-6.x.tar (~1 GiB),
random.bin (100 MiB, incompressible, speed floor). Method: `bench/run.sh`
builds both PandaCo and xz 5.8.5 from source on the same machine, runs each
preset 5×, reports median ratio, encode/decode throughput, peak RSS, CPU
time. No cherry-picking: all presets, all corpora, published as CSV + summary.

Roadmap: v0.1 baseline parity (SDK build, CLI wrapping SDK encoder,
round-trip tests, bench harness live) → v0.2 optimal parsing + hybrid match
finder → v0.3 multithreaded LZMA2 + SIMD → v1.0 stable C API + Rust
bindings, `.xz` byte-compat verified, fuzz-clean.

## Direction change, 30 Dec 2026 (Benjamin)
Original plan in `docs/ROADMAP.md` assumed wrapping SDK, then optimising.
New direction: ground-up reimplementation based on the public-domain SDK
(see `docs/BASELINE.md`), engineered to beat XZ Utils / liblzma. The
public-domain baseline gives a clean legal base, and reimplementation gives
full control of ratio, speed, threading, safety and API ergonomics.
