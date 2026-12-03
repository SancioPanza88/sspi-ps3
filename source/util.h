#ifndef SSPI_UTIL_H
#define SSPI_UTIL_H

#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>

#include "i18n.h"

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define CLAMP(v, lo, hi) ((v) < (lo) ? (lo) : (v) > (hi) ? (hi) : (v))

/* Lingua dell'interfaccia: 0 italiano, 1 inglese, 2 spagnolo, 3 portoghese, 4 russo, 5 francese */
extern int g_lang;
#define L(it, en) loc_lookup(g_lang, (it), (en))

void str_copy(char *dst, const char *src, size_t size);
void str_cat(char *dst, const char *src, size_t size);
void str_printf(char *dst, size_t size, const char *fmt, ...);
char *str_dup(const char *s);
char *str_ndup(const char *s, size_t n);
int str_starts(const char *s, const char *prefix);
int str_ends_ci(const char *s, const char *suffix);
int str_eq_ci(const char *a, const char *b);
const char *str_find_ci(const char *hay, const char *needle);
void str_trim(char *s);
void str_upper(char *s);

/* Testo normalizzato per la ricerca: minuscolo, senza accenti, solo lettere/cifre separate da spazi */
void search_normalize(const char *in, char *out, size_t size);

/* UTF-8 */
int utf8_next(const char **p); /* restituisce il code point o 0 a fine stringa */

void format_size(uint64_t bytes, char *out, size_t size);
void format_speed(double bps, char *out, size_t size);
void format_eta(uint64_t seconds, char *out, size_t size);

/* Percorsi */
void path_join(char *out, size_t size, const char *a, const char *b);
const char *path_basename(const char *path);
void path_sanitize_name(char *name); /* rende sicuro un nome file */
void url_filename(const char *url, char *out, size_t size);
void url_decode(char *s);
void url_encode(const char *in, char *out, size_t size);

/* File */
char *file_read_all(const char *path, size_t *len, size_t max_len);
int file_write_atomic(const char *path, const char *data, size_t len);
int file_copy(const char *from, const char *to, volatile int *cancel,
              void (*progress)(uint64_t done, uint64_t total, void *ctx), void *ctx);
int dir_remove_recursive(const char *path);

/* Buffer dinamico per costruire testo */
typedef struct { char *data; size_t len, cap; } sbuf_t;
void sb_init(sbuf_t *b);
void sb_free(sbuf_t *b);
void sb_add(sbuf_t *b, const char *s);
void sb_addn(sbuf_t *b, const char *s, size_t n);
void sb_printf(sbuf_t *b, const char *fmt, ...);
void sb_json_str(sbuf_t *b, const char *s); /* stringa JSON con virgolette ed escape */
void sb_html(sbuf_t *b, const char *s);     /* testo con escape HTML */

uint32_t rand_u32(void);
void random_token(char *out, int len);

#endif
