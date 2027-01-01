# Handover — libbamboozmr blocker B1 fix: encode cancel always fires

Date: 2027-01-01 · Repo: F:\PandaCo-LZMA (working tree only — no commits,
pushes, releases, or re-vendoring). Brief: `F:\Models\strata\brief-pandaco-b1-fix.md`
(PandaBot for Benjamin). Root-cause record: Phase 2 handover §8 and
`F:\Strata-Phase2\laneA\evidence\blocker-b1-cancel-bug.md` (lane A).

## Result summary

**Root cause confirmed exactly as lane A diagnosed it.** The encode progress
callback was wired through two separate stack structs: `BzmrProgress prog;`
(holding the cancel pointer) and `ICompressProgress prog_vt;` (the vtable).
`&prog_vt` was what reached `Lzma2Enc_Encode2`; the SDK handed that same
pointer back to `Bzmr_Progress`, which cast it to `BzmrProgress*` and read
`p->cancel` — actually `prog_vt.Progress`, the callback's own function
pointer (non-zero on MSVC x64) — so the first progress callback returned
`SZ_ERROR_PROGRESS` and every `pandaco_encode` with a non-NULL `eo.cancel`
returned `PANDACO_ERROR_CANCELLED`. No improvisation needed; the fix is
lane A's suggested one-struct wiring, applied as suggested.

All four gates pass:

| Gate | Result |
|---|---|
| Clean rebuild (`ninja clean` + `ninja`, MSVC 19.44 / BuildTools 14.44.35207, x64) | 64/64 objects + links, **0 warnings** (`build\rebuild_b1.log`; later incremental rebuilds also 0) |
| Full suite (`build\bzmr_tests.exe`) | **214/214 checks, 0 failed, 22 cases** (was 202/202 / 21 cases; +12 checks, +1 case = new t22) — `build\test_b1.log` |
| Fuzz sweep, Phase 1 parameters (`bzmr_fuzz.exe 0xC0FFEE123456789 2000`) | **40,420 decodes, 0 fails**, histogram identical to Phase 1 / dst_cap-fix runs — `build\fuzz_b1.log` |
| Lane A probe3 re-run against the fixed lib | all 6 encodes OK (was 3× CANCELLED); details below |

## The exact change

### `src\bamboo.c` (library fix — the only library file touched)

1. **Lines 143–151** — `BzmrProgress` becomes a single struct with the
   vtable as first member (plus a comment explaining why the offset-0 cast
   must stay valid):

   ```c
   typedef struct { ICompressProgress vt; volatile int *cancel; } BzmrProgress;
   ```

   `Bzmr_Progress` itself is **unchanged** — its `(BzmrProgress *)pp` cast is
   now valid because `&prog.vt == &prog` and `cancel` sits at a stable offset.

2. **Lines 298–299** — the second stack struct is deleted; only
   `BzmrProgress prog; ICompressProgress *prog_ptr = NULL;` remain
   (was `BzmrProgress prog; ICompressProgress prog_vt; ...`).

3. **Lines 401–406** — the wiring passes the vtable that lives *inside*
   `prog`:

   ```c
   if (p.cancel) {
       prog.vt.Progress = Bzmr_Progress;
       prog.cancel = p.cancel;
       prog_ptr = &prog.vt;
   }
   ```

   (was: `prog.cancel = ...; prog_vt.Progress = ...; prog_ptr = &prog_vt;`).

Nothing else changed: `pandaco.h` rev.3 untouched (no API change), the entry
check at line ~318, the `SZ_ERROR_PROGRESS -> PANDACO_ERROR_CANCELLED`
mapping, and every decode path (inline `cancel` checks, no progress thunk)
are as they were. The 7ZLAF repo and its vendored snapshot were not touched.

### `tests\bzmr_tests.c` (new regression case t22)

- Top of file: conditional `<windows.h>` / `<pthread.h>+<time.h>` include for
  the one background thread t22 needs (CMake already links pthread on the
  POSIX branch; MSVC needs nothing extra).
- **Lines 1073–1249**: `probe_src()` (lane A probe3's content formula, so
  the probe and the suite exercise the same inputs), `CancelFlipArgs` +
  `cancel_flipper()` (Win32 thread / pthread variants), and
  `t22_encode_cancel_wiring()` with four groups of checks.
- Line 1292: `t22_encode_cancel_wiring();` registered in `main` after t21.

### What each t22 check proves

1. **Never-set cancel flag, three sizes (145 B / 17,684 B / 1 MiB** — the
   exact probe3 sizes**)** — encode once with `cancel=NULL`, once with
   `cancel=&0` that stays 0 (probe3 options: preset 6, dict 65536, lc/lp/pb=0,
   fb=160, crc64=1). Both must return OK with equal output lengths and
   **byte-identical** output; the flag must still read 0 afterwards. This is
   the path Phase 1 never exercised and the path the bug fired on: before the
   fix all three `cancel=&0` encodes returned CANCELLED. (6 checks)
2. **Pre-set flag** (`cancel=1` before the call) — still
   `PANDACO_ERROR_CANCELLED` via the entry check, i.e. the existing
   behaviour t15 covered is preserved. (1 check)
3. **Mid-encode cancel** — a background thread flips the flag 20 ms into a
   16 MiB encode of **incompressible** LCG data (fb=160 default options);
   the encode must return `PANDACO_ERROR_CANCELLED`, never OK, and the
   flipper must have run. A true mid-encode flip from a second thread was
   practical here — no faking needed. Note: an earlier draft used
   probe3-style content at 8 MiB and the flip landed *after* completion
   (highly compressible content encodes in ~10 ms); incompressible content
   removes the race honestly rather than by retry. (3 checks)
4. **Decode guard** — `dop.cancel=&0` (never set) still decodes a BZMR
   stream byte-identical, guarding the shared-struct change against
   regressions on the decode side, which never had the bug. (2 checks)

12 checks total: 202 + 12 = **214/214**.

## Gate detail

### G1 — clean rebuild

`ninja clean` (65 files) + full `ninja` under vcvars64 in one session:
64/64 steps, exit 0, **zero `warning` lines** in the log. Both library object
sets (static + shared DLL) rebuilt.

### G2 — full suite

`build\bzmr_tests.exe`: `214/214 checks passed, 0 failed (22 cases)`,
exit 0, ~1.0 s wall. t22 section of the log shows all four groups passing,
including `status CANCELLED == CANCELLED` for the mid-encode flip.

### G3 — fuzz sweep, Phase 1 parameters

`build\bzmr_fuzz.exe 0xC0FFEE123456789 2000` (12 seeds × 2000 iters):

```
fuzz: 40420 decodes, 0 fail(s)
  OK=12045 FORMAT=22491 CHECK=1137 MEMLIMIT=3940 OUTPUTCAP=807 CANCELLED=0 STATE=0 INTERNAL=0 ARG=0
```

Histogram **identical** to the Phase 1 run and the dst_cap-fix run
(`build\fuzz_dstcap.log`, dstcap handover G3) — expected: the fix touches
only the encode-side progress wiring, and the fuzzer's decode passes never
set a cancel flag (CANCELLED=0 in all three runs).

### G4 — probe3 re-run

Lane A's `probe3.c` (unmodified) compiled against the fixed
`build\bamboozmr.lib` (`cl /O2 /MD`, workdir `tmp\b1-probe3\`, output
`tmp\b1-probe3\probe3-output.txt`):

```
145B   cancel=&0     st=0 (OK) cap=192     decode w/ cancel=&0: OK match=1
145B   cancel=NULL   st=0 (OK) cap=192     decode w/ cancel=&0: OK match=1
17684B cancel=&0     st=0 (OK) cap=412     decode w/ cancel=&0: OK match=1
17684B cancel=NULL   st=0 (OK) cap=412     decode w/ cancel=&0: OK match=1
1MiB   cancel=&0     st=0 (OK) cap=664     decode w/ cancel=&0: OK match=1
1MiB   cancel=NULL   st=0 (OK) cap=664     decode w/ cancel=&0: OK match=1
```

All three `cancel=&0` sizes flipped from **st=-6 (CANCELLED)** to **st=0
(OK)**, and the caps are byte-for-byte the cancel=NULL caps (192 / 412 / 664,
same as lane A's pre-fix NULL runs). Note: linking probe3 needed explicit
`/MD` — the library is /MD and plain `cl` defaulted to MSVCRT (LNK4098 +
unresolved `__imp_realloc`/`__imp__beginthreadex`); that's a probe build
quirk, not a library change.

## Found but not fixed (left as-is, per the brief)

- **t22 draft note** (test-side, resolved within this job): the first
  mid-encode-flip draft used compressible content and 8 MiB; the encode
  finished before the 20 ms-class flip landed, so the check failed
  honestly. Fixed by incompressible content; no library involvement.
- The **7ZLAF-side follow-ups** stay open by design: re-vendoring the fixed
  library into `third_party\pandaco-lzma\` and restoring the
  `eo.cancel = NULL` workaround in `src\xz_codec.cpp` (lane A's shim
  comment). Separate Benjamin-approved step.
- The **four known POSIX-only build defects**, the CRC table-init race
  observation, and every other Phase 1/2 open nit: untouched.
- No version bump, no packaging, no `vectors/` changes.

## Files touched (working tree)

| File | Change |
|---|---|
| `src\bamboo.c` | B1 fix: one-struct `BzmrProgress` (lines 143–151, 298–299, 401–406) |
| `tests\bzmr_tests.c` | t22 + thread include + main registration (+12 checks) |
| `build\rebuild_b1.log`, `build\test_b1.log`, `build\fuzz_b1.log` | gate evidence |
| `tmp\b1-probe3\` | probe3 re-run: source copy, build log, output |