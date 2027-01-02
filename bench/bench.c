/* bench.c - libbamboozmr codec-only bench harness.
 *
 *   bzmr_bench <file> <preset> <delta> <runs>
 *
 * Reads the file once, then times `runs` encode+decode pairs of the codec
 * calls themselves (monotonic clock, no process/file I/O inside
 * the timed region), verifies the round-trip, and prints one KEY=VALUE
 * line for bench/run_bench_phase1.py to merge with its liblzma numbers.
 *
 * Encode options mirror the 7ZLAF role: preset (lc/lp/pb/fb left at the
 * preset default), dict from the auto rule (UINT64_MAX: next pow2 >=
 * src_len, the 7ZLAF rule - 8 MiB for these corpora, matching liblzma's
 * preset-6 dict), delta pre-filter, CRC-64 on.
 * Decode uses default memlimit and an exact-size output cap.
 *
 * Copyright (c) 2026 Benjamin Nicholas Miller (PandaCo). MIT licence.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#endif

#include "pandaco/pandaco.h"

static uint64_t now_ns(void)
{
#ifdef _WIN32
    static LARGE_INTEGER freq;
    static int have_freq = 0;
    LARGE_INTEGER t;
    if (!have_freq) { QueryPerformanceFrequency(&freq); have_freq = 1; }
    QueryPerformanceCounter(&t);
    return (uint64_t)((double)t.QuadPart * 1e9 / (double)freq.QuadPart);
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
#endif
}

static int u64_cmp(const void *a, const void *b)
{
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

static uint64_t median(uint64_t *v, size_t n)
{
    qsort(v, n, sizeof(v[0]), u64_cmp);
    return v[n / 2];
}

int main(int argc, char **argv)
{
    const char *path;
    uint32_t preset, delta;
    int runs, i;
    uint8_t *raw, *enc, *dec;
    size_t raw_len, cap, dcap, last_cap;
    pandaco_encode_options eo;
    pandaco_decode_options dop;
    pandaco_stats se, sd;
    uint64_t *enc_t, *dec_t;
    uint64_t enc_med, dec_med;
    int rt_ok;

    if (argc < 5) {
        fprintf(stderr, "usage: bzmr_bench <file> <preset> <delta> <runs>\n");
        return 2;
    }
    path = argv[1];
    preset = (uint32_t)strtoul(argv[2], NULL, 0);
    delta = (uint32_t)strtoul(argv[3], NULL, 0);
    runs = atoi(argv[4]);
    if (runs < 1) runs = 1;

    {
        FILE *f = fopen(path, "rb");
        long n;
        if (!f) { fprintf(stderr, "bzmr_bench: cannot open %s\n", path); return 2; }
        fseek(f, 0, SEEK_END);
        n = ftell(f);
        fseek(f, 0, SEEK_SET);
        raw = (uint8_t *)malloc((size_t)n ? (size_t)n : 1);
        if (!raw || (n && fread(raw, 1, (size_t)n, f) != (size_t)n)) {
            fprintf(stderr, "bzmr_bench: read error\n"); return 2;
        }
        fclose(f);
        raw_len = (size_t)n;
    }

    enc_t = (uint64_t *)malloc(runs * sizeof(uint64_t));
    dec_t = (uint64_t *)malloc(runs * sizeof(uint64_t));

    memset(&eo, 0, sizeof(eo));
    eo.struct_size = (uint32_t)sizeof(eo);
    eo.preset = preset;
    eo.lc = PANDACO_DEFAULT; eo.lp = PANDACO_DEFAULT;
    eo.pb = PANDACO_DEFAULT; eo.fb = PANDACO_DEFAULT;
    eo.dict_size = UINT64_MAX;          /* auto rule: >= src_len, 7ZLAF role */
    eo.delta_dist = delta;
    eo.crc64 = 1;

    cap = pandaco_encode_bound(raw_len, &eo);
    enc = (uint8_t *)malloc(cap ? cap : 1);
    dec = (uint8_t *)malloc(raw_len + 4096);
    if (!enc || !dec || !enc_t || !dec_t) {
        fprintf(stderr, "bzmr_bench: OOM\n"); return 2;
    }

    rt_ok = 1;
    last_cap = 0;
    for (i = 0; i < runs; i++) {
        uint64_t t0, t1, t2;
        pandaco_status rc;
        cap = pandaco_encode_bound(raw_len, &eo);
        memset(&se, 0, sizeof(se));
        t0 = now_ns();
        rc = pandaco_encode(raw, raw_len, enc, &cap, &eo, &se);
        t1 = now_ns();
        if (rc != PANDACO_OK) {
            fprintf(stderr, "bzmr_bench: encode st=%d\n", (int)rc);
            return 1;
        }
        last_cap = cap;
        memset(&dop, 0, sizeof(dop));
        dop.struct_size = (uint32_t)sizeof(dop);
        dop.max_output = raw_len + 4096;
        dcap = raw_len + 4096;
        memset(&sd, 0, sizeof(sd));
        if (pandaco_decode(enc, last_cap, dec, &dcap, &dop, &sd) != PANDACO_OK ||
            dcap != raw_len || memcmp(dec, raw, raw_len) != 0) {
            rt_ok = 0;
        }
        t2 = now_ns();
        enc_t[i] = t1 - t0;
        dec_t[i] = t2 - t1;
    }

    enc_med = median(enc_t, (size_t)runs);
    dec_med = median(dec_t, (size_t)runs);

    printf("BENCH file=%s preset=%u delta=%u runs=%d "
           "in=%zu out=%zu ratio=%.6f "
           "enc_ns=%llu dec_ns=%llu "
           "enc_mbps=%.1f dec_mbps=%.1f "
           "enc_peak=%llu dec_peak=%llu dict=%llu rt=%d\n",
           path, preset, delta, runs,
           raw_len, last_cap, (double)last_cap / (double)raw_len,
           (unsigned long long)enc_med, (unsigned long long)dec_med,
           raw_len / 1e6 / ((double)enc_med / 1e9),
           raw_len / 1e6 / ((double)dec_med / 1e9),
           (unsigned long long)se.mem_peak, (unsigned long long)sd.mem_peak,
           (unsigned long long)se.dict_size, rt_ok);

    free(enc_t); free(dec_t); free(enc); free(dec); free(raw);
    return 0;
}