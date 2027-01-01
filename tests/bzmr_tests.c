/* bzmr_tests.c - libbamboozmr conformance + usability suite.
 *
 * Covers docs/FULL-USABILITY-CHECKLIST.md sections 1-6, 8:
 *   - public API surface (version, detect, bound, status strings)
 *   - CRC-8 vectors and the [0,34) header-CRC rule
 *   - BZMR round-trips (sizes, delta, lc/lp/pb/fb, dicts, presets, auto-dict)
 *   - every documented BZMR rule R1-R14 with crafted streams
 *   - encode-side caps: OUTPUTCAP, MEMLIMIT, CANCELLED, ARG_ERROR
 *   - XZ legacy path against liblzma-written fixtures (tests/vectors/)
 *   - XZ concat/garbage policies, huge-dict memlimit, output caps, cancel
 *   - decode honours *dst_cap: BZMR refuses before decoding when
 *     unpack_size > *dst_cap (canary-verified), exact cap still succeeds
 *
 * Fixtures are produced by tests/gen_vectors.py (python lzma == liblzma,
 * the same code 7ZLAF v5/v6 used). Deterministic: identical runs.
 *
 * Build: linked against the bamboozmr static library (CMake target
 * bzmr_tests). Run: bzmr_tests [vectors_dir].
 */
#include <pandaco/pandaco.h>
#include "bzmr_internal.h"   /* bzmr_crc8, BE helpers (internal contract) */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* t22 mid-encode cancel flip needs one background thread */
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <pthread.h>
#include <time.h>
#endif

#ifndef BZMR_VECTORS_DIR
#define BZMR_VECTORS_DIR "tests/vectors"
#endif

/* ---------- harness ---------- */

static int g_pass, g_fail, g_case;
static char g_vecdir[1024];

static void ok(const char *fmt, ...)
{
    va_list ap;
    g_pass++;
    printf("  ok   ");
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    putchar('\n');
}

static void bad(const char *file, int line, const char *fmt, ...)
{
    va_list ap;
    g_fail++;
    printf("  FAIL ");
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("   [%s:%d]\n", file, line);
}

#define CHECK(cond, ...) \
    do { if (cond) ok(__VA_ARGS__); else bad(__FILE__, __LINE__, __VA_ARGS__); } while (0)

#define CASE(name) do { g_case++; printf("== %02d  %s\n", g_case, name); } while (0)

#define ST_EQ(st, want) \
    CHECK((st) == (want), "status %s == %s", \
          pandaco_status_string(st), pandaco_status_string(want))

static void *xmalloc(size_t n)
{
    void *p = malloc(n ? n : 1);
    if (!p) { printf("FATAL: out of memory (%lu)\n", (unsigned long)n); exit(2); }
    return p;
}

static uint8_t *slurp(const char *name, size_t *len)
{
    char path[1200];
    FILE *f;
    uint8_t *buf;
    size_t n;
    snprintf(path, sizeof(path), "%s/%s", g_vecdir, name);
    f = fopen(path, "rb");
    if (!f) { printf("FATAL: cannot open %s\n", path); exit(2); }
    fseek(f, 0, SEEK_END);
    n = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    buf = (uint8_t *)xmalloc(n + 1);
    if (n && fread(buf, 1, n, f) != n) { printf("FATAL: read %s\n", path); exit(2); }
    fclose(f);
    *len = n;
    return buf;
}

/* ---------- encode/decode helpers ---------- */

static void enc_opt(pandaco_encode_options *o)
{
    memset(o, 0, sizeof(*o));
    o->struct_size = (uint32_t)sizeof(*o);
    o->preset = 6;
    /* sentinel = take preset defaults (0 would mean fb=0 -> ARG) */
    o->lc = PANDACO_DEFAULT;
    o->lp = PANDACO_DEFAULT;
    o->pb = PANDACO_DEFAULT;
    o->fb = PANDACO_DEFAULT;
}

static void dec_opt(pandaco_decode_options *o)
{
    memset(o, 0, sizeof(*o));
    o->struct_size = (uint32_t)sizeof(*o);
}

/* Encode into a bound-sized buffer. Returns status; *out is malloc'd. */
static pandaco_status do_encode(const uint8_t *src, size_t src_len,
    pandaco_encode_options *opt, uint8_t **out, size_t *out_len,
    pandaco_stats *stats)
{
    size_t cap = pandaco_encode_bound(src_len, opt);
    uint8_t *dst;
    pandaco_status st;
    CHECK(cap > 0 && cap >= src_len, "encode_bound(%lu) = %lu sane",
          (unsigned long)src_len, (unsigned long)cap);
    dst = (uint8_t *)xmalloc(cap);
    *out_len = cap;
    st = pandaco_encode(src, src_len, dst, out_len, opt, stats);
    *out = dst;
    return st;
}

/* Decode into a fresh buffer of the given capacity. */
static pandaco_status do_decode(const uint8_t *src, size_t src_len,
    size_t dst_cap, pandaco_decode_options *opt, uint8_t **out,
    size_t *out_len, pandaco_stats *stats)
{
    uint8_t *dst = (uint8_t *)xmalloc(dst_cap);
    size_t cap = dst_cap;
    pandaco_status st = pandaco_decode(src, src_len, dst, &cap, opt, stats);
    *out = dst;
    *out_len = cap;
    return st;
}

/* Recreate hdr_crc after editing header fields 0..33. */
static void fix_crc(uint8_t *s)
{
    s[34] = bzmr_crc8(s, 34);
}

static uint8_t *sine_pcm(size_t bytes, double hz)
{
    uint8_t *b = (uint8_t *)xmalloc(bytes ? bytes : 1);
    size_t i;
    for (i = 0; i < bytes; i++)
        b[i] = (uint8_t)(128 + 127 * ((i / 7) % 2 ? 1 : -1) *
                         (double)(i % 251) / 250.0 *
                         (hz > 0 ? 1.0 : 0.5));
    return b;
}

/* ================= tests ================= */

static void t01_version(void)
{
    CASE("version + status strings");
    CHECK(pandaco_version_number() == 0 * 10000 + 1 * 100 + 0,
          "version_number = %u", pandaco_version_number());
    CHECK(strcmp(pandaco_version_string(), "0.1.0") == 0,
          "version_string = \"%s\"", pandaco_version_string());
    CHECK(strstr(pandaco_build_string(), "0.1.0") != NULL,
          "build_string = \"%s\"", pandaco_build_string());
    {
        pandaco_status all[] = { PANDACO_OK, PANDACO_ERROR_ARG,
            PANDACO_ERROR_FORMAT, PANDACO_ERROR_MEMLIMIT,
            PANDACO_ERROR_OUTPUTCAP, PANDACO_ERROR_CHECK,
            PANDACO_ERROR_CANCELLED, PANDACO_ERROR_STATE,
            PANDACO_ERROR_INTERNAL };
        int i, nonempty = 1, distinct = 1;
        for (i = 0; i < 9; i++) {
            const char *s = pandaco_status_string(all[i]);
            int j;
            if (!s || !*s) nonempty = 0;
            for (j = 0; j < i; j++)
                if (strcmp(s, pandaco_status_string(all[j])) == 0)
                    distinct = 0;
        }
        CHECK(nonempty, "all status strings non-empty");
        CHECK(distinct, "all status strings distinct");
    }
}

static void t02_detect(void)
{
    uint8_t *raw = sine_pcm(4096, 1);
    uint8_t *bz; size_t bl; pandaco_stats st;
    uint8_t *xz; size_t xl;
    CASE("detect_format");
    ST_EQ(do_encode(raw, 4096, NULL, &bz, &bl, &st), PANDACO_OK);
    CHECK(pandaco_detect_format(bz, bl) == PANDACO_FORMAT_BZMR,
          "BZMR stream detected as BZMR");
    xz = slurp("v_plain.xz", &xl);
    CHECK(pandaco_detect_format(xz, xl) == PANDACO_FORMAT_XZ,
          "liblzma xz detected as XZ");
    CHECK(pandaco_detect_format((const uint8_t *)"hello world", 11)
              == PANDACO_FORMAT_UNKNOWN,
          "text detected as UNKNOWN");
    CHECK(pandaco_detect_format((const uint8_t *)"BZ", 2)
              == PANDACO_FORMAT_UNKNOWN,
          "short input detected as UNKNOWN");
    CHECK(pandaco_detect_format(NULL, 0) == PANDACO_FORMAT_UNKNOWN,
          "NULL input detected as UNKNOWN");
    free(raw); free(bz); free(xz);
}

static void t03_crc8(void)
{
    uint8_t *raw = sine_pcm(200000, 1);
    uint8_t *bz; size_t bl; pandaco_stats st;
    CASE("CRC-8 vectors + header rule");
    CHECK(bzmr_crc8((const uint8_t *)"123456789", 9) == 0xF4,
          "crc8(\"123456789\") = %02X == F4", bzmr_crc8((const uint8_t *)"123456789", 9));
    CHECK(bzmr_crc8(NULL, 0) == 0, "crc8(empty) = 0");
    ST_EQ(do_encode(raw, 200000, NULL, &bz, &bl, &st), PANDACO_OK);
    CHECK(bzmr_crc8(bz, 34) == bz[34],
          "header crc: recomputed %02X == stored %02X",
          bzmr_crc8(bz, 34), bz[34]);
    free(raw); free(bz);
}

static void t04_roundtrip_small(void)
{
    uint8_t *raw = sine_pcm(4096, 1);
    uint8_t *bz, *out; size_t bl, ol;
    pandaco_stats est, dst;
    pandaco_encode_options eo; pandaco_decode_options dopts;
    CASE("roundtrip 4 KiB, auto dict, NULL options");
    enc_opt(&eo);   /* preset 6 */
    eo.dict_size = UINT64_MAX;   /* auto: pow2 >= src, floor 4 KiB */
    ST_EQ(do_encode(raw, 4096, &eo, &bz, &bl, &est), PANDACO_OK);
    CHECK(est.bytes_in == 4096 && est.bytes_out == bl,
          "encode stats in=%lu out=%lu",
          (unsigned long)est.bytes_in, (unsigned long)est.bytes_out);
    CHECK(est.dict_size == 4096, "auto dict = %lu (floor 4 KiB)",
          (unsigned long)est.dict_size);
    CHECK(est.mem_peak > 0, "mem_peak = %lu > 0", (unsigned long)est.mem_peak);
    CHECK(est.format == PANDACO_FORMAT_BZMR, "encode stats format = BZMR");
    CHECK(bl < 4096, "compressed %lu < 4096", (unsigned long)bl);
    dec_opt(&dopts);
    ST_EQ(do_decode(bz, bl, 4096, &dopts, &out, &ol, &dst), PANDACO_OK);
    CHECK(ol == 4096 && memcmp(out, raw, 4096) == 0,
          "decode exact 4096 B, content identical");
    CHECK(dst.format == PANDACO_FORMAT_BZMR && dst.dict_size == 4096,
          "decode stats format=BZMR dict=%lu", (unsigned long)dst.dict_size);
    CHECK(dst.mem_peak > 0, "decode mem_peak = %lu", (unsigned long)dst.mem_peak);
    free(raw); free(bz); free(out);
}

static void t05_roundtrip_crc64(void)
{
    uint8_t *raw = sine_pcm(200000, 1);
    uint8_t *bz, *out; size_t bl, ol;
    pandaco_stats est, dst;
    pandaco_encode_options eo; pandaco_decode_options dopts;
    CASE("roundtrip 200 KB + CRC-64 trailer");
    enc_opt(&eo);
    eo.crc64 = 1;
    eo.dict_size = UINT64_MAX;   /* auto dict for the 2^18 expectation */
    ST_EQ(do_encode(raw, 200000, &eo, &bz, &bl, &est), PANDACO_OK);
    CHECK(bz[5] == 0x02, "flags = %02X (crc64 only)", bz[5]);
    CHECK(est.dict_size == 262144, "auto dict(200000) = %lu (2^18)",
          (unsigned long)est.dict_size);
    CHECK(bzmr_get_u64(bz + 8) == 200000, "unpack_size = %lu",
          (unsigned long)bzmr_get_u64(bz + 8));
    CHECK(bzmr_get_u64(bz + 16) + 35 + 8 == bl,
          "pack_size(%lu) + 35 + 8 == total %lu",
          (unsigned long)bzmr_get_u64(bz + 16), (unsigned long)bl);
    dec_opt(&dopts);
    ST_EQ(do_decode(bz, bl, 200000, &dopts, &out, &ol, &dst), PANDACO_OK);
    CHECK(ol == 200000 && memcmp(out, raw, 200000) == 0,
          "decode exact, CRC-64 trailer verified, content identical");
    free(raw); free(bz); free(out);
}

static void t06_empty(void)
{
    uint8_t *bz, *out; size_t bl, ol;
    pandaco_stats est, dst;
    pandaco_encode_options eo; pandaco_decode_options dopts;
    CASE("empty input");
    enc_opt(&eo);
    eo.crc64 = 1;
    ST_EQ(do_encode(NULL, 0, &eo, &bz, &bl, &est), PANDACO_OK);
    CHECK(bzmr_get_u64(bz + 8) == 0, "unpack_size = 0");
    CHECK(bzmr_get_u64(bz + 16) == 1 && bz[35] == 0x00,
          "body = single 0x00 end-marker chunk");
    CHECK(bl == 35 + 1 + 8, "total = %lu = 35+1+8", (unsigned long)bl);
    dec_opt(&dopts);
    ST_EQ(do_decode(bz, bl, 16, &dopts, &out, &ol, &dst), PANDACO_OK);
    CHECK(ol == 0, "decoded 0 bytes");
    free(bz); free(out);
}

static void t07_determinism(void)
{
    uint8_t *raw = sine_pcm(100000, 1);
    uint8_t *a, *b; size_t al, bl2;
    pandaco_stats sa, sb;
    pandaco_encode_options eo;
    CASE("determinism");
    enc_opt(&eo);
    eo.crc64 = 1; eo.delta_dist = 4;
    ST_EQ(do_encode(raw, 100000, &eo, &a, &al, &sa), PANDACO_OK);
    ST_EQ(do_encode(raw, 100000, &eo, &b, &bl2, &sb), PANDACO_OK);
    CHECK(al == bl2 && memcmp(a, b, al) == 0,
          "two encodes byte-identical (%lu B)", (unsigned long)al);
    CHECK(sa.mem_peak == sb.mem_peak, "peak stable (%lu)",
          (unsigned long)sa.mem_peak);
    free(raw); free(a); free(b);
}

static void t08_delta(void)
{
    uint8_t *raw = sine_pcm(200000, 1);
    uint8_t *bz, *out; size_t bl, ol;
    pandaco_stats est, dst;
    pandaco_encode_options eo; pandaco_decode_options dopts;
    CASE("delta filter roundtrip");
    enc_opt(&eo);
    eo.delta_dist = 4; eo.crc64 = 1;
    ST_EQ(do_encode(raw, 200000, &eo, &bz, &bl, &est), PANDACO_OK);
    CHECK(bz[5] == 0x03, "flags = %02X (delta+crc64)", bz[5]);
    CHECK(bz[33] == 3, "delta field = %u (dist-1)", bz[33]);
    dec_opt(&dopts);
    ST_EQ(do_decode(bz, bl, 200000, &dopts, &out, &ol, &dst), PANDACO_OK);
    CHECK(ol == 200000 && memcmp(out, raw, 200000) == 0,
          "delta roundtrip identical");
    /* dist 256 max */
    {
        pandaco_stats st2;
        uint8_t *bz2; size_t bl2;
        enc_opt(&eo);
        eo.delta_dist = 256;
        ST_EQ(do_encode(raw, 200000, &eo, &bz2, &bl2, &st2), PANDACO_OK);
        CHECK(bz2[33] == 255, "delta field = %u for dist 256", bz2[33]);
        free(bz2);
        /* dist 257 -> ARG */
        enc_opt(&eo);
        eo.delta_dist = 257;
        {
            uint8_t *tmp = (uint8_t *)xmalloc(64); size_t cap = 64;
            CHECK(pandaco_encode(raw, 200000, tmp, &cap, &eo, NULL)
                      == PANDACO_ERROR_ARG,
                  "delta_dist 257 -> ARG");
            free(tmp);
        }
    }
    free(raw); free(bz); free(out);
}

static void t09_lc_lp_pb_fb(void)
{
    uint8_t *raw = sine_pcm(50000, 1);
    pandaco_encode_options eo; pandaco_decode_options dopts;
    uint32_t lcs[] = { 0, 3, 4 };
    uint32_t lps[] = { 0, 0, 0 };
    uint32_t pbs[] = { 2, 2, 4 };
    int i;
    CASE("lc/lp/pb/fb validation + roundtrips");
    for (i = 0; i < 3; i++) {
        uint8_t *bz, *out; size_t bl, ol;
        pandaco_stats st;
        enc_opt(&eo);
        eo.lc = lcs[i]; eo.lp = lps[i]; eo.pb = pbs[i];
        CHECK(do_encode(raw, 50000, &eo, &bz, &bl, &st) == PANDACO_OK,
              "lc=%u lp=%u pb=%u encodes OK", lcs[i], lps[i], pbs[i]);
        CHECK(bz[28] == lcs[i] && bz[29] == lps[i] && bz[30] == pbs[i],
              "header lc/lp/pb = %u/%u/%u", bz[28], bz[29], bz[30]);
        dec_opt(&dopts);
        ST_EQ(do_decode(bz, bl, 50000, &dopts, &out, &ol, &st), PANDACO_OK);
        CHECK(ol == 50000 && memcmp(out, raw, 50000) == 0,
              "lc=%u lp=%u pb=%u roundtrip identical", lcs[i], lps[i], pbs[i]);
        free(bz); free(out);
    }
    /* lc+lp > 4 -> ARG */
    {
        uint8_t *tmp = (uint8_t *)xmalloc(64); size_t cap = 64;
        enc_opt(&eo); eo.lc = 8; eo.lp = 0;
        CHECK(pandaco_encode(raw, 50000, tmp, &cap, &eo, NULL) == PANDACO_ERROR_ARG,
              "lc=8 -> ARG");
        cap = 64; enc_opt(&eo); eo.lc = 4; eo.lp = 1;
        CHECK(pandaco_encode(raw, 50000, tmp, &cap, &eo, NULL) == PANDACO_ERROR_ARG,
              "lc=4 lp=1 (sum 5) -> ARG");
        cap = 64; enc_opt(&eo); eo.pb = 5;
        CHECK(pandaco_encode(raw, 50000, tmp, &cap, &eo, NULL) == PANDACO_ERROR_ARG,
              "pb=5 -> ARG");
        /* fb bounds */
        cap = 64; enc_opt(&eo); eo.fb = 4;
        CHECK(pandaco_encode(raw, 50000, tmp, &cap, &eo, NULL) == PANDACO_ERROR_ARG,
              "fb=4 -> ARG");
        cap = 64; enc_opt(&eo); eo.fb = 274;
        CHECK(pandaco_encode(raw, 50000, tmp, &cap, &eo, NULL) == PANDACO_ERROR_ARG,
              "fb=274 -> ARG");
        /* fb extremes roundtrip */
        {
            uint8_t *bz; size_t c2;
            pandaco_stats st;
            enc_opt(&eo); eo.fb = 5;
            c2 = pandaco_encode_bound(50000, NULL);
            bz = (uint8_t *)xmalloc(c2);
            CHECK(pandaco_encode(raw, 50000, bz, &c2, &eo, &st) == PANDACO_OK
                      && st.dict_size > 0, "fb=5 encodes");
            free(bz);
            enc_opt(&eo); eo.fb = 273;
            c2 = pandaco_encode_bound(50000, NULL);
            bz = (uint8_t *)xmalloc(c2);
            CHECK(pandaco_encode(raw, 50000, bz, &c2, &eo, &st) == PANDACO_OK,
                  "fb=273 encodes");
            CHECK(bzmr_get_u16(bz + 31) == 268, "fb field = %u (273-5)",
                  (unsigned)bzmr_get_u16(bz + 31));
            free(bz);
        }
        free(tmp);
    }
    free(raw);
}

static void t10_dicts_presets(void)
{
    uint8_t *raw = sine_pcm(200000, 1);
    pandaco_encode_options eo;
    CASE("explicit dicts, memlimit interaction, presets");
    {
        uint8_t *tmp = (uint8_t *)xmalloc(pandaco_encode_bound(200000, NULL));
        size_t cap;
        pandaco_stats st;
        /* dict 1 MiB explicit: OK */
        enc_opt(&eo); eo.dict_size = 1 << 20;
        cap = pandaco_encode_bound(200000, NULL);
        CHECK(pandaco_encode(raw, 200000, tmp, &cap, &eo, &st) == PANDACO_OK
                  && st.dict_size == (1u << 20),
              "dict 1 MiB explicit OK (reported %lu)", (unsigned long)st.dict_size);
        /* non-pow2 / too small / too big -> ARG */
        enc_opt(&eo); eo.dict_size = 3000;
        cap = 64;
        CHECK(pandaco_encode(raw, 200000, tmp, &cap, &eo, NULL) == PANDACO_ERROR_ARG,
              "dict 3000 (non-pow2) -> ARG");
        cap = 64; enc_opt(&eo); eo.dict_size = 2048;
        CHECK(pandaco_encode(raw, 200000, tmp, &cap, &eo, NULL) == PANDACO_ERROR_ARG,
              "dict 2048 (< 4 KiB) -> ARG");
        cap = 64; enc_opt(&eo); eo.dict_size = (uint64_t)1 << 31;
        CHECK(pandaco_encode(raw, 200000, tmp, &cap, &eo, NULL) == PANDACO_ERROR_ARG,
              "dict 2 GiB (> 1 GiB cap) -> ARG");
        /* dict 64 MiB with DEFAULT memlimit (256 MiB): encoder wants ~10x
         * dict -> budget refusal, not INTERNAL */
        enc_opt(&eo); eo.dict_size = 64u << 20;
        cap = pandaco_encode_bound(200000, NULL);
        CHECK(pandaco_encode(raw, 200000, tmp, &cap, &eo, NULL) == PANDACO_ERROR_MEMLIMIT,
              "dict 64 MiB + 256 MiB memlimit -> MEMLIMIT");
        /* preset 10 -> ARG */
        enc_opt(&eo); eo.preset = 10;
        cap = 64;
        CHECK(pandaco_encode(raw, 200000, tmp, &cap, &eo, NULL) == PANDACO_ERROR_ARG,
              "preset 10 -> ARG");
        /* preset 9 with dict overridden to 64 KiB: light, fb 273 */
        enc_opt(&eo); eo.preset = 9; eo.dict_size = 64u << 10;
        cap = pandaco_encode_bound(200000, NULL);
        CHECK(pandaco_encode(raw, 200000, tmp, &cap, &eo, &st) == PANDACO_OK
                  && st.dict_size == 65536,
              "preset 9 + dict 64 KiB override OK");
        /* preset 0: dict 64 KiB fb 8 */
        enc_opt(&eo); eo.preset = 0;
        cap = pandaco_encode_bound(200000, NULL);
        CHECK(pandaco_encode(raw, 200000, tmp, &cap, &eo, &st) == PANDACO_OK
                  && st.dict_size == 65536,
              "preset 0 OK (dict %lu)", (unsigned long)st.dict_size);
        free(tmp);
    }
    free(raw);
}

static void t11_auto_dict(void)
{
    uint8_t *raw = sine_pcm(3u << 20, 1);   /* 3 MiB */
    pandaco_encode_options eo;
    pandaco_stats st;
    uint8_t *tmp = (uint8_t *)xmalloc(pandaco_encode_bound(3u << 20, NULL));
    size_t cap;
    CASE("auto dict rule (7ZLAF)");
    enc_opt(&eo); eo.dict_size = UINT64_MAX;
    cap = pandaco_encode_bound(3u << 20, NULL);
    CHECK(pandaco_encode(raw, 3u << 20, tmp, &cap, &eo, &st) == PANDACO_OK
              && st.dict_size == (4u << 20),
          "auto dict(3 MiB) = %lu (next pow2)", (unsigned long)st.dict_size);
    free(tmp);
    free(raw);
}

static void t12_struct_size(void)
{
    uint8_t *raw = sine_pcm(50000, 1);
    uint8_t *bz, *out; size_t bl, ol;
    pandaco_stats st;
    pandaco_encode_options eo;
    pandaco_decode_options dop;
    CASE("struct_size forward compat");
    /* full struct, delta 4 */
    enc_opt(&eo); eo.delta_dist = 4;
    ST_EQ(do_encode(raw, 50000, &eo, &bz, &bl, &st), PANDACO_OK);
    CHECK(bz[5] & 1, "delta flag set");
    /* truncated struct: stops before delta_dist -> delta lost, still OK */
    enc_opt(&eo); eo.delta_dist = 4;
    {
        size_t cap = pandaco_encode_bound(50000, NULL);
        uint8_t *bz2 = (uint8_t *)xmalloc(cap);
        size_t c2 = cap;
        pandaco_encode_options tr;
        memcpy(&tr, &eo, offsetof(pandaco_encode_options, delta_dist));
        tr.struct_size = (uint32_t)offsetof(pandaco_encode_options, delta_dist);
        CHECK(pandaco_encode(raw, 50000, bz2, &c2, &tr, NULL) == PANDACO_OK,
              "truncated struct (no delta_dist) encodes OK");
        CHECK(bz2[5] == 0, "delta flag clear in truncated variant");
        free(bz2);
    }
    /* struct_size 0 -> full defaults */
    enc_opt(&eo);
    eo.struct_size = 0;
    {
        size_t cap = pandaco_encode_bound(50000, NULL);
        uint8_t *bz3 = (uint8_t *)xmalloc(cap);
        size_t c3 = cap;
        CHECK(pandaco_encode(raw, 50000, bz3, &c3, &eo, NULL) == PANDACO_OK,
              "struct_size=0 -> defaults, OK");
        free(bz3);
    }
    /* oversized struct_size -> treated as full */
    enc_opt(&eo); eo.struct_size = (uint32_t)sizeof(eo) + 100;
    {
        size_t cap = pandaco_encode_bound(50000, NULL);
        uint8_t *bz4 = (uint8_t *)xmalloc(cap);
        size_t c4 = cap;
        CHECK(pandaco_encode(raw, 50000, bz4, &c4, &eo, NULL) == PANDACO_OK,
              "struct_size > sizeof -> full struct, OK");
        free(bz4);
    }
    /* decode side: truncated decode struct */
    dec_opt(&dop);
    ST_EQ(do_decode(bz, bl, 50000, &dop, &out, &ol, &st), PANDACO_OK);
    CHECK(ol == 50000 && memcmp(out, raw, 50000) == 0, "delta BZMR roundtrip");
    {
        uint8_t *out2 = (uint8_t *)xmalloc(50000);
        size_t c2 = 50000;
        pandaco_decode_options tr;
        memcpy(&tr, &dop, offsetof(pandaco_decode_options, memlimit));
        tr.struct_size = (uint32_t)offsetof(pandaco_decode_options, memlimit);
        CHECK(pandaco_decode(bz, bl, out2, &c2, &tr, NULL) == PANDACO_OK,
              "truncated decode struct OK");
        free(out2);
    }
    free(raw); free(bz); free(out);
}

/* ---------- crafted BZMR error streams (R1-R14) ---------- */

static void t13_bzmr_rules(void)
{
    uint8_t *raw = sine_pcm(100000, 1);
    uint8_t *base; size_t bl; pandaco_stats st;
    pandaco_encode_options eo;
    uint8_t *s; size_t sl;
    pandaco_decode_options dop;
    uint8_t *out; size_t ol;
    CASE("BZMR rules R1-R14 (crafted streams)");

    enc_opt(&eo);
    ST_EQ(do_encode(raw, 100000, &eo, &base, &bl, &st), PANDACO_OK);

    /* R1: shorter than header */
    dec_opt(&dop);
    {
        uint8_t *o2; size_t c2;
        ST_EQ(do_decode(base, 34, 1024, &dop, &o2, &c2, &st), PANDACO_ERROR_FORMAT);
        free(o2);
    }
    /* R2: magic */
    memcpy(base + 0, "BZMX", 4); fix_crc(base);
    dec_opt(&dop);
    ST_EQ(do_decode(base, bl, 200000, &dop, &out, &ol, &st), PANDACO_ERROR_FORMAT);
    free(out);
    memcpy(base + 0, "BZMR", 4); fix_crc(base);
    /* R3: version */
    base[4] = 2; fix_crc(base);
    ST_EQ(do_decode(base, bl, 200000, &dop, &out, &ol, &st), PANDACO_ERROR_FORMAT);
    free(out);
    base[4] = 1; fix_crc(base);
    /* R4: reserved flag bits */
    base[5] |= 0x04; fix_crc(base);
    ST_EQ(do_decode(base, bl, 200000, &dop, &out, &ol, &st), PANDACO_ERROR_FORMAT);
    free(out);
    base[5] &= ~0x04; fix_crc(base);
    /* R5: hdr_len */
    bzmr_put_u16(base + 6, 34); fix_crc(base);
    ST_EQ(do_decode(base, bl, 200000, &dop, &out, &ol, &st), PANDACO_ERROR_FORMAT);
    free(out);
    bzmr_put_u16(base + 6, 35); fix_crc(base);
    /* R6: hdr_crc */
    base[34] ^= 0xFF;
    ST_EQ(do_decode(base, bl, 200000, &dop, &out, &ol, &st), PANDACO_ERROR_FORMAT);
    free(out);
    fix_crc(base);
    /* R7: dict not pow2 / out of range */
    bzmr_put_u32(base + 24, 3000000); fix_crc(base);
    ST_EQ(do_decode(base, bl, 200000, &dop, &out, &ol, &st), PANDACO_ERROR_FORMAT);
    free(out);
    bzmr_put_u32(base + 24, 0); fix_crc(base);
    ST_EQ(do_decode(base, bl, 200000, &dop, &out, &ol, &st), PANDACO_ERROR_FORMAT);
    free(out);
    bzmr_put_u32(base + 24, 262144); fix_crc(base);
    /* R8: lc/lp/pb/fb ranges */
    base[28] = 9; fix_crc(base);
    ST_EQ(do_decode(base, bl, 200000, &dop, &out, &ol, &st), PANDACO_ERROR_FORMAT);
    free(out);
    base[28] = 3; base[29] = 5; fix_crc(base);
    ST_EQ(do_decode(base, bl, 200000, &dop, &out, &ol, &st), PANDACO_ERROR_FORMAT);
    free(out);
    base[29] = 0; base[30] = 5; fix_crc(base);
    ST_EQ(do_decode(base, bl, 200000, &dop, &out, &ol, &st), PANDACO_ERROR_FORMAT);
    free(out);
    base[30] = 2; bzmr_put_u16(base + 31, 269); fix_crc(base);
    ST_EQ(do_decode(base, bl, 200000, &dop, &out, &ol, &st), PANDACO_ERROR_FORMAT);
    free(out);
    bzmr_put_u16(base + 31, 59); fix_crc(base);   /* back to sane (preset 6 fb 64) */
    /* delta flag rule: flag clear but field nonzero */
    base[33] = 5; fix_crc(base);
    ST_EQ(do_decode(base, bl, 200000, &dop, &out, &ol, &st), PANDACO_ERROR_FORMAT);
    free(out);
    base[33] = 0; fix_crc(base);
    /* R9: output cap (unpack known up front) */
    {
        pandaco_decode_options dp2 = dop;
        dp2.max_output = 99999;
        ST_EQ(do_decode(base, bl, 200000, &dp2, &out, &ol, &st), PANDACO_ERROR_OUTPUTCAP);
        free(out);
        dp2.max_output = 100000;
        ST_EQ(do_decode(base, bl, 100000, &dp2, &out, &ol, &st), PANDACO_OK);
        CHECK(ol == 100000 && memcmp(out, raw, 100000) == 0,
              "max_output == unpack exactly: OK");
        free(out);
    }
    /* R10: declared dict vs memlimit (early check, no big allocation) */
    {
        uint8_t *save = (uint8_t *)xmalloc(bl);
        memcpy(save, base, bl);
        bzmr_put_u32(base + 24, 1u << 30); fix_crc(base);
        ST_EQ(do_decode(base, bl, 200000, &dop, &out, &ol, &st), PANDACO_ERROR_MEMLIMIT);
        free(out);
        /* dict 2^28 with memlimit exactly 2^28: R10 passes, the budgeted
         * allocator refuses the window+probs -> MEMLIMIT via limit_hit */
        memcpy(base, save, bl);
        bzmr_put_u32(base + 24, 1u << 28); fix_crc(base);
        {
            pandaco_decode_options dp3 = dop;
            dp3.memlimit = 1u << 28;
            ST_EQ(do_decode(base, bl, 200000, &dp3, &out, &ol, &st), PANDACO_ERROR_MEMLIMIT);
            free(out);
        }
        memcpy(base, save, bl);
        fix_crc(base);
        free(save);
    }
    /* R11: truncated stream */
    ST_EQ(do_decode(base, bl - 1, 200000, &dop, &out, &ol, &st), PANDACO_ERROR_FORMAT);
    free(out);
    {
        uint8_t *half = (uint8_t *)xmalloc(35 + (bl - 35) / 2);
        size_t hl = 35 + (bl - 35) / 2;
        memcpy(half, base, hl);
        ST_EQ(do_decode(half, hl, 200000, &dop, &out, &ol, &st), PANDACO_ERROR_FORMAT);
        free(out); free(half);
    }
    /* trailing garbage after a BZMR stream: length-exact per header -> OK */
    {
        uint8_t *g = (uint8_t *)xmalloc(bl + 16);
        size_t gl;
        memcpy(g, base, bl);
        memset(g + bl, 0xEE, 16);
        ST_EQ(do_decode(g, bl + 16, 200000, &dop, &out, &ol, &st), PANDACO_OK);
        CHECK(ol == 100000 && memcmp(out, raw, 100000) == 0,
              "BZMR + 16 garbage bytes: OK (header is length-exact)");
        free(out); free(g);
    }
    /* R14: CRC trailer corruption (no crc64 on this stream; re-encode one) */
    {
        pandaco_stats st2;
        uint8_t *bz2; size_t bl2;
        enc_opt(&eo); eo.crc64 = 1;
        ST_EQ(do_encode(raw, 100000, &eo, &bz2, &bl2, &st2), PANDACO_OK);
        bz2[bl2 - 1] ^= 0x01;   /* corrupt trailer */
        ST_EQ(do_decode(bz2, bl2, 200000, &dop, &out, &ol, &st), PANDACO_ERROR_CHECK);
        free(out);
        /* corrupt a body byte: range coder dies first -> FORMAT */
        bz2[bl2 - 1] ^= 0x01;   /* restore */
        bz2[35 + 5] ^= 0x40;    /* mid-body (LZMA2 props byte) */
        ST_EQ(do_decode(bz2, bl2, 200000, &dop, &out, &ol, &st), PANDACO_ERROR_FORMAT);
        free(out); free(bz2);
    }
    free(base); free(raw);
}

static void t14_empty_marker_rule(void)
{
    uint8_t *bz, *out; size_t bl, ol;
    pandaco_stats st;
    pandaco_encode_options eo; pandaco_decode_options dop;
    CASE("empty stream end-marker rule");
    enc_opt(&eo);
    ST_EQ(do_encode(NULL, 0, &eo, &bz, &bl, &st), PANDACO_OK);
    CHECK(bl == 36, "empty BZMR = 35 + 1 body byte (%lu)", (unsigned long)bl);
    bz[35] = 0x01;               /* marker replaced by a bogus chunk ctrl */
    fix_crc(bz);
    dec_opt(&dop);
    ST_EQ(do_decode(bz, bl, 16, &dop, &out, &ol, &st), PANDACO_ERROR_FORMAT);
    free(out); free(bz);
}

static void t15_encode_caps(void)
{
    uint8_t *raw = sine_pcm(100000, 1);
    uint8_t *bz; size_t bl;
    pandaco_stats st;
    pandaco_encode_options eo;
    CASE("encode OUTPUTCAP + MEMLIMIT + CANCEL");
    enc_opt(&eo);
    ST_EQ(do_encode(raw, 100000, &eo, &bz, &bl, &st), PANDACO_OK);
    /* tiny dst cap -> OUTPUTCAP (hard floor is 35+8+1=44 with the trailer
     * reservation; cap 40 exercises the floor path with crc64 off) */
    {
        size_t cap = 40;
        uint8_t *dst = (uint8_t *)xmalloc(40);
        CHECK(pandaco_encode(raw, 100000, dst, &cap, &eo, NULL)
                  == PANDACO_ERROR_OUTPUTCAP,
              "dst cap 40 -> OUTPUTCAP");
        free(dst);
    }
    /* exact size -> OK; one byte less -> OUTPUTCAP */
    {
        size_t cap = bl;
        uint8_t *dst = (uint8_t *)xmalloc(bl);
        CHECK(pandaco_encode(raw, 100000, dst, &cap, &eo, NULL) == PANDACO_OK
                  && cap == bl, "dst cap exact (%lu) -> OK", (unsigned long)bl);
        free(dst);
        cap = bl - 1;
        dst = (uint8_t *)xmalloc(bl);
        CHECK(pandaco_encode(raw, 100000, dst, &cap, &eo, NULL)
                  == PANDACO_ERROR_OUTPUTCAP,
              "dst cap exact-1 -> OUTPUTCAP");
        free(dst);
    }
    /* memlimit: 200 KB with auto dict -> encoder needs ~dict*11.5;
     * 1 MiB refuses, 8 MiB allows */
    {
        size_t cap = pandaco_encode_bound(200000, NULL);
        uint8_t *dst = (uint8_t *)xmalloc(cap);
        pandaco_encode_options e2 = eo;
        e2.dict_size = UINT64_MAX;   /* auto dict, not the 8 MiB preset dict */
        e2.memlimit = 1u << 20;
        CHECK(pandaco_encode(raw, 100000, dst, &cap, &e2, NULL)
                  == PANDACO_ERROR_MEMLIMIT,
              "memlimit 1 MiB (dict 256 KiB) -> MEMLIMIT");
        free(dst);
        dst = (uint8_t *)xmalloc(cap); cap = pandaco_encode_bound(100000, NULL);
        e2.memlimit = 8u << 20;
        CHECK(pandaco_encode(raw, 100000, dst, &cap, &e2, NULL) == PANDACO_OK,
              "memlimit 8 MiB -> OK");
        free(dst);
    }
    /* cancel flag set before the call */
    {
        volatile int cancel = 1;
        size_t cap = pandaco_encode_bound(100000, NULL);
        uint8_t *dst = (uint8_t *)xmalloc(cap);
        pandaco_encode_options e2 = eo;
        e2.cancel = &cancel;
        CHECK(pandaco_encode(raw, 100000, dst, &cap, &e2, NULL)
                  == PANDACO_ERROR_CANCELLED,
              "encode cancel=1 -> CANCELLED");
        free(dst);
    }
    /* decode cancel */
    {
        volatile int cancel = 1;
        size_t cap;
        uint8_t *dst;
        pandaco_decode_options dp = { 0 };
        dp.struct_size = (uint32_t)sizeof(dp);
        dp.cancel = &cancel;
        cap = 200000;
        dst = (uint8_t *)xmalloc(cap);
        CHECK(pandaco_decode(bz, bl, dst, &cap, &dp, NULL)
                  == PANDACO_ERROR_CANCELLED,
              "decode BZMR cancel=1 -> CANCELLED");
        free(dst);
    }
    free(bz); free(raw);
}

/* ---------- XZ legacy path ---------- */

static void t16_xz_fixtures(void)
{
    static const char *names[] = { "v_plain", "v_delta", "v_bcj", "v_big" };
    static const char *labels[] = { "LZMA2", "delta+LZMA2", "BCJ+LZMA2",
                                    "3 MiB multi-slice" };
    int i;
    CASE("XZ fixtures (liblzma-written) decode");
    for (i = 0; i < 4; i++) {
        char xn[64], rn[64];
        uint8_t *xz, *raw, *out;
        size_t xl, rl, ol;
        pandaco_stats st;
        pandaco_decode_options dop;
        snprintf(xn, sizeof(xn), "%s.xz", names[i]);
        snprintf(rn, sizeof(rn), "%s.raw", names[i]);
        xz = slurp(xn, &xl);
        raw = slurp(rn, &rl);
        CHECK(pandaco_detect_format(xz, xl) == PANDACO_FORMAT_XZ,
              "%s: detected XZ", names[i]);
        dec_opt(&dop);
        ST_EQ(do_decode(xz, xl, rl + 16, &dop, &out, &ol, &st), PANDACO_OK);
        CHECK(ol == rl && memcmp(out, raw, rl) == 0,
              "%s: roundtrip %lu B identical (%s)", names[i],
              (unsigned long)rl, labels[i]);
        CHECK(st.format == PANDACO_FORMAT_XZ && st.bytes_in == xl,
              "%s: stats format=XZ bytes_in=%lu", names[i],
              (unsigned long)st.bytes_in);
        free(xz); free(raw); free(out);
    }
    /* empty xz */
    {
        uint8_t *out; size_t ol, xl2;
        pandaco_stats st;
        pandaco_decode_options dop;
        uint8_t *xz = slurp("v_empty.xz", &xl2);
        CHECK(xl2 == 32, "v_empty.xz is 32 B (%lu)", (unsigned long)xl2);
        dec_opt(&dop);
        ST_EQ(do_decode(xz, xl2, 16, &dop, &out, &ol, &st), PANDACO_OK);
        CHECK(ol == 0, "v_empty.xz decodes to 0 bytes");
        free(xz); free(out);
    }
}

static void t17_xz_huge_dict(void)
{
    uint8_t *xz, *raw, *out;
    size_t xl, rl, ol;
    pandaco_stats st;
    pandaco_decode_options dop;
    CASE("XZ huge dict (2^30) vs memlimit");
    xz = slurp("v_hugedict.xz", &xl);
    raw = slurp("v_hugedict.raw", &rl);
    /* default memlimit 256 MiB: dict 2^30 -> budget refusal */
    dec_opt(&dop);
    ST_EQ(do_decode(xz, xl, rl + 16, &dop, &out, &ol, &st), PANDACO_ERROR_MEMLIMIT);
    free(out);
    /* memlimit 2 GiB: honoured, decodes */
    dop.memlimit = (uint64_t)2 << 30;
    ST_EQ(do_decode(xz, xl, rl + 16, &dop, &out, &ol, &st), PANDACO_OK);
    CHECK(ol == rl && memcmp(out, raw, rl) == 0,
          "memlimit 2 GiB: dict 2^30 honoured, content identical");
    free(out); free(xz); free(raw);
}

static void t18_xz_concat_garbage(void)
{
    uint8_t *xz, *raw;
    size_t xl, rl;
    CASE("XZ concat / trailing garbage policies");
    xz = slurp("v_plain.xz", &xl);
    raw = slurp("v_plain.raw", &rl);
    {
        uint8_t *cat = (uint8_t *)xmalloc(xl * 2);
        uint8_t *out; size_t ol;
        pandaco_stats st;
        pandaco_decode_options dop;
        memcpy(cat, xz, xl); memcpy(cat + xl, xz, xl);
        /* default: concatenated streams decoded while input remains */
        dec_opt(&dop);
        ST_EQ(do_decode(cat, xl * 2, 2 * rl + 16, &dop, &out, &ol, &st), PANDACO_OK);
        CHECK(ol == 2 * rl && memcmp(out, raw, rl) == 0 &&
                    memcmp(out + rl, raw, rl) == 0,
              "concat: both streams decode");
        CHECK(st.bytes_in == 2 * xl, "concat: bytes_in = %lu (both streams)",
              (unsigned long)st.bytes_in);
        free(out);
        /* STRICT_SINGLE: trailing bytes after the first stream => FORMAT */
        dop.flags = PANDACO_DECODE_STRICT_SINGLE;
        ST_EQ(do_decode(cat, xl * 2, 2 * rl + 16, &dop, &out, &ol, &st), PANDACO_ERROR_FORMAT);
        free(out);
        /* STRICT_GARBAGE: a valid second stream is not garbage => OK */
        dop.flags = PANDACO_DECODE_STRICT_GARBAGE;
        ST_EQ(do_decode(cat, xl * 2, 2 * rl + 16, &dop, &out, &ol, &st), PANDACO_OK);
        free(out);
        free(cat);
    }
    {
        uint8_t *g = (uint8_t *)xmalloc(xl + 16);
        uint8_t *out; size_t ol;
        pandaco_stats st;
        pandaco_decode_options dop;
        memcpy(g, xz, xl);
        memset(g + xl, 0xEE, 16);
        dec_opt(&dop);
        ST_EQ(do_decode(g, xl + 16, rl + 16, &dop, &out, &ol, &st), PANDACO_OK);
        CHECK(st.bytes_in == xl, "garbage tail: bytes_in = %lu (stream only)",
              (unsigned long)st.bytes_in);
        free(out);
        dop.flags = PANDACO_DECODE_STRICT_GARBAGE;
        ST_EQ(do_decode(g, xl + 16, rl + 16, &dop, &out, &ol, &st), PANDACO_ERROR_FORMAT);
        free(out);
        free(g);
    }
    free(xz); free(raw);
}

static void t19_xz_truncate_corrupt(void)
{
    uint8_t *xz, *out;
    size_t xl, ol;
    pandaco_stats st;
    pandaco_decode_options dop;
    CASE("XZ truncated / corrupt");
    xz = slurp("v_plain.xz", &xl);
    /* drop the last byte (stream footer CRC) */
    dec_opt(&dop);
    ST_EQ(do_decode(xz, xl - 1, 200000 + 16, &dop, &out, &ol, &st), PANDACO_ERROR_FORMAT);
    free(out);
    /* flip a footer byte: full decode, check fails */
    out = (uint8_t *)xmalloc(200000 + 16);
    {
        size_t cap = 200000 + 16;
        uint8_t *c = (uint8_t *)xmalloc(xl);
        memcpy(c, xz, xl);
        c[xl - 1] ^= 0x01;
        ST_EQ(do_decode(c, xl, 200000 + 16, &dop, &out, &ol, &st), PANDACO_ERROR_CHECK);
        free(out); free(c);
    }
    free(xz);
}

static void t20_xz_outputcap_cancel(void)
{
    uint8_t *xz, *big;
    size_t xl, bl;
    CASE("XZ output caps + cancel");
    xz = slurp("v_plain.xz", &xl);
    {
        uint8_t *out; size_t ol;
        pandaco_stats st;
        pandaco_decode_options dop;
        /* small stream, half-size dst: cap binds at end-of-input */
        dec_opt(&dop);
        ST_EQ(do_decode(xz, xl, 100000, &dop, &out, &ol, &st), PANDACO_ERROR_OUTPUTCAP);
        free(out);
    }
    {
        /* multi-slice stream (3 MiB), 1 MiB dst: cap binds mid-stream */
        big = slurp("v_big.xz", &bl);
        uint8_t *out; size_t ol;
        pandaco_stats st;
        pandaco_decode_options dop;
        dec_opt(&dop);
        ST_EQ(do_decode(big, bl, 1u << 20, &dop, &out, &ol, &st), PANDACO_ERROR_OUTPUTCAP);
        free(out);
    }
    {
        volatile int cancel = 1;
        uint8_t *out; size_t ol;
        pandaco_stats st;
        pandaco_decode_options dop;
        dec_opt(&dop);
        dop.cancel = &cancel;
        ST_EQ(do_decode(xz, xl, 200000 + 16, &dop, &out, &ol, &st), PANDACO_ERROR_CANCELLED);
        free(out);
    }
    free(xz); free(big);
}

/* ---------- decode dst_cap regression (dstcap-fix job) ---------- */

static void t21_decode_dstcap(void)
{
    uint8_t *raw = sine_pcm(65536, 1);
    uint8_t *bz; size_t bl;
    pandaco_stats est;
    pandaco_encode_options eo;
    pandaco_decode_options dop;
    CASE("decode honours *dst_cap (BZMR pre-check + XZ regression)");

    enc_opt(&eo);
    ST_EQ(do_encode(raw, 65536, &eo, &bz, &bl, &est), PANDACO_OK);
    CHECK(bzmr_get_u64(bz + 8) == 65536, "stream unpack_size = %lu",
          (unsigned long)bzmr_get_u64(bz + 8));

    /* BZMR with dst_cap < unpack_size: OUTPUT_CAP refused BEFORE decoding;
     * canary bytes past the cap must stay intact (the pre-fix defect wrote
     * all 65536 bytes into a 4096-byte buffer and returned OK). */
    {
        const size_t CAP = 4096, CAN = 65536;
        uint8_t *buf = (uint8_t *)xmalloc(CAP + CAN);
        size_t cap = CAP, i, dmg = 0;
        pandaco_stats dst;
        pandaco_status r;
        memset(buf, 0xC7, CAP + CAN);
        dec_opt(&dop);
        r = pandaco_decode(bz, bl, buf, &cap, &dop, &dst);
        for (i = CAP; i < CAP + CAN; i++)
            if (buf[i] != 0xC7) dmg++;
        ST_EQ(r, PANDACO_ERROR_OUTPUTCAP);
        CHECK(dmg == 0,
              "BZMR cap 4096 < unpack 65536: canary intact (%lu damaged)",
              (unsigned long)dmg);
        CHECK(cap == CAP && dst.bytes_out == 0 && dst.bytes_in == bl,
              "error path: *dst_cap untouched (%lu), bytes_out = %llu, "
              "bytes_in = %llu",
              (unsigned long)cap, (unsigned long long)dst.bytes_out,
              (unsigned long long)dst.bytes_in);
        free(buf);
    }
    /* dst_cap exactly == unpack_size: still succeeds, byte-identical */
    {
        uint8_t *out; size_t ol;
        pandaco_stats dst;
        dec_opt(&dop);
        ST_EQ(do_decode(bz, bl, 65536, &dop, &out, &ol, &dst), PANDACO_OK);
        CHECK(ol == 65536 && memcmp(out, raw, 65536) == 0,
              "BZMR cap exactly unpack_size: OK, byte-identical");
        free(out);
    }
    /* the same small-cap scenario against an XZ stream: the XZ path's
     * min(*dst_cap, max_output) behaviour stays correct */
    {
        uint8_t *xz; size_t xl;
        const size_t CAP = 4096, CAN = 65536;
        uint8_t *buf = (uint8_t *)xmalloc(CAP + CAN);
        size_t cap = CAP, i, dmg = 0;
        pandaco_stats dst;
        pandaco_status r;
        xz = slurp("v_plain.xz", &xl);
        memset(buf, 0xC7, CAP + CAN);
        dec_opt(&dop);
        r = pandaco_decode(xz, xl, buf, &cap, &dop, &dst);
        for (i = CAP; i < CAP + CAN; i++)
            if (buf[i] != 0xC7) dmg++;
        ST_EQ(r, PANDACO_ERROR_OUTPUTCAP);
        CHECK(dmg == 0,
              "XZ cap 4096 < 200000 unpacked: canary intact (%lu damaged)",
              (unsigned long)dmg);
        free(buf); free(xz);
    }
    free(bz); free(raw);
}

/* ---------- t22: encode cancel wiring (blocker B1 regression) ---------- */

/* Phase 2 lane A probe3 content: deterministic, so the probe re-run and
 * this case exercise the same inputs. */
static uint8_t *probe_src(size_t n)
{
    uint8_t *b = (uint8_t *)xmalloc(n ? n : 1);
    size_t i;
    for (i = 0; i < n; i++)
        b[i] = (uint8_t)(i * 37 + (i >> 8));
    return b;
}

/* Background flipper: sleep `ms` milliseconds, then set the flag. */
typedef struct { volatile int *flag; unsigned ms; } CancelFlipArgs;

#ifdef _WIN32
static DWORD WINAPI cancel_flipper(LPVOID pv)
{
    CancelFlipArgs *a = (CancelFlipArgs *)pv;
    Sleep(a->ms);
    *(a->flag) = 1;
    return 0;
}
#else
static void *cancel_flipper(void *pv)
{
    CancelFlipArgs *a = (CancelFlipArgs *)pv;
    struct timespec ts;
    ts.tv_sec = a->ms / 1000;
    ts.tv_nsec = (long)(a->ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
    *(a->flag) = 1;
    return NULL;
}
#endif

static void t22_encode_cancel_wiring(void)
{
    static const size_t sizes[3] = { 145, 17684, 1u << 20 };
    static const char *labels[3] = { "145 B", "17 KiB (17684 B)", "1 MiB" };
    int i;
    CASE("encode cancel wiring: never-set flag == NULL (B1 regression)");

    /* 1. the missed path: cancel points at a flag that stays 0. Before the
     *    B1 fix the callback read its own function pointer as the flag and
     *    EVERY such encode returned CANCELLED. Must be OK and
     *    byte-identical to the same encode with cancel=NULL, and the
     *    library must not write through the flag. */
    for (i = 0; i < 3; i++) {
        uint8_t *src = probe_src(sizes[i]);
        pandaco_encode_options eo;
        volatile int zero = 0;
        uint8_t *a, *b;
        size_t la, lb, cap;
        pandaco_status sa, sb;

        enc_opt(&eo);
        eo.dict_size = 65536;
        eo.lc = 0; eo.lp = 0; eo.pb = 0; eo.fb = 160;
        eo.crc64 = 1;

        cap = pandaco_encode_bound(sizes[i], &eo);
        a = (uint8_t *)xmalloc(cap); la = cap;
        sa = pandaco_encode(src, sizes[i], a, &la, &eo, NULL);

        eo.cancel = &zero;
        cap = pandaco_encode_bound(sizes[i], &eo);
        b = (uint8_t *)xmalloc(cap); lb = cap;
        sb = pandaco_encode(src, sizes[i], b, &lb, &eo, NULL);

        CHECK(sa == PANDACO_OK && sb == PANDACO_OK && la == lb
                  && memcmp(a, b, la) == 0,
              "%s: cancel=&0 (never set) OK, byte-identical to cancel=NULL "
              "(%lu B out)", labels[i], (unsigned long)la);
        CHECK(zero == 0, "%s: cancel flag untouched by the library (still 0)",
              labels[i]);
        free(a); free(b); free(src);
    }

    /* 2. pre-set flag: entry check at the top of pandaco_encode still
     *    fires before any progress callback (existing behaviour kept). */
    {
        uint8_t *src = probe_src(17684);
        volatile int one = 1;
        pandaco_encode_options eo;
        size_t cap;
        uint8_t *dst;
        enc_opt(&eo);
        eo.cancel = &one;
        cap = pandaco_encode_bound(17684, &eo);
        dst = (uint8_t *)xmalloc(cap);
        CHECK(pandaco_encode(src, 17684, dst, &cap, &eo, NULL)
                  == PANDACO_ERROR_CANCELLED,
              "encode cancel=1 (pre-set) -> CANCELLED (entry-check path)");
        free(dst); free(src);
    }

    /* 3. mid-encode cancel: a background thread flips the flag 20 ms into
     *    a 16 MiB encode of INCOMPRESSIBLE data (LCG bytes). Compressible
     *    content would encode in a few ms and the flip could land after
     *    completion; fb=160 on random data runs for seconds, so the flip
     *    lands deep inside the progress-callback loop. The progress
     *    mechanism must report it: CANCELLED, not OK. */
    {
        const size_t N = 16u << 20;
        uint8_t *src = (uint8_t *)xmalloc(N);
        uint64_t s = 0x9E3779B97F4A7C15ull;
        size_t k;
        volatile int flag = 0;
        CancelFlipArgs fa;
        pandaco_encode_options eo;
        size_t cap, cap_out;
        uint8_t *dst;
        pandaco_status st;
#ifdef _WIN32
        HANDLE th;
#else
        pthread_t th;
#endif
        for (k = 0; k < N; k++) {
            s = s * 6364136223846793005ull + 1442695040888963407ull;
            src[k] = (uint8_t)(s >> 33);
        }
        enc_opt(&eo);
        eo.cancel = &flag;
        cap = pandaco_encode_bound(N, &eo);
        dst = (uint8_t *)xmalloc(cap);
        fa.flag = &flag; fa.ms = 20;
#ifdef _WIN32
        th = CreateThread(NULL, 0, cancel_flipper, &fa, 0, NULL);
        CHECK(th != NULL, "flipper thread created");
#else
        CHECK(pthread_create(&th, NULL, cancel_flipper, &fa) == 0,
              "flipper thread created");
#endif
        cap_out = cap;
        st = pandaco_encode(src, N, dst, &cap_out, &eo, NULL);
        /* flag is set by the thread; join before reading anything else */
#ifdef _WIN32
        WaitForSingleObject(th, INFINITE);
        CloseHandle(th);
#else
        pthread_join(th, NULL);
#endif
        CHECK(flag == 1, "flipper ran (flag set)");
        ST_EQ(st, PANDACO_ERROR_CANCELLED);
        free(dst); free(src);
    }

    /* 4. decode guard: the shared-struct fix must not disturb the decode
     *    path, which checks cancel inline - dop.cancel=&0 still roundtrips
     *    byte-identical. */
    {
        uint8_t *src = probe_src(17684);
        volatile int zero = 0;
        pandaco_encode_options eo;
        pandaco_decode_options dop;
        uint8_t *enc_buf;
        size_t elen, cap, dlen;
        uint8_t *out;
        pandaco_status st;

        enc_opt(&eo);
        eo.dict_size = 65536;
        eo.lc = 0; eo.lp = 0; eo.pb = 0; eo.fb = 160;
        eo.crc64 = 1;
        cap = pandaco_encode_bound(17684, &eo);
        enc_buf = (uint8_t *)xmalloc(cap);
        elen = cap;
        st = pandaco_encode(src, 17684, enc_buf, &elen, &eo, NULL);
        CHECK(st == PANDACO_OK, "guard: encode OK (%lu B)",
              (unsigned long)elen);

        dec_opt(&dop);
        dop.cancel = &zero;
        out = (uint8_t *)xmalloc(17684);
        dlen = 17684;
        st = pandaco_decode(enc_buf, elen, out, &dlen, &dop, NULL);
        CHECK(st == PANDACO_OK && dlen == 17684
                  && memcmp(out, src, 17684) == 0 && zero == 0,
              "decode with dop.cancel=&0: OK, byte-identical roundtrip");
        free(enc_buf); free(out); free(src);
    }
}

/* ---------- main ---------- */

int main(int argc, char **argv)
{
    if (argc > 1)
        snprintf(g_vecdir, sizeof(g_vecdir), "%s", argv[1]);
    else
        snprintf(g_vecdir, sizeof(g_vecdir), "%s", BZMR_VECTORS_DIR);

    printf("libbamboozmr test suite - %s\n", pandaco_build_string());
    printf("vectors: %s\n\n", g_vecdir);

    t01_version();
    t02_detect();
    t03_crc8();
    t04_roundtrip_small();
    t05_roundtrip_crc64();
    t06_empty();
    t07_determinism();
    t08_delta();
    t09_lc_lp_pb_fb();
    t10_dicts_presets();
    t11_auto_dict();
    t12_struct_size();
    t13_bzmr_rules();
    t14_empty_marker_rule();
    t15_encode_caps();
    t16_xz_fixtures();
    t17_xz_huge_dict();
    t18_xz_concat_garbage();
    t19_xz_truncate_corrupt();
    t20_xz_outputcap_cancel();
    t21_decode_dstcap();
    t22_encode_cancel_wiring();

    printf("\n%d/%d checks passed, %d failed (%d cases)\n",
           g_pass, g_pass + g_fail, g_fail, g_case);
    return g_fail ? 1 : 0;
}