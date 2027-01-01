# Handover — UBSan misaligned-store fix in the vendored LZMA SDK (`LzmaEnc.c:3090`)

Date: 2027-01-01 · Repo: `F:\PandaCo-LZMA` (**working tree only — no
commit, no push**, as before) · Brief:
`F:\Models\strata\brief-lzmaenc-ub-fix.md` (PandaBot for Benjamin).
Companion 7ZLAF-side job (re-vendor + commit/push + draft dispatch):
`2027-01-01-lzmaenc-ub-fix-7zlaf.md` in the 7ZLAF repo.

## Why

On 7ZLAF commit `747290f` (v0.0.7.0-b3) the Container workflow's
**Linux Clang C++23 CTest (ASan + UBSan)** job failed (run
[53139729489](https://github.com/TenPandaBNM/7ZLAF-Studio-Portable/actions/runs/53139729489)):
all 4 CTest binaries abort on the same UBSan report — store to misaligned
address for type `UInt32` at `vendor/lzma-sdk-26.07/C/LzmaEnc.c:3090`
(`LzmaEnc_WriteProperties`, reached via `pandaco_encode` →
`xz_compress_bounded`), with `UBSAN_OPTIONS=halt_on_error=1`. Root cause:
line 3090 was `SetUi32(props + 1, v)`; on x86-64 `MY_CPU_LE_UNALIGN` makes
`SetUi32` a direct `*(UInt32*)(p)` store (CpuArch.h:495) and `props + 1`
is unaligned by construction. Benign on x86 hardware, genuine UB,
UBSan-flagged. First time visible because Phase 2 routes encodes through
the SDK encoder instead of liblzma (PandaBot's own Phase 1 cross-check
had flagged the same line).

## The change (working tree)

`vendor\lzma-sdk-26.07\C\LzmaEnc.c` — the single `SetUi32(props + 1, v)`
(now at lines 3090–3095 after the edit) replaced by the brief's
memcpy form, verbatim:

```c
    /* Local patch (PandaCo / 7ZLAF vendored SDK): SetUi32() expands to a
       direct UInt32 store when MY_CPU_LE_UNALIGN is set (CpuArch.h), and
       props + 1 is inherently unaligned — undefined behaviour that trips
       UBSan's alignment check (CI runs halt_on_error=1). memcpy writes
       the identical little-endian bytes and is unaligned-safe. */
    memcpy(props + 1, &v, sizeof(v));
```

`string.h` was already included (line 6); `v` is the function's existing
`UInt32`; the file is uniformly CRLF, newline style preserved; this is
the **only** `SetUi32` in the file and the **only** SDK edit (no
suppressions, no workflow changes, per the brief's hard limits).

## Gates

| Gate | Result | Evidence (`F:\Strata-Phase2\lzmaenc-ub-fix\`) |
|---|---|---|
| **Byte-identity proof** | **IDENTICAL** — pre-patch `pandaco.exe -z sample_input.bin -6 --format=bzmr` (262,144 B deterministic input, sha256 `09c93812…3017`) → output sha256 `71e1e0fdc1cf341110021dc87a57203c487d01010b265bff5c8085b117132ba7` (262,206 B); same encode through the **patched, rebuilt** binary → **same hash, same size**. (The pre-patch binary was available — no stand-in needed.) | `pre\sample_input.bin.bzmr`, `post\sample_input.bin.bzmr`, `pre-patch-output-sha.txt`, `post-patch-output-sha.txt` |
| **Clean rebuild** | `ninja clean` (65 files) + full `ninja`: **64/64 steps, exit 0, 0 `warning` lines** (MSVC 19.44 / vcvars64). (One incremental re-run after a comment-only dash normalisation — `rebuild2.log`.) | `rebuild.log`, `rebuild2.log` |
| **Full suite** | `bzmr_tests.exe`: **214/214 checks, 0 failed, 22 cases**, exit 0. | `test.log` |
| **Fuzz sweep** | `bzmr_fuzz.exe 0xC0FFEE123456789 2000`: **40,420 decodes, 0 fails**, histogram **identical** to the B1-fix and dst_cap-fix runs (`OK=12045 FORMAT=22491 CHECK=1137 MEMLIMIT=3940 OUTPUTCAP=807 CANCELLED=0 STATE=0 INTERNAL=0 ARG=0`). | `fuzz.log` |

## Found but not fixed

- Nothing new. No other sanitizer site surfaced (PandaBot's local
  GCC 14 ASan+UBSan verification on the patched tree: 4/4 pass, 0
  reports; the 7ZLAF Container job re-run is the Clang confirmation —
  see the 7ZLAF handover).
- The four known POSIX-only build defects and every other Phase 1/2 open
  nit: untouched, as before.

## Files touched (working tree)

| File | Change |
|---|---|
| `vendor\lzma-sdk-26.07\C\LzmaEnc.c` | the one memcpy patch (lines 3090–3095) |
| `build\*` | rebuilt artefacts (never committed, as always) |
| `docs\handoffs\2027-01-01-lzmaenc-ub-fix-strata.md` | this file |

*No commits in this repo — working tree only.*