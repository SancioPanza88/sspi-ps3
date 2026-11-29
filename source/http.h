/* Client HTTP(S) basato su libcurl (polarssl su PS3). */
#ifndef SSPI_HTTP_H
#define SSPI_HTTP_H

#include <stdint.h>
#include <stddef.h>

typedef void (*http_progress_cb)(uint64_t done, uint64_t total, void *ctx);

typedef struct {
    volatile int *cancel;        /* se diventa != 0 il trasferimento si interrompe */
    http_progress_cb progress;
    void *ctx;
    int reject_html;             /* errore se il server risponde con una pagina HTML */
} http_opts_t;

enum {
    HTTP_OK = 0,
    HTTP_ERR_NETWORK = -1,
    HTTP_ERR_STATUS = -2,
    HTTP_ERR_CANCELED = -3,
    HTTP_ERR_FILE = -4,
    HTTP_ERR_HTML = -5,
    HTTP_ERR_TLS = -6,
    HTTP_ERR_TOO_BIG = -7,
    HTTP_ERR_NORANGE = -8,
};

void http_global_init(void);
/* Scarica url in dest; se resume_from > 0 riprende con Range. *total riceve la dimensione completa. */
int http_download(const char *url, const char *dest, uint64_t resume_from, const http_opts_t *o,
                  uint64_t *total, char *err, size_t err_size);
/* Download a connessioni multiple (blocchi da 4 MB in parallelo, scritti in ordine).
 * HTTP_ERR_NORANGE: il server non supporta Range o il file è piccolo -> usare http_download. */
int http_download_parallel(const char *url, const char *dest, uint64_t resume_from, int conns,
                           const http_opts_t *o, uint64_t *total, char *err, size_t err_size);
/* Usa più connessioni quando possibile, altrimenti una sola */
int http_download_auto(const char *url, const char *dest, uint64_t resume_from, int conns,
                       const http_opts_t *o, uint64_t *total, char *err, size_t err_size);
/* Scarica in memoria (max_len byte al massimo). Il buffer va liberato con free(). */
int http_get(const char *url, char **out, size_t *out_len, size_t max_len, int timeout_s,
             char *err, size_t err_size);

#endif
