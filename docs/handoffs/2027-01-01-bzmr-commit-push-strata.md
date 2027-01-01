# Handover — commit & push of the BZMR Phase 1 working tree (approved by Benjamin)

Date: 2027-01-01 · Repo: `F:\PandaCo-LZMA` · Remote: `acehercules1196/PandaCo-LZMA` · Branch: `main`
Author: Strata (session job, Benjamin-approved exception to the working-tree-only rule of the
Phase 1 / dst_cap / B1 / UBSan briefs — commit AND push authorised for this job only).

## What was committed

The full BZMR Phase 1 working tree, split into five logical commits on top of `8f8c04d`
(0.0.5-alpha):

| Commit | Hash | Content |
|---|---|---|
| chore | `b15fe31` (`b15fe310469b73dc1624848852f1d13dc4945e32`) | `.gitignore`: `tmp/`, `*.obj/*.exe/*.dll/*.exp/*.lib`, `build_cfg.log`, `tests/smoke_build.log`, `bench/corpora/*.bin` |
| feat | `e7035f5` (`e7035f59a74642c15f053adbdb549dfe03eb1470`) | Library: `pandaco.h` rev.3, `src/pandaco.c` (framing, detection, XZ decode-only path, delta, CRCs), `src/bamboo.c` (encoder), `src/bzmr_alloc.c` (budgeted allocator), `src/bzmr_internal.h`, `CMakeLists.txt` (libs + CLI + bzmr_tests/fuzz/bench targets), `docs/BZMR-STREAM.md`, `docs/DESIGN.md`, `docs/FULL-USABILITY-CHECKLIST.md` |
| test | `3c75d65` (`3c75d6582eb95f10a9bf7f7a5ae227ac624fc11f`) | `tests/bzmr_tests.c` (22 cases / 214 checks incl. **t21** dst_cap OUTPUTCAP regression and **t22** B1 cancel-flag regression), `tests/fuzz.c`, `tests/smoke.c`, `tests/gen_vectors.py`, `tests/vectors/` fixtures + manifest (7.8 MB, referenced by the suite via `BZMR_VECTORS_DIR`) |
| bench | `603faa2` (`603faa2254ad509b7a5a3463bc16d130544a3add`) | `bench/bench.c`, `bench/make_corpora.py`, `bench/run_bench_phase1.py`, `bench/results/2026-12-31-phase1.{json,md}` |
| docs | `8fa46eb` (`8fa46eb4760c381db4538d3eee70888e4010c6be`) | The four prior handovers: phase1, dstcap-fix, b1-fix, lzmaenc-ub-fix |

The dst_cap OUTPUTCAP fix and the B1 cancel-flag fix land **inside the same files** as the
Phase 1 implementation (`src/pandaco.c`, `tests/bzmr_tests.c`), so they are recorded in the
feat/test commit messages rather than split by hunk — the working tree is a single snapshot
with no per-fix commit boundaries left in it.

## Test result (pre-commit gate)

`cmake --build build` (ninja, MSVC): up to date, 0 work. `build\bzmr_tests.exe`:
**214/214 checks passed, 0 failed, 22 cases, exit 0** — as expected. Cases 21 (dst_cap) and
22 (B1 cancel) both pass.

## Push result

`git push origin main` → **`8f8c04d..8fa46eb  main -> main`**. Verified:
`git ls-remote origin refs/heads/main` = `8fa46eb4760c381db4538d3eee70888e4010c6be`,
tree clean, `main...origin/main` level. CI/workflow runs not watched, per brief.

### Remote-name note

GitHub responded to the push with *"This repository moved. Please use the new location:
https://github.com/acehercules1196/PandaCo-LZMR.git"* — the repo appears to have been renamed
to **PandaCo-LZMR** server-side at some point. The push landed fine via redirect and the ref
is confirmed at `8fa46eb`; the local `origin` still points at the old
`PandaCo-LZMA` URL. Not renamed here (out of scope); a future job may want to
`git remote set-url origin https://github.com/acehercules1196/PandaCo-LZMR.git`.

## Left uncommitted on purpose (all now gitignored)

- `tmp/` — probe/scratch tree (`dstcap_probe.*`, `lzma2test.*`, `*.obj`, `.bzmr`/`.bin` samples, logs).
- `tests/smoke.exe`, `tests/smoke.obj`, `tests/bamboozmr_shared.dll`, `tests/smoke_build.log` — ad-hoc build outputs.
- `build_cfg.log` — build log.
- `bench/corpora/*.bin` (3 × 8 MiB: `audio_noisy_8m`, `audio_sine_8m`, `mixed_8m`) — regenerable via `bench/make_corpora.py`, consistent with the existing ignore of `*.tar`/`*.txt` corpora.

## Known gap: the UBSan patch lives in gitignored `vendor/`

The `LzmaEnc.c` memcpy UBan patch (~line 3090, `LzmaEnc_WriteProperties`) is in
`vendor\lzma-sdk-26.07\C\LzmaEnc.c`. `vendor/` has been in `.gitignore` since before Phase 1
and the SDK (729 files, ~10 MB) was never committed to this repo, so the patch could not be
committed without a vendor-tracking policy decision. **The verbatim patch text is recorded in
`docs/handoffs/2027-01-01-lzmaenc-ub-fix-strata.md`** (committed in `8fa46eb`), so it is
recoverable from a fresh checkout + SDK drop. Follow-up options for a future job: commit the
whole vendored SDK, or vendor only the patched file, or keep a `patches/` dir.

## This handover

Written and pushed as the closing commit of this job (itself on top of `8fa46eb`);
see `git log` for its hash.