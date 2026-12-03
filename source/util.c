#include "util.h"
#include "platform.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

int g_lang = 1; /* predefinito: inglese */

void str_copy(char *dst, const char *src, size_t size)
{
    if (!size) return;
    if (!src) src = "";
    size_t n = strlen(src);
    if (n >= size) n = size - 1;
    /* non spezzare una sequenza UTF-8 a metà */
    while (n > 0 && n < strlen(src) && ((unsigned char)src[n] & 0xC0) == 0x80) n--;
    memcpy(dst, src, n);
    dst[n] = 0;
}

void str_cat(char *dst, const char *src, size_t size)
{
    size_t l = strlen(dst);
    if (l < size) str_copy(dst + l, src, size - l);
}

void str_printf(char *dst, size_t size, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(dst, size, fmt, ap);
    va_end(ap);
}

char *str_dup(const char *s)
{
    if (!s) s = "";
    size_t n = strlen(s);
    char *r = malloc(n + 1);
    if (r) memcpy(r, s, n + 1);
    return r;
}

char *str_ndup(const char *s, size_t n)
{
    char *r = malloc(n + 1);
    if (!r) return NULL;
    memcpy(r, s, n);
    r[n] = 0;
    return r;
}

int str_starts(const char *s, const char *prefix)
{
    return strncmp(s, prefix, strlen(prefix)) == 0;
}

int str_ends_ci(const char *s, const char *suffix)
{
    size_t a = strlen(s), b = strlen(suffix);
    if (b > a) return 0;
    return str_eq_ci(s + a - b, suffix);
}

int str_eq_ci(const char *a, const char *b)
{
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        a++; b++;
    }
    return *a == *b;
}

const char *str_find_ci(const char *hay, const char *needle)
{
    size_t n = strlen(needle);
    if (!n) return hay;
    for (; *hay; hay++) {
        size_t i = 0;
        while (i < n && hay[i] && tolower((unsigned char)hay[i]) == tolower((unsigned char)needle[i])) i++;
        if (i == n) return hay;
    }
    return NULL;
}

void str_trim(char *s)
{
    size_t n = strlen(s);
    while (n && isspace((unsigned char)s[n - 1])) s[--n] = 0;
    size_t i = 0;
    while (s[i] && isspace((unsigned char)s[i])) i++;
    if (i) memmove(s, s + i, n - i + 1);
}

void str_upper(char *s)
{
    for (; *s; s++) *s = toupper((unsigned char)*s);
}

int utf8_next(const char **pp)
{
    const unsigned char *p = (const unsigned char *)*pp;
    int c = *p;
    if (!c) return 0;
    if (c < 0x80) { *pp += 1; return c; }
    if ((c & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) {
        *pp += 2; return ((c & 0x1F) << 6) | (p[1] & 0x3F);
    }
    if ((c & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
        *pp += 3; return ((c & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F);
    }
    if ((c & 0xF8) == 0xF0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80 && (p[3] & 0xC0) == 0x80) {
        *pp += 4;
        return ((c & 0x07) << 18) | ((p[1] & 0x3F) << 12) | ((p[2] & 0x3F) << 6) | (p[3] & 0x3F);
    }
    *pp += 1; /* byte non valido: trattalo come Latin-1 */
    return c;
}

/* Lettera base per i caratteri latini accentati (U+00C0..U+00FF) */
static int fold_latin(int c)
{
    static const char map[] =
        "aaaaaaaceeeeiiii" /* C0-CF */
        "dnooooo ouuuuyts" /* D0-DF */
        "aaaaaaaceeeeiiii" /* E0-EF */
        "dnooooo ouuuuyty";/* F0-FF */
    if (c >= 0xC0 && c <= 0xFF) {
        char m = map[c - 0xC0];
        return m == ' ' ? 0 : m;
    }
    return c;
}

void search_normalize(const char *in, char *out, size_t size)
{
    size_t o = 0;
    int space = 0;
    const char *p = in ? in : "";
    int c;
    if (!size) return;
    while ((c = utf8_next(&p)) != 0) {
        if (c == 0xDF) { /* ß -> ss */
            if (space && o) { if (o + 1 < size) out[o++] = ' '; }
            space = 0;
            if (o + 2 < size) { out[o++] = 's'; out[o++] = 's'; }
            continue;
        }
        if (c >= 0xC0 && c <= 0xFF) c = fold_latin(c);
        if (c < 128 && c > 0 && isalnum(c)) {
            if (space && o) { if (o + 1 < size) out[o++] = ' '; }
            space = 0;
            if (o + 1 < size) out[o++] = (char)tolower(c);
        } else if (c >= 128) {
            /* altri alfabeti: conserva il carattere così com'è */
            char tmp[5]; int n = 0;
            if (c < 0x800) { tmp[n++] = 0xC0 | (c >> 6); tmp[n++] = 0x80 | (c & 0x3F); }
            else if (c < 0x10000) { tmp[n++] = 0xE0 | (c >> 12); tmp[n++] = 0x80 | ((c >> 6) & 0x3F); tmp[n++] = 0x80 | (c & 0x3F); }
            else { tmp[n++] = 0xF0 | (c >> 18); tmp[n++] = 0x80 | ((c >> 12) & 0x3F); tmp[n++] = 0x80 | ((c >> 6) & 0x3F); tmp[n++] = 0x80 | (c & 0x3F); }
            if (space && o) { if (o + 1 < size) out[o++] = ' '; }
            space = 0;
            if (o + n < size) { memcpy(out + o, tmp, n); o += n; }
        } else {
            space = 1;
        }
    }
    out[o] = 0;
}

void format_size(uint64_t b, char *out, size_t size)
{
    const double k = 1024.0;
    if (b < 1024) str_printf(out, size, "%u B", (unsigned)b);
    else if (b < 1024ULL * 1024) str_printf(out, size, "%.1f KB", b / k);
    else if (b < 1024ULL * 1024 * 1024) str_printf(out, size, "%.1f MB", b / (k * k));
    else str_printf(out, size, "%.2f GB", b / (k * k * k));
}

void format_speed(double bps, char *out, size_t size)
{
    char tmp[32];
    format_size((uint64_t)bps, tmp, sizeof(tmp));
    str_printf(out, size, "%s/s", tmp);
}

void format_eta(uint64_t s, char *out, size_t size)
{
    if (s >= 3600) str_printf(out, size, "%uh %02um", (unsigned)(s / 3600), (unsigned)((s / 60) % 60));
    else if (s >= 60) str_printf(out, size, "%um %02us", (unsigned)(s / 60), (unsigned)(s % 60));
    else str_printf(out, size, "%us", (unsigned)s);
}

void path_join(char *out, size_t size, const char *a, const char *b)
{
    size_t la = strlen(a);
    if (la && a[la - 1] == '/') str_printf(out, size, "%s%s", a, b);
    else str_printf(out, size, "%s/%s", a, b);
}

const char *path_basename(const char *path)
{
    const char *s = strrchr(path, '/');
    return s ? s + 1 : path;
}

void path_sanitize_name(char *name)
{
    for (char *p = name; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c < 32 || strchr("/\\:*?\"<>|", c)) *p = '_';
    }
    str_trim(name);
    if (!name[0] || !strcmp(name, ".") || !strcmp(name, "..")) strcpy(name, "download");
    size_t n = strlen(name);
    if (n > 200) name[200] = 0;
}

void url_decode(char *s)
{
    char *o = s;
    for (; *s; s++) {
        if (*s == '%' && isxdigit((unsigned char)s[1]) && isxdigit((unsigned char)s[2])) {
            char hex[3] = { s[1], s[2], 0 };
            *o++ = (char)strtol(hex, NULL, 16);
            s += 2;
        } else if (*s == '+') {
            *o++ = ' ';
        } else {
            *o++ = *s;
        }
    }
    *o = 0;
}

void url_encode(const char *in, char *out, size_t size)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t o = 0;
    for (; *in && o + 4 < size; in++) {
        unsigned char c = (unsigned char)*in;
        if (isalnum(c) || strchr("-_.~/", c)) out[o++] = c;
        else { out[o++] = '%'; out[o++] = hex[c >> 4]; out[o++] = hex[c & 15]; }
    }
    out[o] = 0;
}

void url_filename(const char *url, char *out, size_t size)
{
    char tmp[512];
    const char *start = url;
    const char *q = strpbrk(url, "?#");
    size_t n = q ? (size_t)(q - url) : strlen(url);
    const char *slash = NULL;
    for (size_t i = 0; i < n; i++) if (url[i] == '/') slash = url + i;
    if (slash) { n -= (size_t)(slash + 1 - start); start = slash + 1; }
    if (n >= sizeof(tmp)) n = sizeof(tmp) - 1;
    memcpy(tmp, start, n);
    tmp[n] = 0;
    url_decode(tmp);
    path_sanitize_name(tmp);
    str_copy(out, tmp, size);
}

char *file_read_all(const char *path, size_t *len, size_t max_len)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0 || (max_len && (size_t)n > max_len)) { fclose(f); return NULL; }
    char *buf = malloc((size_t)n + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t r = fread(buf, 1, (size_t)n, f);
    fclose(f);
    buf[r] = 0;
    if (len) *len = r;
    return buf;
}

int file_write_atomic(const char *path, const char *data, size_t len)
{
    char tmp[600];
    str_printf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return -1;
    size_t w = fwrite(data, 1, len, f);
    int ok = (w == len) && fflush(f) == 0;
    fclose(f);
    if (!ok) { plat_unlink(tmp); return -1; }
    plat_unlink(path);
    return plat_rename(tmp, path);
}

int file_copy(const char *from, const char *to, volatile int *cancel,
              void (*progress)(uint64_t, uint64_t, void *), void *ctx)
{
    const size_t chunk = 1024 * 1024;
    FILE *in = fopen(from, "rb");
    if (!in) return -1;
    FILE *out = fopen(to, "wb");
    if (!out) { fclose(in); return -2; }
    char *buf = malloc(chunk);
    if (!buf) { fclose(in); fclose(out); return -3; }
    int64_t total = plat_file_size(from);
    uint64_t done = 0;
    int rc = 0;
    for (;;) {
        if (cancel && *cancel) { rc = -4; break; }
        size_t r = fread(buf, 1, chunk, in);
        if (r == 0) { if (ferror(in)) rc = -1; break; }
        if (fwrite(buf, 1, r, out) != r) { rc = -2; break; }
        done += r;
        if (progress) progress(done, total > 0 ? (uint64_t)total : done, ctx);
    }
    free(buf);
    fclose(in);
    if (fclose(out) != 0 && rc == 0) rc = -2;
    if (rc != 0) plat_unlink(to);
    return rc;
}

typedef struct { char base[512]; char names[256][256]; int dirs[256]; int count; } rm_ctx_t;

static void rm_collect(const char *name, int is_dir, uint64_t size, void *c)
{
    rm_ctx_t *ctx = c;
    (void)size;
    if (!strcmp(name, ".") || !strcmp(name, "..") || ctx->count >= 256) return;
    str_copy(ctx->names[ctx->count], name, 256);
    ctx->dirs[ctx->count] = is_dir;
    ctx->count++;
}

int dir_remove_recursive(const char *path)
{
    if (!plat_is_dir(path)) return plat_unlink(path);
    for (int pass = 0; pass < 64; pass++) {
        rm_ctx_t *ctx = calloc(1, sizeof(rm_ctx_t));
        if (!ctx) return -1;
        plat_list_dir(path, rm_collect, ctx);
        int n = ctx->count;
        for (int i = 0; i < n; i++) {
            char sub[768];
            path_join(sub, sizeof(sub), path, ctx->names[i]);
            if (ctx->dirs[i]) dir_remove_recursive(sub);
            else plat_unlink(sub);
        }
        free(ctx);
        if (n < 256) break;
    }
    return plat_rmdir(path);
}

void sb_init(sbuf_t *b) { b->data = NULL; b->len = b->cap = 0; }
void sb_free(sbuf_t *b) { free(b->data); sb_init(b); }

void sb_addn(sbuf_t *b, const char *s, size_t n)
{
    if (b->len + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap * 2 : 256;
        while (cap < b->len + n + 1) cap *= 2;
        char *d = realloc(b->data, cap);
        if (!d) return;
        b->data = d;
        b->cap = cap;
    }
    memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = 0;
}

void sb_add(sbuf_t *b, const char *s) { sb_addn(b, s, strlen(s)); }

void sb_printf(sbuf_t *b, const char *fmt, ...)
{
    char tmp[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if ((size_t)n < sizeof(tmp)) { sb_addn(b, tmp, (size_t)n); return; }
    char *big = malloc((size_t)n + 1);
    if (!big) return;
    va_start(ap, fmt);
    vsnprintf(big, (size_t)n + 1, fmt, ap);
    va_end(ap);
    sb_addn(b, big, (size_t)n);
    free(big);
}

void sb_json_str(sbuf_t *b, const char *s)
{
    sb_add(b, "\"");
    for (s = s ? s : ""; *s; s++) {
        unsigned char c = (unsigned char)*s;
        switch (c) {
        case '"': sb_add(b, "\\\""); break;
        case '\\': sb_add(b, "\\\\"); break;
        case '\n': sb_add(b, "\\n"); break;
        case '\r': sb_add(b, "\\r"); break;
        case '\t': sb_add(b, "\\t"); break;
        default:
            if (c < 0x20) sb_printf(b, "\\u%04x", c);
            else sb_addn(b, (const char *)&c, 1);
        }
    }
    sb_add(b, "\"");
}

void sb_html(sbuf_t *b, const char *s)
{
    for (s = s ? s : ""; *s; s++) {
        switch (*s) {
        case '<': sb_add(b, "&lt;"); break;
        case '>': sb_add(b, "&gt;"); break;
        case '&': sb_add(b, "&amp;"); break;
        case '"': sb_add(b, "&quot;"); break;
        case '\'': sb_add(b, "&#39;"); break;
        default: sb_addn(b, s, 1);
        }
    }
}

static uint32_t rng_state = 0;

uint32_t rand_u32(void)
{
    if (!rng_state) rng_state = (uint32_t)(plat_ticks_ms() * 2654435761u) ^ 0x5EED1234u;
    /* xorshift32 */
    uint32_t x = rng_state;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    rng_state = x ? x : 0x1234567;
    return rng_state;
}

void random_token(char *out, int len)
{
    static const char alpha[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    for (int i = 0; i < len; i++) out[i] = alpha[rand_u32() % (sizeof(alpha) - 1)];
    out[len] = 0;
}
