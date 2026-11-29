#include "http.h"
#include "settings.h"
#include "platform.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <curl/curl.h>

#define USER_AGENT "SSPI-PS3/" SSPI_VERSION " (PlayStation 3)"

void http_global_init(void)
{
    curl_global_init(CURL_GLOBAL_ALL);
}

static void apply_common(CURL *c, const char *url)
{
    char ca[512];
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_USERAGENT, USER_AGENT);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_MAXREDIRS, 10L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 20L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 90L);
    curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "identity");
    if (g_settings.verify_tls) {
        path_join(ca, sizeof(ca), plat_app_dir(), "cacert.pem");
        curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 1L);
        curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 2L);
        if (plat_exists(ca)) curl_easy_setopt(c, CURLOPT_CAINFO, ca);
    } else {
        curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 0L);
    }
}

static void describe_error(CURLcode rc, long status, const char *errbuf, char *err, size_t n)
{
    if (rc == CURLE_SSL_CACERT || rc == CURLE_PEER_FAILED_VERIFICATION || rc == CURLE_SSL_CACERT_BADFILE) {
        str_printf(err, n, "%s", L("Certificato HTTPS non verificabile. Puoi disattivare la verifica in Impostazioni.",
                                   "HTTPS certificate could not be verified. You can turn verification off in Settings."));
    } else if (rc == CURLE_SSL_CONNECT_ERROR) {
        str_printf(err, n, "%s (%s)", L("Connessione sicura non riuscita", "Secure connection failed"), errbuf[0] ? errbuf : "TLS");
    } else if (rc == CURLE_COULDNT_RESOLVE_HOST) {
        str_printf(err, n, "%s", L("Server non trovato (DNS). Controlla la connessione.", "Server not found (DNS). Check the connection."));
    } else if (rc == CURLE_COULDNT_CONNECT) {
        str_printf(err, n, "%s", L("Impossibile connettersi al server.", "Could not connect to the server."));
    } else if (rc == CURLE_OPERATION_TIMEDOUT) {
        str_printf(err, n, "%s", L("Tempo scaduto: il server non risponde.", "Timed out: the server is not responding."));
    } else if (rc == CURLE_WRITE_ERROR) {
        str_printf(err, n, "%s", L("Errore di scrittura su disco (spazio esaurito?).", "Disk write error (out of space?)."));
    } else if (status >= 400) {
        str_printf(err, n, "%s %ld", L("Il server ha risposto con errore HTTP", "The server answered with HTTP error"), status);
    } else {
        str_printf(err, n, "%s (%d)", errbuf[0] ? errbuf : curl_easy_strerror(rc), (int)rc);
    }
}

typedef struct {
    CURL *curl;
    FILE *f;
    const char *dest;
    uint64_t resume_from;
    uint64_t written;
    const http_opts_t *o;
    int checked;
    int fail; /* motivo di interruzione */
    long status;
} dl_ctx_t;

static size_t dl_write(char *ptr, size_t size, size_t nmemb, void *ud)
{
    dl_ctx_t *d = ud;
    size_t n = size * nmemb;
    if (!d->checked) {
        d->checked = 1;
        curl_easy_getinfo(d->curl, CURLINFO_RESPONSE_CODE, &d->status);
        if (d->status >= 400) { d->fail = HTTP_ERR_STATUS; return 0; }
        if (d->o && d->o->reject_html) {
            char *ct = NULL;
            curl_easy_getinfo(d->curl, CURLINFO_CONTENT_TYPE, &ct);
            if (ct && str_find_ci(ct, "text/html")) { d->fail = HTTP_ERR_HTML; return 0; }
        }
        if (d->resume_from > 0 && d->status == 200) {
            /* il server ignora Range: si ricomincia da zero */
            fclose(d->f);
            d->f = fopen(d->dest, "wb");
            d->resume_from = 0;
            if (!d->f) { d->fail = HTTP_ERR_FILE; return 0; }
            setvbuf(d->f, NULL, _IOFBF, 512 * 1024);
        }
    }
    if (fwrite(ptr, 1, n, d->f) != n) { d->fail = HTTP_ERR_FILE; return 0; }
    d->written += n;
    return n;
}

static int dl_progress(void *ud, curl_off_t dltotal, curl_off_t dlnow, curl_off_t ultotal, curl_off_t ulnow)
{
    dl_ctx_t *d = ud;
    (void)ultotal; (void)ulnow;
    if (d->o && d->o->cancel && *d->o->cancel) { d->fail = HTTP_ERR_CANCELED; return 1; }
    if (d->o && d->o->progress) {
        uint64_t total = dltotal > 0 ? (uint64_t)dltotal + d->resume_from : 0;
        d->o->progress(d->resume_from + (uint64_t)dlnow, total, d->o->ctx);
    }
    return 0;
}

int http_download(const char *url, const char *dest, uint64_t resume_from, const http_opts_t *o,
                  uint64_t *total, char *err, size_t err_size)
{
    char errbuf[CURL_ERROR_SIZE] = { 0 };
    dl_ctx_t d;
    memset(&d, 0, sizeof(d));
    d.dest = dest;
    d.resume_from = resume_from;
    d.o = o;
    d.f = fopen(dest, resume_from > 0 ? "ab" : "wb");
    if (!d.f) { str_copy(err, L("Impossibile creare il file di destinazione.", "Could not create the destination file."), err_size); return HTTP_ERR_FILE; }
    setvbuf(d.f, NULL, _IOFBF, 512 * 1024);

    CURL *c = curl_easy_init();
    if (!c) { fclose(d.f); str_copy(err, "curl init", err_size); return HTTP_ERR_NETWORK; }
    d.curl = c;
    apply_common(c, url);
    curl_easy_setopt(c, CURLOPT_ERRORBUFFER, errbuf);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, dl_write);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &d);
    curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, dl_progress);
    curl_easy_setopt(c, CURLOPT_XFERINFODATA, &d);
    curl_easy_setopt(c, CURLOPT_BUFFERSIZE, 256L * 1024L);
    if (resume_from > 0) curl_easy_setopt(c, CURLOPT_RESUME_FROM_LARGE, (curl_off_t)resume_from);

    CURLcode rc = curl_easy_perform(c);
    long status = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
    curl_off_t cl = -1;
    curl_easy_getinfo(c, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &cl);
    curl_easy_cleanup(c);
    int close_err = d.f ? fclose(d.f) : 0;

    if (total) *total = cl > 0 ? (uint64_t)cl + d.resume_from : d.resume_from + d.written;

    if (status == 416 && resume_from > 0) {
        /* niente da scaricare: il file è già completo */
        if (total) *total = resume_from;
        return HTTP_OK;
    }
    if (d.fail == HTTP_ERR_CANCELED) { str_copy(err, L("Interrotto", "Interrupted"), err_size); return HTTP_ERR_CANCELED; }
    if (d.fail == HTTP_ERR_HTML) {
        str_copy(err, L("Il link apre una pagina web, non un file. Serve un link diretto al .pkg o all'archivio.",
                        "The link opens a web page, not a file. A direct link to the .pkg or archive is needed."), err_size);
        return HTTP_ERR_HTML;
    }
    if (d.fail == HTTP_ERR_FILE || close_err) {
        str_copy(err, L("Errore di scrittura su disco (spazio esaurito?).", "Disk write error (out of space?)."), err_size);
        return HTTP_ERR_FILE;
    }
    if (rc != CURLE_OK || status >= 400) {
        describe_error(rc, status, errbuf, err, err_size);
        if (rc == CURLE_SSL_CACERT || rc == CURLE_PEER_FAILED_VERIFICATION) return HTTP_ERR_TLS;
        return status >= 400 ? HTTP_ERR_STATUS : HTTP_ERR_NETWORK;
    }
    return HTTP_OK;
}

typedef struct { sbuf_t b; size_t max; int too_big; } mem_ctx_t;

static size_t mem_write(char *ptr, size_t size, size_t nmemb, void *ud)
{
    mem_ctx_t *m = ud;
    size_t n = size * nmemb;
    if (m->b.len + n > m->max) { m->too_big = 1; return 0; }
    sb_addn(&m->b, ptr, n);
    return n;
}

int http_get(const char *url, char **out, size_t *out_len, size_t max_len, int timeout_s, char *err, size_t err_size)
{
    char errbuf[CURL_ERROR_SIZE] = { 0 };
    mem_ctx_t m;
    sb_init(&m.b);
    m.max = max_len;
    m.too_big = 0;
    *out = NULL;
    if (out_len) *out_len = 0;
    CURL *c = curl_easy_init();
    if (!c) { str_copy(err, "curl init", err_size); return HTTP_ERR_NETWORK; }
    apply_common(c, url);
    curl_easy_setopt(c, CURLOPT_ERRORBUFFER, errbuf);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, mem_write);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &m);
    if (timeout_s > 0) {
        curl_easy_setopt(c, CURLOPT_TIMEOUT, (long)timeout_s);
        curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, (long)MIN(timeout_s, 20));
    }
    CURLcode rc = curl_easy_perform(c);
    long status = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
    curl_easy_cleanup(c);
    if (m.too_big) {
        sb_free(&m.b);
        str_copy(err, L("Risposta troppo grande.", "Response too large."), err_size);
        return HTTP_ERR_TOO_BIG;
    }
    if (rc != CURLE_OK || status >= 400) {
        sb_free(&m.b);
        describe_error(rc, status, errbuf, err, err_size);
        return status >= 400 ? HTTP_ERR_STATUS : HTTP_ERR_NETWORK;
    }
    if (!m.b.data) sb_add(&m.b, "");
    *out = m.b.data;
    if (out_len) *out_len = m.b.len;
    return HTTP_OK;
}
