/* PandaCo LZMA — public C11 streaming API (DRAFT v0.1 rev.2, 30 Dec 2026 — revised after AceBot's review)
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
    PANDACO_ACTION_SYNC_FLUSH = 1, /* finish the current LZMA2 chunk so a
                                      decoder can output everything so far */
    PANDACO_ACTION_FULL_FLUSH = 2, /* like SYNC_FLUSH plus dictionary reset
                                      point (LZMA2 chunk with dict reset) */
    PANDACO_ACTION_FINISH = 3    /* flush and close the stream */
} pandaco_action;

typedef void *(*pandaco_alloc_fn)(void *opaque, size_t size);
typedef void (*pandaco_free_fn)(void *opaque, void *ptr);

typedef struct {
    pandaco_alloc_fn alloc;
    pandaco_free_fn free;
    void *opaque;
} pandaco_allocator; /* NULL in options = default malloc/free */

typedef enum {
    PANDACO_FORMAT_LZMA1 = 0,   /* raw .lzma (LZMA1) */
    PANDACO_FORMAT_LZMA2 = 1,   /* raw LZMA2 */
    PANDACO_FORMAT_XZ = 2       /* .xz container */
} pandaco_format;

/* Presets mirror the CLI: 0 = fastest, 6 = default, 9 = max (suffix 'e'
 * in the CLI sets extreme=1). Fields may be overridden individually after
 * pandaco_options_preset(). */
typedef struct {
    uint32_t struct_size;   /* sizeof(pandaco_options); versioning for ABI */
    uint32_t preset;        /* 0..9 */
    int extreme;            /* 0/1 */
    uint64_t dict_size;     /* 0 = preset default; full SDK range accepted,
                               including sizes liblzma rejects */
    uint32_t lc, lp, pb;    /* UINT32_MAX = preset default; full SDK range,
                               lc+lp may exceed liblzma's limit of 4 */
    uint32_t threads;       /* 0 = auto, 1 = single-threaded */
    pandaco_format format;
} pandaco_options;

typedef struct pandaco_stream_s pandaco_stream; /* opaque */

/* Fills *opt with a preset. Returns PANDACO_ERROR_ARG for a NULL opt or a
 * preset above 9, PANDACO_OK otherwise. (Changed from void in draft 2 —
 * AceBot review: a void function has no error path.) */
pandaco_status pandaco_options_preset(pandaco_options *opt, uint32_t preset);

/* Encoder */
pandaco_status pandaco_encoder_create(pandaco_stream **out,
                                      const pandaco_options *opt,
                                      const pandaco_allocator *alloc);
pandaco_status pandaco_encode(pandaco_stream *s,
                              const uint8_t **in, size_t *in_size,
                              uint8_t **out, size_t *out_size,
                              pandaco_action action);

/* Decoder options: the policy surface where compatibility bugs hide
 * (AceBot catalogue review). */
typedef struct {
    uint32_t struct_size;   /* sizeof(pandaco_decoder_options) */
    pandaco_format format;  /* LZMA1/LZMA2/XZ, or auto-detect in the wrapper */
    uint64_t memlimit;      /* 0 = no limit; caps header-declared dict size
                               too, as a DoS guard */
    uint32_t flags;         /* PANDACO_DECODE_* bitmask */
} pandaco_decoder_options;

#define PANDACO_DECODE_CONCATENATED  0x01 /* decode concatenated streams */
#define PANDACO_DECODE_IGNORE_CHECK  0x02 /* don't verify .xz check field */
#define PANDACO_DECODE_TELL_ANY_CHECK 0x04 /* report check type to caller */
#define PANDACO_DECODE_STRICT        0x08 /* trailing garbage/padding is an
                                             error, not silently ignored */

/* Decoder: accepts the full SDK lc/lp/pb/dict range. */
pandaco_status pandaco_decoder_create(pandaco_stream **out,
                                      const pandaco_decoder_options *opt,
                                      const pandaco_allocator *alloc);
pandaco_status pandaco_decode(pandaco_stream *s,
                              const uint8_t **in, size_t *in_size,
                              uint8_t **out, size_t *out_size,
                              pandaco_action action);

/* Re-initialise an existing stream for a new job (T3: safe 1,000x+,
 * including after PANDACO_ERROR_FORMAT). Direction (encode/decode) is
 * preserved. pandaco_stream_reset() keeps the creation options;
 * pandaco_stream_reset_with_options() replaces them — encoder streams
 * take pandaco_options, decoder streams pandaco_decoder_options
 * (AceBot review point 1: T3 includes changing options between jobs).
 * If a reset returns an error, the stream is dead: destroy it, do not
 * retry the reset and do not use the stream. */
pandaco_status pandaco_stream_reset(pandaco_stream *s);
pandaco_status pandaco_stream_reset_with_options(pandaco_stream *s,
                                                  const void *options);
/* Create functions set *out = NULL on failure before returning an error.
 * pandaco_stream_destroy(NULL) is a no-op. Destroying the same stream
 * twice is a caller bug and is NOT safe. */
void pandaco_stream_destroy(pandaco_stream *s);

/* Buffer contract for pandaco_encode/pandaco_decode: *in and *out are
 * advanced and *in_size / *out_size reduced by the amounts consumed /
 * produced. Zero-size input is legal with SYNC_FLUSH/FINISH. With
 * FINISH, keep calling until PANDACO_STREAM_END; PANDACO_OK means
 * "not finished yet". At least one byte of progress is guaranteed per
 * call unless both buffers are empty/full respectively.
 *
 * Totals for --json stats and tests. Valid at any point, not only after
 * STREAM_END, so callers can report progress during long jobs. */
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
