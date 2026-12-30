/* PandaCo LZMA — public C11 streaming API (DRAFT v0.1, 30 Dec 2026)
 *
 * Copyright (c) 2026 Benjamin Nicholas Miller (PandaCo). MIT licence.
 * Compression core based on the public-domain LZMA SDK (Igor Pavlov);
 * the SDK itself is not covered by this licence. See LICENSE.
 *
 * Design rules (docs/DESIGN.md §4):
 *  - Init once per stream, no global state, explicit allocator.
 *  - Thread-safe per stream: distinct streams may run concurrently.
 *  - A stream may be re-initialised and reused any number of times,
 *    including after an error (regression target T3 — the class of bug
 *    liblzma's MT encoder had, fixed in XZ 5.8.5).
 *  - All errors are explicit return codes; nothing fails silently.
 */
#ifndef PANDACO_H
#define PANDACO_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PANDACO_VERSION_MAJOR 0
#define PANDACO_VERSION_MINOR 1
#define PANDACO_VERSION_PATCH 0

typedef enum {
    PANDACO_OK = 0,
    PANDACO_STREAM_END = 1,
    PANDACO_ERROR_ARG = -1,      /* null / invalid argument */
    PANDACO_ERROR_FORMAT = -2,   /* corrupt or unsupported stream */
    PANDACO_ERROR_LIMIT = -3,    /* lc/lp/pb/dict outside supported range */
    PANDACO_ERROR_MEMORY = -4,
    PANDACO_ERROR_STATE = -5,    /* called in wrong order for stream state */
    PANDACO_ERROR_IO = -6
} pandaco_status;

typedef enum {
    PANDACO_ACTION_RUN = 0,      /* consume/produce as much as possible */
    PANDACO_ACTION_FINISH = 1    /* flush and close the stream */
} pandaco_action;

typedef void *(*pandaco_alloc_fn)(void *opaque, size_t size);
typedef void (*pandaco_free_fn)(void *opaque, void *ptr);

typedef struct {
    pandaco_alloc_fn alloc;
    pandaco_free_fn free;
    void *opaque;
} pandaco_allocator; /* NULL in options = default malloc/free */

/* Presets mirror the CLI: 0 = fastest, 6 = default, 9 = max (suffix 'e'
 * in the CLI sets extreme=1). Fields may be overridden individually after
 * pandaco_options_preset(). */
typedef struct {
    uint32_t preset;        /* 0..9 */
    int extreme;            /* 0/1 */
    uint64_t dict_size;     /* 0 = preset default; full SDK range accepted,
                               including sizes liblzma rejects */
    uint32_t lc, lp, pb;    /* UINT32_MAX = preset default; full SDK range,
                               lc+lp may exceed liblzma's limit of 4 */
    uint32_t threads;       /* 0 = auto, 1 = single-threaded */
    int format;             /* pandaco_format */
} pandaco_options;

typedef enum {
    PANDACO_FORMAT_LZMA1 = 0,   /* raw .lzma (LZMA1) */
    PANDACO_FORMAT_LZMA2 = 1,   /* raw LZMA2 */
    PANDACO_FORMAT_XZ = 2       /* .xz container */
} pandaco_format;

typedef struct pandaco_stream_s pandaco_stream; /* opaque */

void pandaco_options_preset(pandaco_options *opt, uint32_t preset);

/* Encoder */
pandaco_status pandaco_encoder_create(pandaco_stream **out,
                                      const pandaco_options *opt,
                                      const pandaco_allocator *alloc);
pandaco_status pandaco_encode(pandaco_stream *s,
                              const uint8_t **in, size_t *in_size,
                              uint8_t **out, size_t *out_size,
                              pandaco_action action);

/* Decoder: accepts the full SDK lc/lp/pb/dict range. */
pandaco_status pandaco_decoder_create(pandaco_stream **out,
                                      const pandaco_allocator *alloc);
pandaco_status pandaco_decode(pandaco_stream *s,
                              const uint8_t **in, size_t *in_size,
                              uint8_t **out, size_t *out_size,
                              pandaco_action action);

/* Re-initialise an existing stream for a new job (T3: safe 1,000x+,
 * including after PANDACO_ERROR_FORMAT). */
pandaco_status pandaco_stream_reset(pandaco_stream *s);
void pandaco_stream_destroy(pandaco_stream *s);

/* Totals for --json stats and tests. Valid after STREAM_END. */
typedef struct {
    uint64_t bytes_in;
    uint64_t bytes_out;
    uint64_t elapsed_ns; /* measured by the caller/CLI, 0 if unset */
} pandaco_stats;
pandaco_status pandaco_stream_stats(const pandaco_stream *s, pandaco_stats *st);

const char *pandaco_status_string(pandaco_status st);
uint32_t pandaco_version_number(void); /* MAJOR*10000 + MINOR*100 + PATCH */

#ifdef __cplusplus
}
#endif
#endif /* PANDACO_H */
