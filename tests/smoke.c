/* smoke.c - first light: library sanity before the full test suite.
 * cl /nologo /std:c11 /I..\include smoke.c ..\build\bamboozmr.lib /Fe:smoke.exe
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "pandaco/pandaco.h"

static uint64_t s_rng;
static uint64_t rng64(void)
{
    s_rng ^= s_rng >> 12; s_rng ^= s_rng << 25; s_rng ^= s_rng >> 27;
    return s_rng * 0x2545F4914F6CDD1DULL;
}
static void put_u16(uint8_t *p, uint16_t v)
{ p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);  p[3] = (uint8_t)v;
}
static void put_u64(uint8_t *p, uint64_t v)
{ int i; for (i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (56 - 8 * i)); }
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

#define ENCODER_DEFAULTS(e) do { (e)->lc = PANDACO_DEFAULT; (e)->lp = PANDACO_DEFAULT; (e)->pb = PANDACO_DEFAULT; (e)->fb = PANDACO_DEFAULT; } while (0)

static int fails = 0;
#define CHECK(cond, name) do { \
    printf("%-44s %s\n", name, (cond) ? "OK" : "FAIL"); \
    if (!(cond)) fails++; } while (0)

int main(void)
{
    /* 1. empty round-trip */
    {
        uint8_t dst[4096];
        size_t cap = sizeof(dst), out_len;
        pandaco_decode_options d;
        pandaco_status st;
        memset(&d, 0, sizeof(d));
        d.struct_size = (uint32_t)sizeof(d);
        st = pandaco_encode(NULL, 0, dst, &cap, NULL, NULL);
        printf("[1] empty encode: st=%d out=%zu\n", st, cap);
        out_len = cap;
        st = pandaco_decode(dst, out_len, dst, &out_len, &d, NULL);
        printf("[1] decode: st=%d cap=%zu\n", st, out_len);
        CHECK(st == PANDACO_OK && out_len == 0, "[1] empty round-trip");
    }

    /* 2. 1 MiB pseudo-random, default preset, crc64 */
    {
        size_t n = 1u << 20, i;
        uint8_t *src = malloc(n), *dst = malloc(n + 4096), *back = malloc(n);
        pandaco_encode_options e;
        pandaco_decode_options d;
        pandaco_status st;
        size_t cap, dcap;
        s_rng = 0x853c49e6748fea9bULL;
        for (i = 0; i < n / 8; i++) { uint64_t v = rng64(); memcpy(src + i * 8, &v, 8); }
        memset(&e, 0, sizeof(e)); e.struct_size = (uint32_t)sizeof(e); ENCODER_DEFAULTS(&e); e.crc64 = 1;
        cap = n + 4096;
        st = pandaco_encode(src, n, dst, &cap, &e, NULL);
        printf("[2] encode: st=%d %zu -> %zu\n", st, n, cap);
        memset(&d, 0, sizeof(d)); d.struct_size = (uint32_t)sizeof(d);
        dcap = n;
        st = pandaco_decode(dst, cap, back, &dcap, &d, NULL);
        printf("[2] decode: st=%d cap=%zu\n", st, dcap);
        CHECK(st == PANDACO_OK && dcap == n && memcmp(back, src, n) == 0,
              "[2] 1MiB round-trip + crc64");
        free(src); free(dst); free(back);
    }

    /* 3. delta=16, 512 KiB channel-stride pattern, crc64 */
    {
        size_t n = 512u << 10, i;
        uint8_t *src = malloc(n), *back = malloc(n), *dst = malloc(n + 4096);
        pandaco_encode_options e;
        pandaco_decode_options d;
        pandaco_status st;
        size_t cap, dcap;
        for (i = 0; i < n; i++) src[i] = (uint8_t)(i * 7 + (i / 256) * 13);
        memset(&e, 0, sizeof(e)); e.struct_size = (uint32_t)sizeof(e); ENCODER_DEFAULTS(&e);
        e.delta_dist = 16; e.crc64 = 1;
        cap = n + 4096;
        st = pandaco_encode(src, n, dst, &cap, &e, NULL);
        printf("[3] delta encode: st=%d %zu -> %zu\n", st, n, cap);
        memset(&d, 0, sizeof(d)); d.struct_size = (uint32_t)sizeof(d);
        dcap = n;
        st = pandaco_decode(dst, cap, back, &dcap, &d, NULL);
        printf("[2] decode: st=%d cap=%zu\n", st, dcap);
        CHECK(st == PANDACO_OK && dcap == n && memcmp(back, src, n) == 0,
              "[3] delta round-trip");
        free(src); free(back); free(dst);
    }

    /* 4. output cap on the BZMR path (R9) */
    {
        size_t n = 30000, i;
        uint8_t *src = malloc(n), *dst = malloc(n + 4096);
        pandaco_encode_options e;
        pandaco_decode_options d;
        pandaco_status st;
        size_t cap, dcap = 16;
        s_rng = 12345;
        for (i = 0; i < n; i++) src[i] = (uint8_t)rng64();
        memset(&e, 0, sizeof(e)); e.struct_size = (uint32_t)sizeof(e); ENCODER_DEFAULTS(&e);
        cap = n + 4096;
        st = pandaco_encode(src, n, dst, &cap, &e, NULL);
        memset(&d, 0, sizeof(d)); d.struct_size = (uint32_t)sizeof(d);
        d.max_output = 10000;
        st = pandaco_decode(dst, cap, dst, &dcap, &d, NULL);
        printf("[4] capped decode: st=%d (want %d)\n",
               st, PANDACO_ERROR_OUTPUTCAP);
        CHECK(st == PANDACO_ERROR_OUTPUTCAP, "[4] output cap R9");
        free(src); free(dst);
    }

    /* 5. hand-crafted huge-dict header vs memlimit (R10) */
    {
        uint8_t stream[36];
        pandaco_decode_options d;
        pandaco_status st;
        size_t dcap = 16;
        uint8_t *dst = malloc(64);
        memset(stream, 0, sizeof(stream));
        stream[0] = 'B'; stream[1] = 'Z'; stream[2] = 'M'; stream[3] = 'R';
        stream[4] = 1;
        put_u16(stream + 6, 35);
        put_u64(stream + 8, 0);          /* unpack */
        put_u64(stream + 16, 1);         /* pack */
        put_u32(stream + 24, 1u << 30);  /* dict 1 GiB */
        put_u16(stream + 31, 64 - 5);    /* fb */
        stream[34] = crc8(stream, 34);
        stream[35] = 0x00;               /* end-marker chunk */
        memset(&d, 0, sizeof(d)); d.struct_size = (uint32_t)sizeof(d);
        d.memlimit = 1u << 20;
        st = pandaco_decode(stream, 36, dst, &dcap, &d, NULL);
        printf("[5] huge-dict decode: st=%d (want %d)\n",
               st, PANDACO_ERROR_MEMLIMIT);
        CHECK(st == PANDACO_ERROR_MEMLIMIT, "[5] memlimit on dict R10");
        free(dst);
    }

    /* 6. garbage */
    {
        uint8_t g[64], dst[64];
        size_t dcap = 64;
        pandaco_decode_options d;
        pandaco_status st;
        memset(g, 0xAB, sizeof(g));
        memset(&d, 0, sizeof(d)); d.struct_size = (uint32_t)sizeof(d);
        d.max_output = 1u << 20;
        st = pandaco_decode(g, sizeof(g), dst, &dcap, &d, NULL);
        printf("[6] garbage: st=%d (want %d)\n", st, PANDACO_ERROR_FORMAT);
        CHECK(st == PANDACO_ERROR_FORMAT, "[6] garbage rejected");
    }

    /* 7. version */
    printf("[7] version: %s (%u)\n", pandaco_version_string(),
           pandaco_version_number());
    CHECK(strcmp(pandaco_version_string(), "0.1.0") == 0,
          "[7] version string");

    printf("\n%s (%d failures)\n", fails ? "SOME FAILED" : "ALL PASS", fails);
    return fails ? 1 : 0;
}