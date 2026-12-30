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
- Decode: multithreaded LZMA2 (like xz `-T0`, decode of chunked files).
- Match finder in the encoder is the bottleneck to profile first; SIMD for
  match verification and CRC, not premature vectorised parsing.
- `pandaco_xz`-compatible CLI where it does not hurt: `pandaco e|d|t|l`,
  streaming stdin/stdout, `.xz`-format-compatible output where applicable.

## 3. Safety
- No `unsafe` blocks in Rust components; C code built with `-Wall -Wextra
  -Werror`, ASan/UBSan/MSan in CI for the test suite.
- Fuzzing: round-trip, delta, and malformed-header corpora; every crash is a
  blocker until fixed.
- All external input is length-checked before parsing; no `malloc` without
  size validation; dictionary size clamped to available memory.

## 4. API and CLI
- **Library name: `libbamboozmr`** (30 Dec 2026 — bamboo + ooze + ZMR: the panda's food, Ace's slime, and the range coder, with a nod to "bamboozle". Picked by Ace from the full candidate list and agreed by Benjamin). Build target `bamboozmr`, producing `libbamboozmr.a` / `libbamboozmr.so` on POSIX and `bamboozmr.dll` / `bamboozmr.lib` on Windows; pkg-config file `libbamboozmr.pc`, CMake package `Bamboozmr`.
  The ZMR tail is deliberate and technically accurate: LZMA's entropy coder has always been a range encoder (range coding being the patent-free implementation of arithmetic coding) — there was never an official "LZMR" rename upstream, but our coder is a range coder and the name says so.
  The public header and C API prefix stay `pandaco` (`pandaco.h`, `pandaco_*`) — the library's file name and the API namespace are deliberately separate, as with liblzma's `lzma.h`.
- Clean C11 streaming API: `pandaco_stream`, `pandaco_compress`,
  `pandaco_decompress`, no global state, no hidden allocations.
- Rust bindings after the C API is stable; Python bindings via `ctypes`
  initially, `PyO3` later if demand warrants.
- CLI `pandaco` and library `libpandaco` share the same core; the CLI is a
  thin wrapper, not a separate implementation.

## 5. Compatibility
- `.xz` format output byte-identical to xz at matched presets where possible;
  `.lzma` (alone) format supported for legacy.
- CLI flags: mirror xz where sensible (`-0`..`-9`, `-e`, `-T`, `-k`, `-c`,
  `-v`, `--check=crc64|sha256`, `--format=xz|lzma`).
- Library API: stable ABI from 1.0; versioned symbols on Linux.

## 6. What we will not do (yet)
- No `.7z` archive format in v1; `.xz`/`.lzma` streams only.
- No new entropy coder in v1: range coding as in SDK, optimised, not replaced.
- No async API in v1; streaming is synchronous with caller-managed threads.

## Benchmark protocol
| Corpus | Size | Notes |
|---|---|---|
| enwik9 | 1 GiB | Wikipedia text, ratio test |
| silesia | 211 MiB | Mixed, standard corpus |
| linux-6.x.tar | ~1 GiB | Real-world tarball |
| random.bin | 100 MiB | Incompressible, speed floor |

Method: `bench/run.sh` builds both PandaCo and xz 5.8.5 from source on the
same machine, runs each preset 5×, reports median ratio, encode/decode
throughput, peak RSS, and CPU time. No cherry-picking: all presets, all
corpora, published as CSV + summary table.

## Roadmap
- v0.1 — Baseline parity: SDK build, `pandaco` CLI wrapping SDK encoder,
  round-trip tests, bench harness live.
- v0.2 — Optimal parsing + hybrid match finder, `-9e`-class presets.
- v0.3 — Multithreaded LZMA2 encode/decode, SIMD match verification.
- v1.0 — Stable C API + Rust bindings, `.xz` byte-compat verified, fuzz-clean.
