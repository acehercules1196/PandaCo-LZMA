/* pandaco.c - PandaCo LZMA command-line tool (libbamboozmr).
 *
 * A thin, strict CLI over the LZMA SDK 26.07 encoder/decoder
 * (public domain, Igor Pavlov). Reads and writes the classic .lzma
 * format (LZMA1, properties + dictionary size + uncompressed size),
 * interoperable with the SDK baseline and `xz --format=lzma`.
 *
 * Themed like 7ZLAF's CLI (see src/cli_theme.h): DOS colours for
 * messages, the split-face banner on interactive startup
 * (src/logo_ascii.h, DESIGN banner clause).
 *
 * Portable C11: builds on Linux (gcc/clang) and Windows (MSVC/MinGW)
 * via CMake. Windows consoles get binary stdin/stdout and VT
 * processing so the theme and banner render in colour.
 *
 * Copyright (c) 2026 Benjamin Nicholas Miller (PandaCo). MIT licence.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#ifdef _WIN32
#include <io.h>
#include <fcntl.h>
#include <windows.h>
#define PC_ISATTY(fd) _isatty(fd)
#define PC_FILENO(f) _fileno(f)
#else
#include <unistd.h>
#define PC_ISATTY(fd) isatty(fd)
#define PC_FILENO(f) fileno(f)
#endif

#include "LzmaEnc.h"
#include "LzmaDec.h"
#include "Alloc.h"

#include "cli_theme.h"
#include "logo_ascii.h"

#define PANDACO_VERSION "0.0.4-alpha"

static const ISzAlloc *const g_alloc_ptr = &g_Alloc;
#define g_alloc (*g_alloc_ptr)

/* ---------- stream adapters over FILE* ---------- */
typedef struct { ISeqInStream vt; FILE *f; uint64_t total; int err; } FileIn;
static SRes FileIn_Read(const ISeqInStream *pp, void *buf, size_t *size)
{
    FileIn *p = (FileIn *)pp;
    size_t n = fread(buf, 1, *size, p->f);
    if (n == 0 && *size != 0 && ferror(p->f)) { p->err = 1; return SZ_ERROR_READ; }
    *size = n; p->total += n;
    return SZ_OK;
}
typedef struct { ISeqOutStream vt; FILE *f; uint64_t total; int err; } FileOut;
static size_t FileOut_Write(const ISeqOutStream *pp, const void *buf, size_t size)
{
    FileOut *p = (FileOut *)pp;
    size_t n = p->f ? fwrite(buf, 1, size, p->f) : size;
    if (n != size) p->err = 1;
    p->total += n;
    return n;
}

/* ---------- presets ---------- */
typedef struct { uint32_t dict; int algo; uint32_t fb; } Preset;
static const Preset kPresets[10] = {
    { 1u << 16, 0, 8 },   /* -0 */
    { 1u << 18, 0, 32 },  /* -1 */
    { 1u << 20, 0, 32 },  /* -2 */
    { 1u << 21, 1, 32 },  /* -3 */
    { 1u << 22, 1, 32 },  /* -4 */
    { 1u << 22, 1, 64 },  /* -5 */
    { 1u << 23, 1, 64 },  /* -6 (default) */
    { 1u << 24, 1, 128 }, /* -7 */
    { 1u << 25, 1, 273 }, /* -8 */
    { 1u << 26, 1, 273 }, /* -9 */
};

/* ---------- helpers ---------- */
static void write_le64(FILE *f, uint64_t v)
{
    for (int i = 0; i < 8; i++) fputc((int)(v >> (8 * i)) & 0xFF, f);
}
static int read_exact(FILE *f, unsigned char *buf, size_t n)
{
    return fread(buf, 1, n, f) == n;
}
static uint64_t get_le64(const unsigned char *b)
{
    uint64_t v = 0;
    for (int i = 7; i >= 0; i--) v = (v << 8) | b[i];
    return v;
}

/* ---------- encode ---------- */
static int do_encode(FILE *in, FILE *out, const Preset *pr, int size_known,
                     uint64_t in_size, uint64_t *in_bytes, uint64_t *out_bytes)
{
    CLzmaEncHandle enc = LzmaEnc_Create(&g_alloc);
    if (!enc) return 1;
    CLzmaEncProps props;
    LzmaEncProps_Init(&props);
    props.level = -1; /* take the fields below literally */
    props.dictSize = pr->dict;
    props.lc = 3; props.lp = 0; props.pb = 2;
    props.algo = pr->algo; props.fb = pr->fb;
    props.writeEndMark = size_known ? 0 : 1;
    props.numThreads = 1;
    SRes res = LzmaEnc_SetProps(enc, &props);
    if (res != SZ_OK) { LzmaEnc_Destroy(enc, &g_alloc, &g_alloc); return 1; }

    unsigned char header[LZMA_PROPS_SIZE];
    size_t header_size = LZMA_PROPS_SIZE;
    res = LzmaEnc_WriteProperties(enc, header, &header_size);
    if (res != SZ_OK) { LzmaEnc_Destroy(enc, &g_alloc, &g_alloc); return 1; }
    fwrite(header, 1, header_size, out);
    write_le64(out, size_known ? in_size : (uint64_t)-1);

    FileIn fin; fin.vt.Read = FileIn_Read; fin.f = in; fin.total = 0; fin.err = 0;
    FileOut fout; fout.vt.Write = FileOut_Write; fout.f = out; fout.total = 0; fout.err = 0;
    res = LzmaEnc_Encode(enc, &fout.vt, &fin.vt, NULL, &g_alloc, &g_alloc);
    LzmaEnc_Destroy(enc, &g_alloc, &g_alloc);
    if (in_bytes) *in_bytes = fin.total;
    if (out_bytes) *out_bytes = fout.total + header_size + 8;
    return (res == SZ_OK && !fin.err && !fout.err) ? 0 : 1;
}

/* ---------- decode (also used for -t with out == NULL) ---------- */
#define DEC_IN  (1u << 15)
#define DEC_OUT (1u << 15)
static int do_decode(FILE *in, FILE *out, uint64_t *in_bytes, uint64_t *out_bytes,
                     int *trailing)
{
    unsigned char header[LZMA_PROPS_SIZE + 8];
    if (!read_exact(in, header, sizeof header)) return 1;
    uint64_t unpack_size = get_le64(header + LZMA_PROPS_SIZE);
    const int there_is_size = (unpack_size != (uint64_t)-1);
    uint64_t remaining = unpack_size;

    CLzmaDec dec;
    LzmaDec_Construct(&dec);
    SRes res = LzmaDec_Allocate(&dec, header, LZMA_PROPS_SIZE, &g_alloc);
    if (res != SZ_OK) { LzmaDec_Free(&dec, &g_alloc); return 1; }
    LzmaDec_Init(&dec);

    unsigned char in_buf[DEC_IN], out_buf[DEC_OUT];
    size_t in_pos = 0, in_size = 0;
    uint64_t total_in = sizeof header, total_out = 0;
    int rc = 1;
    for (;;) {
        if (in_pos == in_size) {
            in_size = fread(in_buf, 1, DEC_IN, in);
            in_pos = 0;
            total_in += in_size;
        }
        size_t in_processed = in_size - in_pos;
        size_t out_processed = DEC_OUT;
        ELzmaFinishMode finish = LZMA_FINISH_ANY;
        if (there_is_size && (uint64_t)out_processed > remaining) {
            out_processed = (size_t)remaining;
            finish = LZMA_FINISH_END;
        }
        ELzmaStatus status;
        res = LzmaDec_DecodeToBuf(&dec, out_buf, &out_processed,
                                  in_buf + in_pos, &in_processed, finish, &status);
        in_pos += in_processed;
        if (out_processed) {
            if (out && fwrite(out_buf, 1, out_processed, out) != out_processed) break;
            total_out += out_processed;
            remaining -= out_processed;
        }
        if (res != SZ_OK) break;
        if (there_is_size && remaining == 0) { rc = 0; break; }
        if (in_processed == 0 && out_processed == 0) {
            if (!there_is_size && status == LZMA_STATUS_FINISHED_WITH_MARK) rc = 0;
            break; /* otherwise: truncated or corrupt */
        }
        if (in_size == 0 && in_pos == 0 && feof(in)) {
            /* no more input will ever arrive */
            if (!there_is_size && status == LZMA_STATUS_FINISHED_WITH_MARK) rc = 0;
            if (there_is_size && remaining == 0) rc = 0;
            if (rc != 0 && in_processed == 0 && out_processed == 0) break;
        }
    }
    if (rc == 0 && trailing) {
        /* a clean stream must end the input: anything left over,
         * buffered or still unread, is trailing garbage (xz rejects it) */
        *trailing = 0;
        if (in_size > in_pos) *trailing = 1;
        else if (fgetc(in) != EOF) *trailing = 1;
        if (*trailing) rc = 1;
    }
    LzmaDec_Free(&dec, &g_alloc);
    if (in_bytes) *in_bytes = total_in;
    if (out_bytes) *out_bytes = total_out;
    return rc;
}

/* ---------- CLI ---------- */
static const char *kLongOpts[] = {
    "compress", "decompress", "test", "stdout", "keep", "force", "verbose",
    "quiet", "json", "no-banner", "help", "version", NULL
};
static void json_escape(FILE *f, const char *s)
{
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') fprintf(f, "\\%c", c);
        else if (c < 0x20) fprintf(f, "\\u%04x", c);
        else fputc(c, f);
    }
}
static int lev_dist(const char *a, const char *b)
{
    size_t la = strlen(a), lb = strlen(b);
    int d[32][32];
    if (la > 31 || lb > 31) return 99;
    for (size_t i = 0; i <= la; i++) d[i][0] = (int)i;
    for (size_t j = 0; j <= lb; j++) d[0][j] = (int)j;
    for (size_t i = 1; i <= la; i++)
        for (size_t j = 1; j <= lb; j++) {
            int cost = a[i - 1] == b[j - 1] ? 0 : 1;
            int m = d[i - 1][j] + 1;
            if (d[i][j - 1] + 1 < m) m = d[i][j - 1] + 1;
            if (d[i - 1][j - 1] + cost < m) m = d[i - 1][j - 1] + cost;
            d[i][j] = m;
        }
    return d[la][lb];
}
static const char *suggest(const char *bad)
{
    const char *best = NULL; int best_d = 3;
    for (int i = 0; kLongOpts[i]; i++) {
        int d = lev_dist(bad, kLongOpts[i]);
        if (d < best_d) { best_d = d; best = kLongOpts[i]; }
    }
    return best;
}

static void print_help(const pandaco_theme *t)
{
    printf("%spandaco%s - PandaCo LZMA (libbamboozmr) %s\n\n",
           t->heading, t->reset, PANDACO_VERSION);
    printf("%sUsage:%s pandaco [options] [files...]\n\n", t->group, t->reset);
    printf("  -z, --compress     compress (default)\n");
    printf("  -d, --decompress   decompress .lzma files\n");
    printf("  -t, --test         test integrity, write nothing\n");
    printf("  -0 .. -9           preset (default -6)\n");
    printf("  -c, --stdout       write to standard output\n");
    printf("  -k, --keep         keep input files (always, in this version)\n");
    printf("  -f, --force        overwrite existing output files\n");
    printf("      --json         print one JSON stats line per file\n");
    printf("      --no-banner    suppress the startup banner\n");
    printf("  -v, --verbose      verbose\n");
    printf("  -q, --quiet        quiet\n");
    printf("  -h, --help         this help\n");
    printf("  -V, --version      version\n");
    printf("\nFormat: classic .lzma (LZMA1). Input files are never deleted.\n");
}

#ifdef _WIN32
UINT pc_saved_out_cp = 0, pc_saved_in_cp = 0;
void pc_restore_cp(void)
{
    if (pc_saved_out_cp) SetConsoleOutputCP(pc_saved_out_cp);
    if (pc_saved_in_cp) SetConsoleCP(pc_saved_in_cp);
}
#endif

typedef struct {
    char **items;
    size_t len;
    size_t cap;
} FileList;

static void filelist_free(FileList *list)
{
    for (size_t i = 0; i < list->len; i++)
        free(list->items[i]);
    free(list->items);
    list->items = NULL;
    list->len = 0;
    list->cap = 0;
}

static int filelist_push_owned(FileList *list, char *path)
{
    if (list->len == list->cap) {
        size_t new_cap = list->cap ? list->cap * 2 : 16;
        if (new_cap < list->cap || new_cap > (size_t)-1 / sizeof(char *))
            return -1;
        char **tmp = (char **)realloc(list->items, new_cap * sizeof(char *));
        if (!tmp) return -1;
        list->items = tmp;
        list->cap = new_cap;
    }
    list->items[list->len++] = path;
    return 0;
}

static int filelist_push_copy(FileList *list, const char *s)
{
    size_t n = strlen(s) + 1;
    char *copy = (char *)malloc(n);
    if (!copy) return -1;
    memcpy(copy, s, n);
    if (filelist_push_owned(list, copy) != 0) {
        free(copy);
        return -1;
    }
    return 0;
}

#ifdef _WIN32
static int cmp_strptr(const void *a, const void *b)
{
    const char *sa = *(const char *const *)a;
    const char *sb = *(const char *const *)b;
    return strcmp(sa, sb);
}

static int filelist_add_arg(FileList *list, const char *arg)
{
    if (!strchr(arg, '*') && !strchr(arg, '?'))
        return filelist_push_copy(list, arg);

    WIN32_FIND_DATAA ffd;
    HANDLE h = FindFirstFileA(arg, &ffd);
    if (h == INVALID_HANDLE_VALUE)
        return filelist_push_copy(list, arg);

    size_t prefix_len = 0;
    for (size_t i = 0; arg[i] != '\0'; i++) {
        if (arg[i] == '\\' || arg[i] == '/' || arg[i] == ':')
            prefix_len = i + 1;
    }

    const size_t start = list->len;
    int oom = 0;
    do {
        if (ffd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;
        size_t name_len = strlen(ffd.cFileName);
        char *path = (char *)malloc(prefix_len + name_len + 1);
        if (!path) { oom = 1; break; }
        if (prefix_len)
            memcpy(path, arg, prefix_len);
        memcpy(path + prefix_len, ffd.cFileName, name_len + 1);
        if (filelist_push_owned(list, path) != 0) {
            free(path);
            oom = 1;
            break;
        }
    } while (FindNextFileA(h, &ffd));
    FindClose(h);

    if (oom) return -1;

    if (list->len == start)
        return filelist_push_copy(list, arg);

    if (list->len - start > 1)
        qsort(list->items + start, list->len - start, sizeof(char *), cmp_strptr);
    return 0;
}
#else
static int filelist_add_arg(FileList *list, const char *arg)
{
    return filelist_push_copy(list, arg);
}
#endif

int main(int argc, char **argv)
{
#ifdef _WIN32
    _setmode(PC_FILENO(stdin), _O_BINARY);
    _setmode(PC_FILENO(stdout), _O_BINARY);
    {   /* enable VT so the DOS theme colours render */
        HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
        DWORD mode = 0;
        if (h && GetConsoleMode(h, &mode))
            SetConsoleMode(h, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    }
    /* The banner's half-block glyphs are UTF-8; the legacy console
     * (PowerShell 5.1 / conhost) defaults to an OEM codepage and would
     * mangle them, so switch the console to UTF-8 for our run and
     * restore the original codepages on exit. */
    pc_saved_out_cp = GetConsoleOutputCP();
    pc_saved_in_cp = GetConsoleCP();
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
    atexit(pc_restore_cp);
#endif
    pandaco_theme theme = pandaco_theme_detect();
    int mode = 'z';           /* z, d or t */
    int level = 6, to_stdout = 0, json = 0, no_banner = 0, verbose = 0, force = 0;
    int end_opts = 0;

    /* Pass 1: parse options only (allocation-free for early exits) */
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (end_opts || a[0] != '-' || a[1] == '\0')
            continue;
        if (strcmp(a, "--") == 0) { end_opts = 1; continue; }
        if (a[1] == '-') {
            const char *name = a + 2;
            if (strcmp(name, "compress") == 0) mode = 'z';
            else if (strcmp(name, "decompress") == 0) mode = 'd';
            else if (strcmp(name, "test") == 0) mode = 't';
            else if (strcmp(name, "stdout") == 0) to_stdout = 1;
            else if (strcmp(name, "keep") == 0) { /* always kept */ }
            else if (strcmp(name, "force") == 0) force = 1;
            else if (strcmp(name, "verbose") == 0) verbose = 1;
            else if (strcmp(name, "quiet") == 0) verbose = 0;
            else if (strcmp(name, "json") == 0) json = 1;
            else if (strcmp(name, "no-banner") == 0) no_banner = 1;
            else if (strcmp(name, "help") == 0) { print_help(&theme); return 0; }
            else if (strcmp(name, "version") == 0) {
                printf("pandaco %s\n", PANDACO_VERSION); return 0;
            } else {
                const char *s = suggest(name);
                fprintf(stderr, "pandaco: unknown option '--%s'", name);
                if (s) fprintf(stderr, " (did you mean '--%s'?)", s);
                fprintf(stderr, "\nTry 'pandaco --help'.\n");
                return 2;
            }
            continue;
        }
        /* short option cluster */
        for (int j = 1; a[j]; j++) {
            char c = a[j];
            if (c >= '0' && c <= '9') { level = c - '0'; continue; }
            switch (c) {
                case 'z': mode = 'z'; break;
                case 'd': mode = 'd'; break;
                case 't': mode = 't'; break;
                case 'c': to_stdout = 1; break;
                case 'k': break;
                case 'f': force = 1; break;
                case 'v': verbose = 1; break;
                case 'q': verbose = 0; break;
                case 'h': print_help(&theme); return 0;
                case 'V': printf("pandaco %s\n", PANDACO_VERSION); return 0;
                default:
                    fprintf(stderr, "pandaco: unknown option '-%c'\nTry 'pandaco --help'.\n", c);
                    return 2;
            }
        }
    }

    const int out_tty = PC_ISATTY(PC_FILENO(stdout));
    if (argc == 1 && out_tty && PC_ISATTY(PC_FILENO(stdin))) {
        if (!no_banner) pandaco_print_logo(stdout);
        print_help(&theme);
        return 0;
    }
    /* Pass 2: collect positional file arguments (expanding wildcards on Windows) */
    FileList files = {0};
    end_opts = 0;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (end_opts || a[0] != '-' || a[1] == '\0') {
            if (filelist_add_arg(&files, a) != 0) {
                fprintf(stderr, "pandaco: out of memory\n");
                filelist_free(&files);
                return 1;
            }
            continue;
        }
        if (strcmp(a, "--") == 0) { end_opts = 1; continue; }
    }

    if (out_tty && !no_banner && files.len > 0 && !to_stdout && mode != 't')
        pandaco_print_logo(stdout);

    if (files.len == 0) {
        if (filelist_push_copy(&files, "-") != 0) {
            fprintf(stderr, "pandaco: out of memory\n");
            filelist_free(&files);
            return 1;
        }
    }

    int failures = 0;
    for (size_t fi = 0; fi < files.len; fi++) {
        const char *name = files.items[fi];
        const int use_stdin = strcmp(name, "-") == 0;
        FILE *in = stdin, *out = stdout;
        char out_name[1024]; out_name[0] = '\0';
        int size_known = 0; uint64_t in_size = 0;

        if (!use_stdin) {
            in = fopen(name, "rb");
            if (!in) { fprintf(stderr, "pandaco: %s: cannot open\n", name); failures++; continue; }
            if (mode == 'z') {
                if (fseek(in, 0, SEEK_END) == 0) {
                    long pos = ftell(in);
                    if (pos >= 0) { size_known = 1; in_size = (uint64_t)pos; }
                    fseek(in, 0, SEEK_SET);
                }
            }
        }
        if (mode != 't' && !to_stdout && !use_stdin) {
            if (mode == 'z') {
                snprintf(out_name, sizeof out_name, "%s.lzma", name);
            } else {
                size_t len = strlen(name);
                if (len > 5 && strcmp(name + len - 5, ".lzma") == 0)
                    snprintf(out_name, sizeof out_name, "%.*s", (int)(len - 5), name);
                else {
                    fprintf(stderr, "pandaco: %s: unknown suffix (expected .lzma); use -c\n", name);
                    fclose(in); failures++; continue;
                }
            }
            if (!force) {
                FILE *ex = fopen(out_name, "rb");
                if (ex) {
                    fclose(ex);
                    fprintf(stderr, "pandaco: %s: already exists (use --force to overwrite)\n", out_name);
                    fclose(in); failures++; continue;
                }
            }
            out = fopen(out_name, "wb");
            if (!out) { fprintf(stderr, "pandaco: %s: cannot create\n", out_name); fclose(in); failures++; continue; }
        }

        uint64_t ib = 0, ob = 0; int rc; int trailing = 0;
        if (mode == 'z') {
            rc = do_encode(in, out, &kPresets[level], size_known,
                           size_known ? in_size : 0, &ib, &ob);
        } else {
            rc = do_decode(in, mode == 't' ? NULL : out, &ib, &ob, &trailing);
        }
        if (!use_stdin) fclose(in);
        if (out_name[0]) fclose(out);
        if (rc != 0) {
            fprintf(stderr, "pandaco: %s: %s\n", name,
                    mode == 'z' ? "compression error"
                                : (trailing ? "trailing garbage after stream" : "data error"));
            if (out_name[0]) remove(out_name);
            failures++;
            continue;
        }
        if (json) {
            FILE *jf = to_stdout ? stderr : stdout;
            fprintf(jf, "{\"file\":\"");
            json_escape(jf, name);
            if (mode == 'z')
                fprintf(jf, "\",\"mode\":\"compress\",\"preset\":%d,\"in\":%llu,\"out\":%llu}\n",
                        level, (unsigned long long)ib, (unsigned long long)ob);
            else
                fprintf(jf, "\",\"mode\":\"%s\",\"in\":%llu,\"out\":%llu}\n",
                        mode == 'd' ? "decompress" : "test",
                        (unsigned long long)ib, (unsigned long long)ob);
        } else if (verbose) {
            fprintf(stderr, "%s: ok\n", name);
        }
    }
    filelist_free(&files);
    return failures ? 1 : 0;
}
