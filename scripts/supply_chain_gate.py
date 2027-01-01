#!/usr/bin/env python3
"""Supply-chain gate for PandaCo-LZMR (XZ-class backdoor checks).

Implements, as a fail-closed CI gate:
  1. Distribution-vs-git divergence: extracted vendor/ tree must match the
     committed pinned manifest exactly (no additions/removals/changes).
  2. Pinned per-file manifest for vendored/fetched code
     (supply-chain/vendor-manifest.txt: path, size, CRC32, SHA-256 where
     pinned; --write-vendor-manifest regenerates with full SHA-256).
  3. Binary fixture provenance: every binary/non-text file in the repo must
     be listed in supply-chain/binary-provenance.txt with SHA-256, origin
     and regeneration route. Unlisted or changed blobs fail.
  4. Build-script anomaly scan: CMake/Makefile/shell/PowerShell/batch build
     machinery is grepped for XZ tells (decoding data out of test files,
     piping fixtures through sed/tr/decompressors, eval of generated code,
     reading outside the source tree, network fetch at build time).
     Matches fail unless allowlisted in supply-chain/build-scan-allowlist.txt
     with a reason.
  8. Performance tripwire: --perf-check compares bzmr_bench output against
     supply-chain/perf-baseline.json; regression beyond threshold fails.
     With no baseline numbers yet it reports only (first run establishes
     the baseline; commit it to arm the gate).

Report-only helpers (checks 6-7, wired continue-on-error in CI):
  6. --hash-tree prints SHA-256 of a tree for reproducible-build compare.
  7. --symbol-report dumps dynamic symbols/IFUNC/linkage via readelf/nm
     when available, for diffing against a committed baseline.

Check 5 (network-isolated build) is a workflow job, not this script.

Exit 0 = pass, 1 = gate failure, 2 = usage/setup error. Fail-closed:
missing manifests, unreadable files and unknown formats are failures,
never silent passes.
"""
from __future__ import annotations

import argparse
import binascii
import hashlib
import json
import math
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SUPPLY = ROOT / "supply-chain"
VENDOR_MANIFEST = SUPPLY / "vendor-manifest.txt"
BINARY_PROVENANCE = SUPPLY / "binary-provenance.txt"
ALLOWLIST = SUPPLY / "build-scan-allowlist.txt"
PERF_BASELINE = SUPPLY / "perf-baseline.json"

SKIP_DIRS = {".git", "vendor", "build", "dist", "stage", "release-dist",
             "__pycache__", "tmp", "bench/corpora", "bench/corpora-small"}
TEXT_SUFFIXES = {
    ".c", ".h", ".cpp", ".hpp", ".py", ".sh", ".ps1", ".bat", ".md", ".txt",
    ".json", ".yml", ".yaml", ".toml", ".cmake", ".gitignore", ".license",
    ".asm", ".s", ".def", ".rc", ".in", ".cfg", ".ini", ".log",
}
TEXT_NAMES = {"CMakeLists.txt", "Makefile", "LICENSE", "README", ".gitignore"}


def sha256_of(p: Path) -> str:
    h = hashlib.sha256()
    with p.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def crc32_of(p: Path) -> str:
    crc = 0
    with p.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            crc = binascii.crc32(chunk, crc)
    return format(crc & 0xFFFFFFFF, "08x")


def rel(p: Path) -> str:
    return p.relative_to(ROOT).as_posix()


# --- Checks 1+2: vendor manifest -------------------------------------------

def parse_vendor_manifest() -> dict[str, tuple[int, str, str]]:
    if not VENDOR_MANIFEST.exists():
        raise SystemExit(f"FAIL: missing {rel(VENDOR_MANIFEST)} (fail-closed)")
    entries: dict[str, tuple[int, str, str]] = {}
    for line in VENDOR_MANIFEST.read_text(encoding="utf-8").splitlines():
        if not line or line.startswith("#"):
            continue
        parts = line.split("\t")
        if len(parts) != 4:
            raise SystemExit(f"FAIL: malformed vendor manifest line: {line!r}")
        path, size, crc, sha = parts
        entries[path] = (int(size), crc, sha)
    if not entries:
        raise SystemExit("FAIL: vendor manifest is empty (fail-closed)")
    return entries


def vendor_tree_files() -> dict[str, Path]:
    vendor = ROOT / "vendor"
    if not vendor.is_dir():
        raise SystemExit("FAIL: vendor/ not present; run fetch-sdk first (fail-closed)")
    return {rel(p): p for p in sorted(vendor.rglob("*")) if p.is_file()}


def check_vendor() -> list[str]:
    errors: list[str] = []
    manifest = parse_vendor_manifest()
    actual = vendor_tree_files()
    for path in sorted(set(manifest) - set(actual)):
        errors.append(f"vendor missing file listed in manifest: {path}")
    for path in sorted(set(actual) - set(manifest)):
        errors.append(f"vendor file not in pinned manifest (divergence): {path}")
    for path in sorted(set(manifest) & set(actual)):
        size, crc, sha = manifest[path]
        p = actual[path]
        if p.stat().st_size != size:
            errors.append(f"vendor size mismatch {path}: {p.stat().st_size} != {size}")
            continue
        if crc != "-" and crc32_of(p) != crc:
            errors.append(f"vendor CRC32 mismatch {path}")
        if sha != "-" and sha256_of(p) != sha:
            errors.append(f"vendor SHA-256 mismatch {path}")
    return errors


def write_vendor_manifest() -> int:
    actual = vendor_tree_files()
    lines = [
        "# PandaCo-LZMR vendor manifest v1",
        "# Format: <tree>/<path>\t<size>\t<crc32-hex-or-->\t<sha256-or-->",
        "# Regenerated by scripts/supply_chain_gate.py --write-vendor-manifest",
        "# from an extracted vendor/ tree. Commit in the same change as any",
        "# vendor bump; CI verifies extracted vendor/ against every field.",
    ]
    for path, p in sorted(actual.items()):
        lines.append(f"{path}\t{p.stat().st_size}\t{crc32_of(p)}\t{sha256_of(p)}")
    SUPPLY.mkdir(exist_ok=True)
    VENDOR_MANIFEST.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"wrote {rel(VENDOR_MANIFEST)}: {len(actual)} entries")
    return 0


# --- Check 3: binary provenance ---------------------------------------------

def is_binary(p: Path) -> bool:
    if p.name in TEXT_NAMES or p.suffix.lower() in TEXT_SUFFIXES:
        # Still verify content: a text suffix hiding binary is a classic tell.
        try:
            data = p.read_bytes()[:8192]
        except OSError:
            return True
        return b"\x00" in data
    return True


def repo_files() -> list[Path]:
    out: list[Path] = []
    for p in sorted(ROOT.rglob("*")):
        if not p.is_file():
            continue
        r = rel(p)
        if any(r == d or r.startswith(d + "/") for d in SKIP_DIRS):
            continue
        out.append(p)
    return out


def entropy(data: bytes) -> float:
    if not data:
        return 0.0
    counts = [0] * 256
    for b in data:
        counts[b] += 1
    n = len(data)
    return -sum((c / n) * math.log2(c / n) for c in counts if c)


def check_binary_provenance() -> list[str]:
    errors: list[str] = []
    if not BINARY_PROVENANCE.exists():
        return [f"missing {rel(BINARY_PROVENANCE)} (fail-closed)"]
    listed: dict[str, str] = {}
    for line in BINARY_PROVENANCE.read_text(encoding="utf-8").splitlines():
        if not line or line.startswith("#"):
            continue
        parts = line.split("\t")
        if len(parts) < 4:
            errors.append(f"malformed binary-provenance line: {line!r}")
            continue
        listed[parts[0]] = parts[1]
    for p in repo_files():
        if not is_binary(p):
            continue
        r = rel(p)
        if r not in listed:
            errors.append(f"binary file without provenance entry: {r}")
            continue
        if listed[r] != "-" and sha256_of(p) != listed[r]:
            errors.append(f"binary file changed without provenance update: {r}")
        data = p.read_bytes()[:65536]
        if len(data) > 4096 and entropy(data) > 7.9:
            print(f"NOTE: high-entropy binary for human review: {r} "
                  f"(entropy {entropy(data):.2f})")
    for r in sorted(set(listed) - {rel(p) for p in repo_files()}):
        errors.append(f"provenance entry for missing file: {r}")
    return errors


# --- Check 4: build-script anomaly scan --------------------------------------

ANOMALY_PATTERNS: list[tuple[str, re.Pattern[str]]] = [
    ("decode-from-test-file",
     re.compile(r"(tests?|fixtures?|vectors?)[^\n]*\|\s*(sed|tr|base64|xxd|xz|gzip|7z|openssl)", re.I)),
    ("pipe-fixture-to-build",
     re.compile(r"(sed|tr|base64\s+-d|xxd\s+-r)[^\n]*>\s*[^\n]*\.(c|h|o|obj|a|lib|dll|so|exe)\b", re.I)),
    ("eval-generated",
     re.compile(r"\b(eval|Invoke-Expression|iex)\b", re.I)),
    ("network-fetch",
     re.compile(r"\b(curl|wget|Invoke-WebRequest|Invoke-RestMethod|certutil\s+-urlcache|bitsadmin)\b", re.I)),
    ("read-outside-tree",
     re.compile(r"(\.\./\.\./|/etc/|/usr/local/|C:\\\\Windows|%USERPROFILE%|\$HOME/)", re.I)),
    ("encoded-blob",
     re.compile(r"[A-Za-z0-9+/=]{200,}")),
    ("download-execute",
     re.compile(r"(curl|wget)[^\n]*\|\s*(sh|bash|pwsh|powershell)", re.I)),
]
BUILD_FILE_SUFFIXES = {".cmake", ".sh", ".ps1", ".bat", ".cmd", ".mk"}
BUILD_FILE_NAMES = {"CMakeLists.txt", "Makefile", "makefile"}


def check_build_scripts() -> list[str]:
    errors: list[str] = []
    allow: set[tuple[str, str]] = set()
    if ALLOWLIST.exists():
        for line in ALLOWLIST.read_text(encoding="utf-8").splitlines():
            if not line or line.startswith("#"):
                continue
            parts = line.split("\t")
            if len(parts) >= 3 and parts[2].strip():
                allow.add((parts[0], parts[1]))
            else:
                errors.append(f"allowlist entry without reason: {line!r}")
    for p in repo_files():
        if p.name not in BUILD_FILE_NAMES and p.suffix.lower() not in BUILD_FILE_SUFFIXES:
            continue
        r = rel(p)
        try:
            text = p.read_text(encoding="utf-8", errors="strict")
        except (OSError, UnicodeDecodeError):
            errors.append(f"build file is not readable UTF-8 text: {r}")
            continue
        for name, pattern in ANOMALY_PATTERNS:
            for m in pattern.finditer(text):
                if (r, name) in allow:
                    continue
                line_no = text.count("\n", 0, m.start()) + 1
                errors.append(
                    f"build-script anomaly [{name}] {r}:{line_no}: "
                    f"{m.group(0)[:120]!r} (allowlist with reason if legitimate)")
    return errors


# --- Check 8: performance tripwire -------------------------------------------

def check_perf(bench_output: str) -> list[str]:
    kv = dict(tok.split("=", 1) for tok in bench_output.split() if "=" in tok)
    if kv.get("rt") != "1":
        return ["perf: bzmr_bench round-trip rt != 1"]
    if not PERF_BASELINE.exists():
        print("NOTE: no perf baseline; reporting only. "
              f"enc_mbps={kv.get('enc_mbps')} dec_mbps={kv.get('dec_mbps')}")
        return []
    baseline = json.loads(PERF_BASELINE.read_text(encoding="utf-8"))
    threshold = float(baseline.get("regression_threshold_pct", 15.0))
    errors: list[str] = []
    for key in ("enc_mbps", "dec_mbps"):
        base = baseline.get(key)
        if base is None:
            print(f"NOTE: perf baseline {key} not set; reporting only "
                  f"({key}={kv.get(key)}). Commit a baseline to arm the gate.")
            continue
        current = float(kv[key])
        drop_pct = (float(base) - current) / float(base) * 100.0
        print(f"perf {key}: current={current} baseline={base} drop={drop_pct:.1f}%")
        if drop_pct > threshold:
            errors.append(
                f"perf tripwire: {key} regressed {drop_pct:.1f}% "
                f"(> {threshold}%) vs baseline; human review required")
    return errors


# --- Checks 6-7: report-only helpers ------------------------------------------

def hash_tree(path: Path) -> int:
    for p in sorted(path.rglob("*")):
        if p.is_file():
            print(f"{sha256_of(p)}  {p.relative_to(path).as_posix()}")
    return 0


def symbol_report(paths: list[Path]) -> int:
    for p in paths:
        print(f"== {p}")
        for cmd in (["readelf", "-d", "--dyn-syms", "-W", str(p)],
                    ["nm", "-D", str(p)]):
            try:
                r = subprocess.run(cmd, capture_output=True, text=True, timeout=60)
            except (OSError, subprocess.TimeoutExpired) as exc:
                print(f"  {cmd[0]} unavailable: {exc}")
                continue
            if r.returncode == 0:
                interesting = [ln for ln in r.stdout.splitlines()
                               if "IFUNC" in ln or "NEEDED" in ln or " T " in ln]
                print("\n".join(interesting) if interesting else "  (no IFUNC/NEEDED/text symbols)")
                break
            print(f"  {cmd[0]} failed: {r.stderr.strip()[:200]}")
    return 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--write-vendor-manifest", action="store_true")
    ap.add_argument("--skip-vendor", action="store_true",
                    help="skip checks 1-2 (only when vendor/ not fetched)")
    ap.add_argument("--perf-output", default="",
                    help="bzmr_bench KEY=VALUE line for check 8")
    ap.add_argument("--hash-tree", type=Path, default=None)
    ap.add_argument("--symbol-report", nargs="*", type=Path, default=None)
    args = ap.parse_args(argv)

    if args.write_vendor_manifest:
        return write_vendor_manifest()
    if args.hash_tree is not None:
        return hash_tree(args.hash_tree)
    if args.symbol_report is not None:
        return symbol_report(args.symbol_report)

    errors: list[str] = []
    if not args.skip_vendor:
        errors += check_vendor()
    errors += check_binary_provenance()
    errors += check_build_scripts()
    if args.perf_output:
        errors += check_perf(args.perf_output)

    if errors:
        for e in errors:
            print(f"FAIL: {e}", file=sys.stderr)
        print(f"supply-chain gate: {len(errors)} failure(s)", file=sys.stderr)
        return 1
    print("supply-chain gate: PASS "
          "(vendor manifest, binary provenance, build-script scan"
          + (", perf tripwire" if args.perf_output else "") + ")")
    return 0


if __name__ == "__main__":
    sys.exit(main())
