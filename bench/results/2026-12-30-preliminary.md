# Preliminary benchmark — 30 Dec 2026 (NOT the v0.1 report)

Machine: PandaBot Linux VM, 4 cores, 7.8 GiB RAM.
Tools: pristine LZMA SDK 26.07 LzmaUtil baseline (default props, LZMA1, 1 thread)
vs local xz 5.4.5 (not 5.8.5 — that still needs building from source).
Protocol: median-of-5, same file, encode and decode timed separately.

## binary.tar — 17,725,440 bytes (system executables) — COMPLETE

| Tool | Out bytes | Ratio | Enc s | Enc MB/s | Dec s | Dec MB/s |
|---|---|---|---|---|---|---|
| SDK baseline (default, 1T) | 4,821,960 | 0.2720 | 6.835 | 2.6 | 0.528 | 33.6 |
| xz -0 --format=lzma | 5,875,822 | 0.3315 | 1.615 | 11.0 | 0.572 | 31.0 |
| xz -3 --format=lzma | 5,330,464 | 0.3007 | 7.044 | 2.5 | 0.558 | 31.7 |
| xz -6 --format=lzma | 4,877,290 | 0.2752 | 14.034 | 1.3 | 0.482 | 36.8 |
| xz -9e --format=lzma | 4,820,036 | 0.2719 | 15.041 | 1.2 | 0.508 | 34.9 |
| xz -6 --format=xz | 4,878,096 | 0.2752 | 12.612 | 1.4 | 0.495 | 35.8 |
| xz -6 --format=xz -T0 | 4,878,104 | 0.2752 | 13.148 | 1.3 | 1.014 | 17.5 |
| xz -0 --format=xz | 5,876,772 | 0.3315 | 7.609 | 2.3 | 2.510 | 7.1 |

SDK baseline round-trip on binary.tar verified byte-exact.

### Reading
- The SDK's default preset is essentially an xz -9e-class ratio (0.2720 vs
  0.2719) at about 2x the encode speed of xz -9e / -6 in LZMA1 format.
- xz -0 is 4.2x faster to encode than the SDK default but 22% larger output.
  That gap is exactly what PandaCo's fast presets (-0..-2) are meant to close:
  there is currently no fast mode in the SDK util at all.
- Decode speed is a wash (~31-37 MB/s everywhere, single-thread).
- Oddity to investigate, not a claim: xz -6 -T0 was no faster than -6 on this
  17 MB file and its decode measured slower; xz -0 --format=xz also measured
  far slower than --format=lzma. Small-file / VM noise is suspected; the v0.1
  protocol needs larger corpora and per-run logs before quoting these.

## code.tar — 12,513,280 bytes (headers + Python stdlib) — TRIMMED RUN

The full median-of-5 run hit the 20-minute harness timeout during code.tar,
so this table is a follow-up trimmed run: median-of-3, LZMA1 format only.
Do not mix it directly with the median-of-5 binary.tar table above.

| Tool | Out bytes | Ratio | Enc s | Dec s |
|---|---|---|---|---|
| SDK baseline (default, 1T) | 1,509,252 | 0.1206 | 13.636 | 0.620 |
| xz -0 --format=lzma | 1,984,146 | 0.1586 | 2.711 | 1.193 |
| xz -6 --format=lzma | 1,472,672 | 0.1177 | 40.783 | 1.090 |
| xz -9e --format=lzma | 1,452,000 | 0.1160 | 54.101 | 0.634 |

Reading: same pattern as binary.tar, sharper. The SDK default sits between
xz -6 and -9e on ratio but encodes ~3x faster than xz -6 and ~4x faster
than xz -9e on this source corpus. xz -0 is ~5x faster than the SDK and
~31% larger — again, the fast-preset gap PandaCo has to close. Source code
is also far slower for xz's bt4 presets than executables were (40-54 s for
12 MB), which is what blew the original 20-minute timeout.

## Still required for the real v0.1 report
- Build XZ Utils 5.8.5 from source (local xz is 5.4.5).
- PandaCo's own CLI (presets, threading) — these numbers are the SDK baseline.
- Silesia (or equivalent standard) corpus — download failed 30 Dec 2026
  (transfer closed mid-download); local corpora used instead for now.
- Trim bench protocol so a full run finishes well inside its timeout.
