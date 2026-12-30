# Benchmark corpora (not shipped)

Corpus files are generated locally and git-ignored — they are archives of
system binaries/source from the benchmark machine and must not be committed.

Current set (generated 30 Dec 2026 on the PandaBot VM):
- binary.tar — 17,725,440 bytes: executables from /usr/bin and /usr/libexec
- code.tar — 12,513,280 bytes: C headers from /usr/include + Python stdlib .py

Regenerate equivalents on the bench machine with any distinct, realistic
files of similar size; record sizes and SHA-256 in the bench report.
A standard corpus (Silesia) is still wanted — the 30 Dec 2026 download
failed mid-transfer.
