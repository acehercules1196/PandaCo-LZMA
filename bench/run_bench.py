#!/usr/bin/env python3
"""PandaCo LZMA preliminary bench harness.

Median-of-5, same machine/files/settings where the tools allow it.
Compares:
  - SDK baseline LzmaUtil (fixed default props, LZMA1 .lzma, single-thread)
  - xz --format=lzma at -0/-3/-6/-9e (closest apples-to-apples container)
  - xz native .xz at -6 and -6 -T0 (what users actually run)

This is NOT the v0.1 report: local xz is whatever `xz --version` says,
and PandaCo's own CLI does not exist yet. Results are labelled preliminary.
"""
import subprocess, time, os, sys, statistics, json, pathlib

ROOT = pathlib.Path(__file__).resolve().parent.parent
BASELINE = ROOT / "build/baseline/lzma"
CORPORA = ROOT / "bench/corpora"
RUNS = 5

def timed(cmd):
    best = []
    for _ in range(RUNS):
        t0 = time.perf_counter()
        subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True)
        best.append(time.perf_counter() - t0)
    return statistics.median(best)

def bench_file(path):
    size = path.stat().st_size
    rows = []
    tmp = pathlib.Path("/tmp/pandaco-bench-out")
    # SDK baseline encode/decode
    enc_t = timed([str(BASELINE), "e", str(path), str(tmp)])
    comp = tmp.stat().st_size
    dec_t = timed([str(BASELINE), "d", str(tmp), "/tmp/pandaco-bench-dec"])
    ok = subprocess.run(["cmp", "-s", str(path), "/tmp/pandaco-bench-dec"]).returncode == 0
    rows.append(dict(tool="sdk-baseline (default, 1T)", format="lzma1", in_bytes=size, out_bytes=comp,
                     ratio=round(comp/size, 4), enc_s=round(enc_t, 3), dec_s=round(dec_t, 3),
                     enc_MBps=round(size/1e6/enc_t, 1), dec_MBps=round(size/1e6/dec_t, 1), roundtrip_ok=ok))
    for preset, fmt, extra in [("-0","lzma",[]),("-3","lzma",[]),("-6","lzma",[]),("-9e","lzma",[]),
                               ("-6","xz",[]),("-6","xz",["-T0"]),("-0","xz",[])]:
        name = f"xz {preset} --format={fmt} {' '.join(extra)}".strip()
        enc_t = timed(["xz","-k","-c",preset,f"--format={fmt}",*extra,str(path)] + [])
        # xz -c writes to stdout; timed() discards it, so get size separately once
        out = subprocess.run(["xz","-k","-c",preset,f"--format={fmt}",*extra,str(path)], capture_output=True, check=True).stdout
        comp = len(out)
        tmp.write_bytes(out)
        dec_t = timed(["xz","-d","-c",str(tmp)])
        rows.append(dict(tool=name, format=fmt, in_bytes=size, out_bytes=comp,
                         ratio=round(comp/size,4), enc_s=round(enc_t,3), dec_s=round(dec_t,3),
                         enc_MBps=round(size/1e6/enc_t,1) if enc_t else None,
                         dec_MBps=round(size/1e6/dec_t,1) if dec_t else None, roundtrip_ok=None))
    return rows

def main():
    files = [p for p in sorted(CORPORA.iterdir()) if p.is_file() and p.name != "README.md"]
    if not files:
        print("No corpora in bench/corpora/", file=sys.stderr); sys.exit(1)
    all_rows = {}
    for f in files:
        print(f"== {f.name} ({f.stat().st_size} bytes) ==", flush=True)
        all_rows[f.name] = bench_file(f)
        for r in all_rows[f.name]:
            print(r)
    out = ROOT / "bench/results/preliminary.json"
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps(all_rows, indent=2))
    print(f"\nWrote {out}")

if __name__ == "__main__":
    main()
