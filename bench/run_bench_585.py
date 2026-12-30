#!/usr/bin/env python3
"""PandaCo bench vs XZ Utils 5.8.5 (local build) — trimmed protocol.
Median-of-3 (the median-of-5 protocol timed out at 20 min on 30 Dec 2026).
Tools: SDK baseline LzmaUtil vs build/xz-5.8.5/bin/xz, LZMA1 + native .xz.
Writes bench/results/xz585.json incrementally after each row."""
import subprocess, time, statistics, json, pathlib, sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
BASELINE = ROOT / "build/baseline/lzma"
XZ = ROOT / "build/xz-5.8.5/bin/xz"
CORPORA = ROOT / "bench/corpora"
OUT = ROOT / "bench/results/xz585.json"
RUNS = 3

def med(cmd, runs=RUNS):
    ts = []
    for _ in range(runs):
        t0 = time.perf_counter()
        subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True, timeout=600)
        ts.append(time.perf_counter() - t0)
    return statistics.median(ts)

def save(data):
    OUT.parent.mkdir(parents=True, exist_ok=True)
    OUT.write_text(json.dumps(data, indent=2))

def main():
    assert XZ.exists(), XZ
    print(subprocess.run([str(XZ), "--version"], capture_output=True, text=True).stdout, flush=True)
    data = {}
    for path in sorted(p for p in CORPORA.iterdir() if p.is_file()):
        size = path.stat().st_size
        rows = []
        print(f"== {path.name} ({size}) ==", flush=True)
        tmp = pathlib.Path("/tmp/pandaco585.out")
        enc = med([str(BASELINE), "e", str(path), str(tmp)])
        comp = tmp.stat().st_size
        dec = med([str(BASELINE), "d", str(tmp), "/tmp/pandaco585.dec"])
        ok = subprocess.run(["cmp", "-s", str(path), "/tmp/pandaco585.dec"]).returncode == 0
        rows.append(dict(tool="sdk-baseline", format="lzma1", out=comp, ratio=round(comp/size, 4),
                         enc_s=round(enc, 3), dec_s=round(dec, 3), roundtrip_ok=ok))
        print(rows[-1], flush=True)
        for preset, fmt in [("-0","lzma"),("-3","lzma"),("-6","lzma"),("-9e","lzma"),("-0","xz"),("-6","xz")]:
            enc = med([str(XZ), "-c", preset, f"--format={fmt}", str(path)])
            out = subprocess.run([str(XZ), "-c", preset, f"--format={fmt}", str(path)],
                                 capture_output=True, check=True).stdout
            tmp.write_bytes(out)
            dec = med([str(XZ), "-d", "-c", str(tmp)])
            rows.append(dict(tool=f"xz585 {preset}", format=fmt, out=len(out), ratio=round(len(out)/size, 4),
                             enc_s=round(enc, 3), dec_s=round(dec, 3), roundtrip_ok=None))
            print(rows[-1], flush=True)
        data[path.name] = rows
        save(data)
    print("DONE", OUT, flush=True)

if __name__ == "__main__":
    main()
