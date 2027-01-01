#!/usr/bin/env python3
"""run_bench_phase1.py - Phase 1 bench: libbamboozmr (BZMR) vs liblzma (XZ).

The 7ZLAF role: XZ container (liblzma) vs the native BZMR stream, both at
preset 6, 8 MiB dict, single-threaded. The liblzma side is CPython's _lzma
module (statically linked liblzma, in-process, codec-only timing); the
PandaCo side is build/bzmr_bench.exe (codec-only timing via QPC, median of
5). Same corpora, same machine, back to back.

Bars (from the Phase 1 brief):
  - output size within +/-1% of liblzma
  - decode no more than 25% slower than liblzma

Usage: python bench/run_bench_phase1.py
Writes: bench/results/<date>-phase1.json and .md
"""
import hashlib
import json
import lzma
import pathlib
import statistics
import subprocess
import sys
import time

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parent
BENCH_EXE = ROOT / "build" / "bzmr_bench.exe"
CORPORA = HERE / "corpora"
RESULTS = HERE / "results"
RUNS = 5

# (file, delta, preset, note) - preset 6 rows are the bar rows; the
# fast-preset rows are reference only
PLAN = [
    ("audio_sine_8m.bin",  4, 6, "DAW audio payload; delta-4 both sides"),
    ("audio_noisy_8m.bin", 4, 6, "noisy audio; delta-4 both sides"),
    ("code_8m.txt",         0, 6, "repo source; no filter"),
    ("mixed_8m.bin",        0, 6, "structured records; no filter"),
]
# Reference rows: fast preset. PandaCo side still uses the auto dict rule
# (8 MiB here), liblzma side uses its preset-1 default (1 MiB), so the
# dicts differ - reference only, not a bar row.
EXTRA = [
    ("audio_sine_8m.bin", 4, 1, "fast-preset reference (dicts differ)"),
    ("code_8m.txt",        0, 1, "fast-preset reference (dicts differ)"),
]


def xz_side(data: bytes, delta: int, preset: int):
    """liblzma via CPython: XZ container, LZMA2, optional delta prefilter.
    Codec-only timing (data already resident)."""
    filters = []
    if delta:
        filters.append({"id": lzma.FILTER_DELTA, "dist": delta})
    filters.append({"id": lzma.FILTER_LZMA2, "preset": preset})
    encs, decs = [], []
    comp = b""
    for _ in range(RUNS):
        t0 = time.perf_counter()
        comp = lzma.compress(data, format=lzma.FORMAT_XZ, filters=filters)
        t1 = time.perf_counter()
        dec = lzma.decompress(comp, format=lzma.FORMAT_XZ)
        t2 = time.perf_counter()
        encs.append(t1 - t0)
        decs.append(t2 - t1)
    if dec != data:
        raise RuntimeError("liblzma round-trip mismatch")
    return dict(out=len(comp),
                enc_s=statistics.median(encs),
                dec_s=statistics.median(decs),
                enc_mbps=len(data) / 1e6 / statistics.median(encs),
                dec_mbps=len(data) / 1e6 / statistics.median(decs))


def pandaco_side(path: pathlib.Path, delta: int, preset: int):
    """bzmr_bench.exe: codec-only, median of RUNS, round-trip verified."""
    r = subprocess.run(
        [str(BENCH_EXE), str(path), str(preset), str(delta), str(RUNS)],
        capture_output=True, text=True, check=True)
    kv = {}
    for tok in r.stdout.split():
        if "=" in tok:
            k, v = tok.split("=", 1)
            kv[k] = v
    if kv.get("rt") != "1":
        raise RuntimeError("bzmr_bench round-trip failed for " + str(path))
    n = int(kv["in"])
    enc_ns, dec_ns = int(kv["enc_ns"]), int(kv["dec_ns"])
    return dict(out=int(kv["out"]), ratio=float(kv["ratio"]),
                enc_s=enc_ns / 1e9, dec_s=dec_ns / 1e9,
                enc_mbps=n / 1e6 / (enc_ns / 1e9),
                dec_mbps=n / 1e6 / (dec_ns / 1e9),
                enc_peak=int(kv["enc_peak"]), dec_peak=int(kv["dec_peak"]),
                dict=int(kv["dict"]))


def sha256_of(p: pathlib.Path) -> str:
    h = hashlib.sha256()
    with open(p, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def main() -> int:
    if not BENCH_EXE.exists():
        print("missing build/bzmr_bench.exe - build first", file=sys.stderr)
        return 1
    rows = []
    plan = PLAN + EXTRA
    for fname, delta, preset, note in plan:
        path = CORPORA / fname
        data = path.read_bytes()
        print("== {0} delta={1} preset={2} ({3} bytes)".format(
            fname, delta, preset, len(data)), flush=True)
        xz = xz_side(data, delta, preset)
        pc = pandaco_side(path, delta, preset)
        size_delta_pct = (pc["out"] - xz["out"]) / xz["out"] * 100.0
        dec_ratio = pc["dec_s"] / xz["dec_s"]
        enc_ratio = pc["enc_s"] / xz["enc_s"]
        row = dict(file=fname, delta=delta, preset=preset, note=note,
                   in_bytes=len(data), sha256=sha256_of(path),
                   xz=xz, bzmr=pc,
                   size_delta_pct=round(size_delta_pct, 3),
                   dec_ratio=round(dec_ratio, 3),
                   enc_ratio=round(enc_ratio, 3),
                   bar=("primary" if preset == 6 else "reference"))
        rows.append(row)
        verdict = ""
        if preset == 6:
            ok_s = abs(size_delta_pct) <= 1.0
            ok_d = dec_ratio <= 1.25
            verdict = "PASS" if (ok_s and ok_d) else "FAIL"
            row["verdict"] = verdict
            row["size_bar"] = ok_s
            row["decode_bar"] = ok_d
        print("   xz   out={out:>9} enc={enc_mbps:5.1f} dec={dec_mbps:5.1f} MB/s"
              .format(**xz))
        print("   bzmr out={out:>9} enc={enc_mbps:5.1f} dec={dec_mbps:5.1f} MB/s"
              "  size {sd:+.2f}%  dec x{dr:.3f}  {v}"
              .format(sd=size_delta_pct, dr=dec_ratio, v=verdict, **pc))

    RESULTS.mkdir(parents=True, exist_ok=True)
    stamp = time.strftime("%Y-%m-%d")
    jpath = RESULTS / (stamp + "-phase1.json")
    jpath.write_text(json.dumps(dict(
        date=stamp, runs=RUNS, machine="Windows (this box)",
        liblzma="CPython {0} _lzma (static liblzma)".format(sys.version.split()[0]),
        pandaco="bzmr_bench.exe (bamboozmr.lib, QPC)",
        bars=dict(size_pct=1.0, decode_ratio=1.25),
        rows=rows), indent=2))
    print("wrote " + str(jpath))

    # ---- markdown report ----
    mpath = RESULTS / (stamp + "-phase1.md")
    L = []
    L.append("# Phase 1 benchmark - libbamboozmr (BZMR) vs liblzma (XZ)")
    L.append("")
    L.append("Generated {0} by bench/run_bench_phase1.py. Machine: this "
             "Windows box. liblzma side: CPython {1} `_lzma` (statically "
             "linked liblzma), XZ container, LZMA2 preset {{"
             "6/1/0}}, optional delta-4 prefilter - the 7ZLAF role. "
             "PandaCo side: `bzmr_bench.exe` linking bamboozmr.lib, "
             "preset-matched BZMR, delta matched, CRC-64 on, dict from "
             "the auto rule (next pow2 >= input, the 7ZLAF rule - 8 MiB "
             "here, matching liblzma's preset-6 dict; the fast-preset "
             "reference rows therefore use a larger dict than liblzma's "
             "preset-1 default and are reference only). Median of "
             "{2} runs, codec-only timing on both sides (no process or "
             "file I/O inside the timed region).".format(
                 stamp, sys.version.split()[0], RUNS))
    L.append("")
    L.append("Bars: output within +/-1% of liblzma; decode no more than "
             "25% slower (ratio <= 1.25). Preset-6 rows are the bar rows; "
             "fast-preset rows are reference.")
    L.append("")
    L.append("## Corpora")
    L.append("")
    L.append("| file | bytes | sha256 |")
    L.append("|---|---|---|")
    seen = set()
    for r in rows:
        if r["file"] in seen:
            continue
        seen.add(r["file"])
        L.append("| {0} | {1} | `{2}` |".format(
            r["file"], r["in_bytes"], r["sha256"]))
    L.append("")
    L.append("## Results")
    L.append("")
    L.append("| corpus | delta | preset | tool | out bytes | ratio | enc MB/s | dec MB/s | size vs xz | dec ratio |")
    L.append("|---|---|---|---|---|---|---|---|---|---|")
    for r in rows:
        xz, pc = r["xz"], r["bzmr"]
        sd = "-" if r["bar"] != "primary" else "{0:+.2f}%".format(r["size_delta_pct"])
        dr = "-" if r["bar"] != "primary" else "x{0:.3f}".format(r["dec_ratio"])
        L.append("| {0} | {1} | {2} | xz (liblzma) | {3:,} | {4:.4f} | {5:.1f} | {6:.1f} | {7} | {8} |"
                 .format(r["file"], r["delta"], r["preset"], xz["out"],
                         xz["out"] / r["in_bytes"], xz["enc_mbps"],
                         xz["dec_mbps"], sd, dr))
        L.append("| {0} | {1} | {2} | **bzmr** | {3:,} | {4:.4f} | {5:.1f} | {6:.1f} | {7} | {8} |"
                 .format(r["file"], r["delta"], r["preset"], pc["out"],
                         pc["out"] / r["in_bytes"], pc["enc_mbps"],
                         pc["dec_mbps"], sd, dr))
    L.append("")
    L.append("## Memory (decoder peaks, PandaCo side)")
    L.append("")
    L.append("| corpus | preset | enc peak | dec peak | dict |")
    L.append("|---|---|---|---|---|")
    for r in rows:
        pc = r["bzmr"]
        L.append("| {0} | {1} | {2:,} | {3:,} | {4:,} |".format(
            r["file"], r["preset"], pc["enc_peak"], pc["dec_peak"],
            pc["dict"]))
    L.append("")
    L.append("## Verdict")
    L.append("")
    for r in rows:
        if r["bar"] != "primary":
            continue
        L.append("- **{0}**: size {1:+.2f}%, decode x{2:.3f} -> **{3}**"
                 .format(r["file"], r["size_delta_pct"], r["dec_ratio"],
                         r["verdict"]))
    L.append("")
    L.append("Encode ratios (bzmr/xz): " + ", ".join(
        "{0} x{1:.2f}".format(r["file"], r["enc_ratio"]) for r in rows))
    L.append("")
    mpath.write_text("\n".join(L) + "\n")
    print("wrote " + str(mpath))
    return 0


if __name__ == "__main__":
    sys.exit(main())