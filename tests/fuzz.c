/* fuzz.c - deterministic seeded mutation fuzzer for both decode paths.
 *
 *   bzmr_fuzz [seed] [iters_per_seed]
 *
 * Seeds:
 *   - six BZMR streams we encode ourselves (flag/dict/preset variations),
 *   - the XZ fixtures in tests/vectors (BZMR_VECTORS_DIR), if present.
 *
 * Each iteration mutates one seed (byte flips, window corruption, truncation,
 * growth, splice, targeted header-field edits with optional CRC repair) and
 * decodes it through pandaco_decode. Invariants checked every iteration:
 *   - no crash, status is one of the nine documented codes;
 *   - OK  => bytes_in <= src_len, bytes_out <= max_output, format is BZMR/XZ;
 *   - memlimit pass => stats.mem_peak <= the effective memlimit;
 *   - the iteration bound is the hang guard (decodes are one-shot).
 *
 * Passes: the default-options pass runs every iteration; the strict-flag,
 * tight-memlimit and small-cap passes run on every 8th/32nd iteration to keep
 * the full sweep inside a minute or two.
 *
 * LLVMFuzzerTestOneInput() is a libFuzzer-shaped single-input entry for a
 * future harness (same invariants, one decode, no mutation of our own).
 *
 * Copyright (c) 2026 Benjamin Nicholas Miller (PandaCo). MIT licence.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>

#include "pandaco/pandaco.h"

#ifndef BZMR_VECTORS_DIR
#define BZMR_VECTORS_DIR "tests/vectors"
#endif

#define OUT_BUF_CAP ((size_t)64 << 20) /* 64 MiB scratch, allocated once */

/* ---------- rng: xorshift64* seeded by splitmix64 ---------- */

static uint64_t s_rng = 0x5EED20261231ULL;

static uint64_t rng64(void)
{
    s_rng ^= s_rng >> 12;
    s_rng ^= s_rng << 25;
    s_rng ^= s_rng >> 27;
    return s_rng * 0x2545F4914F6CDD1DULL;
}
static uint64_t splitmix(uint64_t x)
{
    x += 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31);
}
static void rng_seed(uint64_t s) { s_rng = splitmix(s) | 1; }
static size_t rng_below(size_t n) { return n ? (size_t)(rng64() >> 11) % n : 0; }

/* ---------- crc helpers (BZMR hdr crc8, XZ header crc32) ---------- */

static uint8_t crc8(const uint8_t *p, size_t n)
{
    uint8_t c = 0; size_t i; int b;
    for (i = 0; i < n; i++) {
        c ^= p[i];
        for (b = 0; b < 8; b++)
            c = (uint8_t)((c & 0x80) ? ((c << 1) ^ 0x07) : (c << 1));
    }
    return c;
}
static uint32_t crc32_z(const uint8_t *p, size_t n)
{
    uint32_t c = 0xFFFFFFFFu; size_t i; int b;
    for (i = 0; i < n; i++) {
        c ^= p[i];
        for (b = 0; b < 8; b++)
            c = (c & 1) ? ((c >> 1) ^ 0xEDB88320u) : (c >> 1);
    }
    return c ^ 0xFFFFFFFFu;
}
static void put_u32be(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);  p[3] = (uint8_t)v;
}

/* ---------- seed corpus ---------- */

typedef struct {
    uint8_t *data;
    size_t   len;
    char     name[32];
} seed_t;

#define MAX_SEEDS 16
static seed_t g_seeds[MAX_SEEDS];
static int g_nseeds = 0;

static void seed_add(const char *name, uint8_t *data, size_t len)
{
    if (g_nseeds >= MAX_SEEDS) { free(data); return; }
    snprintf(g_seeds[g_nseeds].name, sizeof(g_seeds[g_nseeds].name), "%s", name);
    g_seeds[g_nseeds].data = data;
    g_seeds[g_nseeds].len = len;
    g_nseeds++;
}

static uint8_t *read_file(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    uint8_t *buf; size_t n;
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    n = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    buf = (uint8_t *)malloc(n ? n : 1);
    if (!buf || (n && fread(buf, 1, n, f) != n)) { free(buf); fclose(f); return NULL; }
    fclose(f);
    *len = n;
    return buf;
}

/* int16-LE sine, 4 cycles per 512 samples; v varies amplitude and phase so
 * the six BZMR seeds do not share a body */
static uint8_t *sine_pcm(size_t n, unsigned v)
{
    uint8_t *b = (uint8_t *)malloc(n ? n : 1);
    size_t i; size_t ns = n / 2;
    double amp = 18000.0 + 9000.0 * (double)v;
    double ph = 0.61 * (double)v;
    if (!b) return b;
    for (i = 0; i < ns; i++) {
        int16_t sm = (int16_t)(amp * sin(2.0 * 3.14159265358979 * 4.0 *
                                         (double)(i % 512) / 512.0 + ph));
        b[2 * i]     = (uint8_t)((uint16_t)sm & 0xFF);
        b[2 * i + 1] = (uint8_t)((uint16_t)sm >> 8);
    }
    if (n & 1) b[n - 1] = 0x5A;
    return b;
}

static void build_bzmr_seeds(void)
{
    /* variations: plain, crc64, delta 4 + crc64, delta 256, small dict, empty */
    static const struct {
        const char *name; size_t n; uint32_t preset; uint64_t dict;
        uint32_t delta; uint32_t crc64;
    } vars[] = {
        { "bz_plain",  200000, 6, UINT64_MAX, 0,   0 },
        { "bz_crc",    200000, 6, UINT64_MAX, 0,   1 },
        { "bz_delta",  200000, 6, UINT64_MAX, 4,   1 },
        { "bz_d256",   200000, 6, UINT64_MAX, 256, 0 },
        { "bz_sdict",  100000, 6, 65536,      0,   1 },
        { "bz_empty",       0, 6, UINT64_MAX, 0,   1 },
    };
    size_t vi;
    for (vi = 0; vi < sizeof(vars) / sizeof(vars[0]); vi++) {
        uint8_t *raw = sine_pcm(vars[vi].n, (unsigned)vi + 1);
        uint8_t *bz; size_t cap;
        pandaco_encode_options eo;
        pandaco_status st;
        if (!raw) continue;
        memset(&eo, 0, sizeof(eo));
        eo.struct_size = (uint32_t)sizeof(eo);
        eo.lc = PANDACO_DEFAULT; eo.lp = PANDACO_DEFAULT;
        eo.pb = PANDACO_DEFAULT; eo.fb = PANDACO_DEFAULT;
        eo.preset = vars[vi].preset;
        eo.dict_size = vars[vi].dict;
        eo.delta_dist = vars[vi].delta;
        eo.crc64 = vars[vi].crc64;
        cap = pandaco_encode_bound(vars[vi].n, &eo);
        bz = (uint8_t *)malloc(cap ? cap : 1);
        if (!bz) { free(raw); continue; }
        st = pandaco_encode(raw, vars[vi].n, bz, &cap, &eo, NULL);
        free(raw);
        if (st != PANDACO_OK) {
            fprintf(stderr, "fuzz: seed %s encode st=%d\n",
                    vars[vi].name, (int)st);
            free(bz);
            continue;
        }
        seed_add(vars[vi].name, bz, cap);
    }
}

static void build_xz_seeds(void)
{
    static const char *names[] = {
        "v_plain.xz", "v_delta.xz", "v_bcj.xz", "v_hugedict.xz",
        "v_empty.xz", "v_big.xz"
    };
    size_t i;
    char path[512];
    for (i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        size_t len = 0;
        uint8_t *buf;
        snprintf(path, sizeof(path), BZMR_VECTORS_DIR "/%s", names[i]);
        buf = read_file(path, &len);
        if (!buf) {
            fprintf(stderr, "fuzz: note: no vector %s (skipped)\n", names[i]);
            continue;
        }
        seed_add(names[i], buf, len);
    }
}

/* ---------- mutation ---------- */

static int g_last_op = -1;

static size_t mutate(uint8_t *buf, size_t len, const uint8_t *other, size_t olen)
{
    int op = (int)rng_below(9);
    size_t i, n;
    (void)olen;
    g_last_op = op;
    switch (op) {
    case 0: { /* 1..3 single-bit flips */
        int k = 1 + (int)rng_below(3);
        while (k-- && len) buf[rng_below(len)] ^= (uint8_t)(1u << rng_below(8));
        break;
    }
    case 1: { /* corrupt a 4..32 byte window with rng bytes */
        size_t w = 4 + rng_below(29);
        size_t off = len ? rng_below(len) : 0;
        for (i = 0; i < w && off + i < len; i++)
            buf[off + i] = (uint8_t)rng64();
        break;
    }
    case 2: /* truncate */
        if (len) len = rng_below(len + 1);
        break;
    case 3: { /* append 1..24 random bytes (work buffer has +64 slack) */
        size_t add = 1 + rng_below(24);
        for (i = 0; i < add; i++) buf[len + i] = (uint8_t)rng64();
        len += add;
        break;
    }
    case 4: { /* insert 1..8 rng bytes at a random spot */
        size_t at = len ? rng_below(len) : 0;
        size_t add = 1 + rng_below(8);
        size_t j;
        for (j = len; j > at; j--) buf[j - 1 + add] = buf[j - 1];
        for (j = 0; j < add; j++) buf[at + j] = (uint8_t)rng64();
        len += add;
        break;
    }
    case 5: { /* splice: head of this seed + tail of the other seed */
        size_t cut = (len && olen) ? rng_below(len) : 0;
        size_t oc = olen ? rng_below(olen) : 0;
        size_t j;
        for (j = 0; j + oc < olen && cut + j < len; j++)
            buf[cut + j] = other[oc + j];
        break;
    }
    case 6: { /* BZMR header-field edit (+50% crc repair) */
        uint64_t v;
        if (len < 35 || memcmp(buf, "BZMR", 4) != 0) break;
        switch (rng_below(6)) {
        case 0: buf[6]  ^= (uint8_t)(1u << rng_below(8)); /* hdr_len */
                buf[7]  ^= (uint8_t)(1u << rng_below(8)); break;
        case 1: v = ((uint64_t)1) << rng_below(31);       /* dict_size */
                buf[24] = (uint8_t)(v >> 24); buf[25] = (uint8_t)(v >> 16);
                buf[26] = (uint8_t)(v >> 8);  buf[27] = (uint8_t)v; break;
        case 2: buf[31] ^= (uint8_t)(1u << rng_below(8)); /* fb hi */
                buf[32] ^= (uint8_t)(1u << rng_below(8)); break;
        case 3: buf[5] ^= (uint8_t)(1u << rng_below(8));  /* flags */
                break;
        case 4: v = ((uint64_t)1) << rng_below(40);       /* unpack_size */
                { int k; for (k = 0; k < 8; k++)
                      buf[8 + k] = (uint8_t)(v >> (56 - 8 * k)); }
                break;
        default: buf[33] ^= (uint8_t)(1u << rng_below(8)); /* delta_dist */
                 break;
        }
        if (rng64() & 1) buf[34] = crc8(buf, 34);
        break;
    }
    default: { /* XZ stream-header edit (+50% crc repair) */
        if (len < 16 || buf[0] != 0xFD) break;
        switch (rng_below(3)) {
        case 0: buf[10] ^= (uint8_t)(1u << rng_below(8)); /* stream flags */
                break;
        case 1: buf[11] ^= (uint8_t)(1u << rng_below(8));
                break;
        default: buf[rng_below(6)] ^= (uint8_t)(1u << rng_below(8)); /* magic */
                break;
        }
        if (rng64() & 1) {
            uint32_t c;
            c = crc32_z(buf, 6);      put_u32be(buf + 6, c);
            c = crc32_z(buf + 10, 2); put_u32be(buf + 12, c);
        }
        break;
    }
    }
    return len;
}

/* ---------- invariant checking ---------- */

static int g_fails = 0;
static long g_iters = 0;
static long g_hist[9]; /* OK, FORMAT, CHECK, MEMLIMIT, OUTPUTCAP, CANCELLED,
                          STATE, INTERNAL, ARG */

static int hist_index(pandaco_status st)
{
    switch ((int)st) {
    case 0:  return 0; /* PANDACO_OK */
    case -1: return 8; /* ARG */
    case -2: return 1; /* FORMAT */
    case -3: return 3; /* MEMLIMIT */
    case -4: return 4; /* OUTPUTCAP */
    case -5: return 2; /* CHECK */
    case -6: return 5; /* CANCELLED */
    case -7: return 6; /* STATE (reserved) */
    case -8: return 7; /* INTERNAL */
    default: return -1;
    }
}

static void check(size_t src_len, size_t cap, uint64_t memlimit,
                  pandaco_status st, pandaco_stats *stats)
{
    int hi = hist_index(st);
    g_iters++;
    if (hi < 0) {
        printf("fuzz: FAIL unknown status %d (src_len=%zu)\n", (int)st, src_len);
        g_fails++;
        return;
    }
    g_hist[hi]++;
    if (st == PANDACO_OK) {
        if (stats->bytes_in > src_len ||
            stats->bytes_out > cap ||
            (stats->format != PANDACO_FORMAT_BZMR &&
             stats->format != PANDACO_FORMAT_XZ)) {
            printf("fuzz: FAIL OK invariants (src_len=%zu cap=%zu in=%llu "
                   "out=%llu fmt=%d)\n",
                   src_len, cap,
                   (unsigned long long)stats->bytes_in,
                   (unsigned long long)stats->bytes_out, (int)stats->format);
            g_fails++;
        }
    }
    if (stats->mem_peak > memlimit) {
        printf("fuzz: FAIL memlimit overshoot (op=%d st=%d limit=%llu "
               "peak=%llu src_len=%zu)\n",
               g_last_op, (int)st,
               (unsigned long long)memlimit,
               (unsigned long long)stats->mem_peak, src_len);
        g_fails++;
    }
}

static uint8_t *g_out = NULL;

static void run_one(const uint8_t *src, size_t src_len, size_t cap_hint)
{
    pandaco_decode_options dop;
    pandaco_stats st;
    size_t cap;
    pandaco_status r;

    if (!g_out) {
        g_out = (uint8_t *)malloc(OUT_BUF_CAP);
        if (!g_out) { printf("fuzz: OOM scratch\n"); g_fails++; return; }
    }

    /* pass 1: defaults, every iteration */
    memset(&dop, 0, sizeof(dop));
    dop.struct_size = (uint32_t)sizeof(dop);
    dop.max_output = cap_hint;
    cap = cap_hint;
    r = pandaco_decode(src, src_len, g_out, &cap, &dop, &st);
    check(src_len, cap_hint, PANDACO_DEF_MEMLIMIT, r, &st);

    /* strict-flag passes, every 8th iteration */
    if ((g_iters & 7) == 0) {
        static const uint32_t flags[] = {
            PANDACO_DECODE_STRICT_SINGLE, PANDACO_DECODE_STRICT_GARBAGE
        };
        size_t k;
        for (k = 0; k < 2; k++) {
            memset(&dop, 0, sizeof(dop));
            dop.struct_size = (uint32_t)sizeof(dop);
            dop.flags = flags[k];
            dop.max_output = cap_hint;
            cap = cap_hint;
            r = pandaco_decode(src, src_len, g_out, &cap, &dop, &st);
            check(src_len, cap_hint, PANDACO_DEF_MEMLIMIT, r, &st);
        }
    }
    /* tight memlimit, every 8th (offset from the strict passes) */
    if ((g_iters & 7) == 3) {
        memset(&dop, 0, sizeof(dop));
        dop.struct_size = (uint32_t)sizeof(dop);
        dop.memlimit = 1u << 20; /* 1 MiB */
        dop.max_output = cap_hint;
        cap = cap_hint;
        r = pandaco_decode(src, src_len, g_out, &cap, &dop, &st);
        check(src_len, cap_hint, 1u << 20, r, &st);
    }
    /* small output cap, every 32nd */
    if ((g_iters & 31) == 5) {
        memset(&dop, 0, sizeof(dop));
        dop.struct_size = (uint32_t)sizeof(dop);
        dop.max_output = 4096;
        cap = 4096;
        r = pandaco_decode(src, src_len, g_out, &cap, &dop, &st);
        check(src_len, 4096, PANDACO_DEF_MEMLIMIT, r, &st);
    }
}

/* cap hint: BZMR carries unpack_size; XZ fixtures are all <= 4 MiB, but a
 * mutated header can claim anything - 64 MiB scratch bounds the rest. */
static size_t cap_hint_for(const uint8_t *src, size_t src_len)
{
    if (src_len >= 35 && memcmp(src, "BZMR", 4) == 0) {
        uint64_t unpacked = 0; int k;
        for (k = 0; k < 8; k++)
            unpacked = (unpacked << 8) | src[8 + k];
        if (unpacked > 0 && unpacked <= (uint64_t)1 << 30)
            return (size_t)unpacked + 4096;
        return (size_t)8 << 20;
    }
    return (size_t)32 << 20;
}

/* ---------- libFuzzer-shaped entry ---------- */

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    int before = g_fails;
    run_one(data, size, cap_hint_for(data, size));
    return g_fails == before ? 0 : 1;
}

/* ---------- main ---------- */

int main(int argc, char **argv)
{
    uint64_t seed = 0x5EED20261231ULL;
    long iters = 2000;
    uint8_t *work, *other;
    size_t max_seed = 0;
    long si, it;
    int i;

    if (argc > 1) seed = (uint64_t)strtoull(argv[1], NULL, 0);
    if (argc > 2) iters = strtol(argv[2], NULL, 0);
    rng_seed(seed);

    build_bzmr_seeds();
    build_xz_seeds();
    if (!g_nseeds) {
        fprintf(stderr, "fuzz: no seeds\n");
        return 1;
    }
    for (i = 0; i < g_nseeds; i++)
        if (g_seeds[i].len > max_seed) max_seed = g_seeds[i].len;

    work = (uint8_t *)malloc(max_seed + 64);
    other = (uint8_t *)malloc(max_seed + 64);
    if (!work || !other) { fprintf(stderr, "fuzz: OOM\n"); return 1; }

    printf("fuzz: seed=0x%llX iters/seed=%ld seeds=%d\n",
           (unsigned long long)seed, iters, g_nseeds);
    for (si = 0; si < g_nseeds; si++) {
        memcpy(other, g_seeds[si].data, g_seeds[si].len);
        for (it = 0; it < iters; it++) {
            size_t len = g_seeds[si].len;
            memcpy(work, g_seeds[si].data, len);
            len = mutate(work, len, other, g_seeds[si].len);
            run_one(work, len, cap_hint_for(work, len));
        }
        printf("  [%2d/%2d] %-14s %8zu B done\n",
               (int)si + 1, g_nseeds, g_seeds[si].name, g_seeds[si].len);
        if (g_fails)
            printf("  ... %d fail(s) so far\n", g_fails);
    }

    printf("fuzz: %ld decodes, %ld fail(s)\n", g_iters, (long)g_fails);
    printf("  OK=%ld FORMAT=%ld CHECK=%ld MEMLIMIT=%ld OUTPUTCAP=%ld "
           "CANCELLED=%ld STATE=%ld INTERNAL=%ld ARG=%ld\n",
           g_hist[0], g_hist[1], g_hist[2], g_hist[3], g_hist[4],
           g_hist[5], g_hist[6], g_hist[7], g_hist[8]);

    for (i = 0; i < g_nseeds; i++) free(g_seeds[i].data);
    free(work); free(other); free(g_out);
    return g_fails ? 1 : 0;
}