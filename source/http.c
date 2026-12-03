#include "http.h"
#include "settings.h"
#include "platform.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#ifdef SSPI_PS3
#include <sys/types.h>
#include <sys/socket.h>
#else
#include <winsock2.h> /* build di test su PC */
#endif
#include <curl/curl.h>

#ifndef SSPI_VERSION
#define SSPI_VERSION "1.0.0"
#endif

#define USER_AGENT "SSPI-PS3/" SSPI_VERSION " (PlayStation 3)"
/* blocchi più piccoli = meno memoria sul PS3, stesso numero di connessioni */
#define CHUNK_SIZE (2u * 1024u * 1024u)
#define MAX_CONNS 8

void http_global_init(void)
{
    curl_global_init(CURL_GLOBAL_ALL);
}

/* Il buffer di ricezione TCP predefinito del PS3 è piccolo e limita molto la velocità:
 * lo si allarga su ogni nuova connessione. */
static int sockopt_cb(void *clientp, curl_socket_t fd, curlsocktype purpose)
{
    (void)clientp;
    if (purpose == CURLSOCKTYPE_IPCXN) {
        int sizes[] = { 1024 * 1024, 512 * 1024, 256 * 1024 };
        for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++)
            if (setsockopt(fd, SOL_SOCKET, SO_RCVBUF, (const char *)&sizes[i], sizeof(sizes[i])) == 0) break;
    }
    return CURL_SOCKOPT_OK;
}

static void apply_common(CURL *c, const char *url)
{
    char ca[512];
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_SOCKOPTFUNCTION, sockopt_cb);
    curl_easy_setopt(c, CURLOPT_TCP_KEEPALIVE, 1L);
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
    setvbuf(d.f, NULL, _IOFBF, 1024 * 1024);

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
    curl_easy_setopt(c, CURLOPT_BUFFERSIZE, 1024L * 1024L);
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


/* ======================================================================
 * Download a connessioni multiple
 * Il file viene diviso in blocchi da 4 MB scaricati in parallelo con richieste Range
 * sulla stessa connessione keep-alive; i blocchi vengono scritti su disco in ordine,
 * quindi il file parziale è sempre contiguo (ripresa = dimensione del file) e funziona
 * anche su chiavette FAT32, che non gestiscono file "con buchi".
 * ====================================================================== */

typedef struct {
    char eff[2048];
    uint64_t total;
    long status;
    int ranges, html, got_status;
    CURL *h;
    int aborted;
    volatile int *cancel;
    int canceled;
} probe_t;

static size_t probe_header(char *buf, size_t size, size_t nitems, void *ud)
{
    probe_t *p = ud;
    size_t n = size * nitems;
    char line[512];
    size_t l = n < sizeof(line) - 1 ? n : sizeof(line) - 1;
    memcpy(line, buf, l);
    line[l] = 0;
    if (!strncmp(line, "HTTP/", 5)) {
        /* nuova risposta (dopo un redirect): azzera */
        p->total = 0; p->ranges = 0; p->html = 0;
        p->status = strtol(strchr(line, ' ') ? strchr(line, ' ') + 1 : "0", NULL, 10);
    } else if (!strncasecmp(line, "Content-Range:", 14)) {
        const char *slash = strchr(line, '/');
        if (slash && slash[1] != '*') { p->total = strtoull(slash + 1, NULL, 10); p->ranges = 1; }
    } else if (!strncasecmp(line, "Content-Type:", 13)) {
        if (str_find_ci(line, "text/html")) p->html = 1;
    } else if (!strncasecmp(line, "Content-Length:", 15) && !p->ranges && p->status == 200) {
        p->total = strtoull(line + 15, NULL, 10);
    }
    return n;
}

static size_t probe_body(char *ptr, size_t size, size_t nmemb, void *ud)
{
    probe_t *p = ud;
    (void)ptr; (void)size; (void)nmemb;
    /* servono solo le intestazioni: chiudi subito (anche se il server manda più del byte richiesto) */
    p->aborted = 1;
    return 0;
}

/* l'analisi del collegamento non deve mai bloccare la coda: pausa, rimozione o
 * uscita dall'app interrompono subito anche questa richiesta */
static int probe_progress(void *ud, curl_off_t dltotal, curl_off_t dlnow, curl_off_t ultotal, curl_off_t ulnow)
{
    probe_t *p = ud;
    (void)dltotal; (void)dlnow; (void)ultotal; (void)ulnow;
    if (p->cancel && *p->cancel) { p->canceled = 1; return 1; }
    return 0;
}

static int probe_url(const char *url, probe_t *p, volatile int *cancel, char *err, size_t en)
{
    char errbuf[CURL_ERROR_SIZE] = { 0 };
    memset(p, 0, sizeof(*p));
    p->cancel = cancel;
    CURL *c = curl_easy_init();
    if (!c) { str_copy(err, "curl init", en); return HTTP_ERR_NETWORK; }
    apply_common(c, url);
    curl_easy_setopt(c, CURLOPT_ERRORBUFFER, errbuf);
    curl_easy_setopt(c, CURLOPT_RANGE, "0-0");
    curl_easy_setopt(c, CURLOPT_HEADERFUNCTION, probe_header);
    curl_easy_setopt(c, CURLOPT_HEADERDATA, p);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, probe_body);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, p);
    curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, probe_progress);
    curl_easy_setopt(c, CURLOPT_XFERINFODATA, p);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 25L);
    CURLcode rc = curl_easy_perform(c);
    long status = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
    char *eff = NULL;
    curl_easy_getinfo(c, CURLINFO_EFFECTIVE_URL, &eff);
    str_copy(p->eff, eff && eff[0] ? eff : url, sizeof(p->eff));
    curl_easy_cleanup(c);
    p->status = status;
    if (p->canceled || (cancel && *cancel)) return HTTP_ERR_CANCELED;
    if (p->aborted || (rc == CURLE_OK && status < 400)) return HTTP_OK;
    describe_error(rc, status, errbuf, err, en);
    return status >= 400 ? HTTP_ERR_STATUS : HTTP_ERR_NETWORK;
}

enum { SL_FREE, SL_BUSY, SL_READY, SL_RETRY };

typedef struct {
    int state;
    uint64_t index;
    char *buf;
    size_t len, expect;
    int retries;
    uint64_t retry_at;
} slot_t;

typedef struct {
    CURL *h;
    slot_t *slot;
    int busy;
    long status;
    int bad;   /* risposta non valida (niente Range) */
    int full;  /* blocco completo: il server mandava più del richiesto, trasferimento chiuso */
    char errbuf[CURL_ERROR_SIZE];
} conn_t;

static size_t chunk_write(char *ptr, size_t size, size_t nmemb, void *ud)
{
    conn_t *c = ud;
    slot_t *s = c->slot;
    size_t n = size * nmemb;
    if (!c->status) {
        curl_easy_getinfo(c->h, CURLINFO_RESPONSE_CODE, &c->status);
        if (c->status != 206) { c->bad = 1; return 0; }
    }
    if (s->len + n > s->expect) {
        /* alcuni server ignorano la fine del Range: si tiene solo il richiesto */
        size_t take = s->expect - s->len;
        memcpy(s->buf + s->len, ptr, take);
        s->len += take;
        c->full = 1;
        return 0;
    }
    memcpy(s->buf + s->len, ptr, n);
    s->len += n;
    return n;
}

static void conn_setup(conn_t *c, const char *url)
{
    curl_easy_reset(c->h);
    apply_common(c->h, url);
    curl_easy_setopt(c->h, CURLOPT_ERRORBUFFER, c->errbuf);
    curl_easy_setopt(c->h, CURLOPT_WRITEFUNCTION, chunk_write);
    curl_easy_setopt(c->h, CURLOPT_WRITEDATA, c);
    curl_easy_setopt(c->h, CURLOPT_BUFFERSIZE, 1024L * 1024L);
    curl_easy_setopt(c->h, CURLOPT_LOW_SPEED_TIME, 45L);
}

int http_download_parallel(const char *url, const char *dest, uint64_t resume_from, int conns,
                           const http_opts_t *o, uint64_t *total_out, char *err, size_t en)
{
    probe_t pr;
    int rc = probe_url(url, &pr, o ? o->cancel : NULL, err, en);
    if (rc != HTTP_OK) return rc;
    if (pr.html && o && o->reject_html) {
        str_copy(err, L("Il link apre una pagina web, non un file. Serve un link diretto al .pkg o all'archivio.",
                        "The link opens a web page, not a file. A direct link to the .pkg or archive is needed."), en);
        return HTTP_ERR_HTML;
    }
    if (!pr.ranges || pr.total == 0) return HTTP_ERR_NORANGE;
    uint64_t total = pr.total;
    if (total_out) *total_out = total;
    if (resume_from > total) resume_from = 0; /* file parziale incoerente: si ricomincia */
    if (resume_from == total) return HTTP_OK;
    uint64_t remaining = total - resume_from;
    if (remaining < 1ULL * CHUNK_SIZE) return HTTP_ERR_NORANGE; /* file piccolo: basta una connessione */

    conns = CLAMP(conns, 2, MAX_CONNS);
    uint64_t nchunks = (remaining + CHUNK_SIZE - 1) / CHUNK_SIZE;
    int nslots = conns + 2;
    slot_t slots[MAX_CONNS + 2];
    conn_t cn[MAX_CONNS];
    memset(slots, 0, sizeof(slots));
    memset(cn, 0, sizeof(cn));

    FILE *f = fopen(dest, resume_from ? "ab" : "wb");
    if (!f) { str_copy(err, L("Impossibile creare il file di destinazione.", "Could not create the destination file."), en); return HTTP_ERR_FILE; }
    setvbuf(f, NULL, _IOFBF, 1024 * 1024);

    CURLM *m = curl_multi_init();
    curl_multi_setopt(m, CURLMOPT_MAXCONNECTS, (long)(conns + 2));
    for (int i = 0; i < conns; i++) cn[i].h = curl_easy_init();

    uint64_t next_assign = 0, next_write = 0, written = resume_from;
    int result = HTTP_OK, reprobed = 0;
    char url_now[2048];
    str_copy(url_now, pr.eff, sizeof(url_now));

    while (next_write < nchunks) {
        if (o && o->cancel && *o->cancel) { result = HTTP_ERR_CANCELED; str_copy(err, L("Interrotto", "Interrupted"), en); break; }
        uint64_t now = plat_ticks_ms();

        /* assegna blocchi alle connessioni libere: prima i tentativi falliti, poi i nuovi */
        for (int i = 0; i < conns; i++) {
            if (cn[i].busy || !cn[i].h) continue;
            slot_t *s = NULL;
            for (int k = 0; k < nslots; k++)
                if (slots[k].state == SL_RETRY && now >= slots[k].retry_at) { s = &slots[k]; break; }
            if (!s && next_assign < nchunks && next_assign < next_write + (uint64_t)nslots) {
                for (int k = 0; k < nslots; k++) if (slots[k].state == SL_FREE) { s = &slots[k]; break; }
                if (s) {
                    s->index = next_assign++;
                    s->retries = 0;
                    uint64_t start = resume_from + s->index * CHUNK_SIZE;
                    uint64_t end = MIN(start + CHUNK_SIZE, total);
                    s->expect = (size_t)(end - start);
                }
            }
            if (!s) break;
            if (!s->buf) s->buf = malloc(CHUNK_SIZE);
            if (!s->buf) { result = HTTP_ERR_FILE; str_copy(err, L("Memoria insufficiente", "Out of memory"), en); break; }
            s->len = 0;
            s->state = SL_BUSY;
            uint64_t start = resume_from + s->index * CHUNK_SIZE;
            char range[64];
            snprintf(range, sizeof(range), "%llu-%llu", (unsigned long long)start, (unsigned long long)(start + s->expect - 1));
            conn_setup(&cn[i], url_now);
            curl_easy_setopt(cn[i].h, CURLOPT_RANGE, range);
            cn[i].slot = s;
            cn[i].status = 0;
            cn[i].bad = 0;
            cn[i].full = 0;
            cn[i].errbuf[0] = 0;
            cn[i].busy = 1;
            curl_multi_add_handle(m, cn[i].h);
        }
        if (result != HTTP_OK) break;

        int running = 0, numfds = 0;
        curl_multi_perform(m, &running);
        curl_multi_wait(m, NULL, 0, 100, &numfds);
        curl_multi_perform(m, &running);

        CURLMsg *msg;
        int q;
        while ((msg = curl_multi_info_read(m, &q)) != NULL) {
            if (msg->msg != CURLMSG_DONE) continue;
            conn_t *c = NULL;
            for (int i = 0; i < conns; i++) if (cn[i].h == msg->easy_handle) c = &cn[i];
            if (!c) continue;
            CURLcode cr = msg->data.result;
            long st = 0;
            curl_easy_getinfo(c->h, CURLINFO_RESPONSE_CODE, &st);
            curl_multi_remove_handle(m, c->h);
            c->busy = 0;
            slot_t *s = c->slot;
            c->slot = NULL;
            if (st == 200) {
                /* il server ha smesso di rispettare Range: si passa a una connessione sola */
                result = HTTP_ERR_NORANGE;
                break;
            }
            if ((cr == CURLE_OK || c->full) && st == 206 && !c->bad && s->len == s->expect) {
                s->state = SL_READY;
                continue;
            }
            /* link scaduto (CDN con URL firmati): rinnova una volta */
            if ((st == 403 || st == 410) && !reprobed) {
                probe_t p2;
                char e2[128];
                if (probe_url(url, &p2, o ? o->cancel : NULL, e2, sizeof(e2)) == HTTP_OK && p2.ranges)
                    str_copy(url_now, p2.eff, sizeof(url_now));
                reprobed = 1;
            }
            if (++s->retries > 7) {
                describe_error(cr, st, c->errbuf, err, en);
                result = st >= 400 ? HTTP_ERR_STATUS : HTTP_ERR_NETWORK;
                break;
            }
            s->len = 0;
            s->state = SL_RETRY;
            s->retry_at = plat_ticks_ms() + 1000ULL * (uint64_t)s->retries;
        }
        if (result != HTTP_OK) break;

        /* scrivi in ordine i blocchi completati */
        for (;;) {
            slot_t *s = NULL;
            for (int k = 0; k < nslots; k++)
                if (slots[k].state == SL_READY && slots[k].index == next_write) { s = &slots[k]; break; }
            if (!s) break;
            if (fwrite(s->buf, 1, s->len, f) != s->len) {
                result = HTTP_ERR_FILE;
                str_copy(err, L("Errore di scrittura su disco (spazio esaurito?).", "Disk write error (out of space?)."), en);
                break;
            }
            written += s->len;
            s->state = SL_FREE;
            next_write++;
        }
        if (result != HTTP_OK) break;

        if (o && o->progress) {
            uint64_t inflight = 0;
            for (int k = 0; k < nslots; k++) if (slots[k].state == SL_BUSY || slots[k].state == SL_READY) inflight += slots[k].len;
            o->progress(written + inflight, total, o->ctx);
        }
    }

    for (int i = 0; i < conns; i++) {
        if (!cn[i].h) continue;
        if (cn[i].busy) curl_multi_remove_handle(m, cn[i].h);
        curl_easy_cleanup(cn[i].h);
    }
    curl_multi_cleanup(m);
    /* pausa, uscita o errore: salva quanto è già arrivato in ordine, compreso l'inizio del blocco
     * in testa, così alla ripresa si riparte da lì invece di riscaricarlo */
    if (result != HTTP_OK && result != HTTP_ERR_FILE) {
        for (;;) {
            slot_t *sl = NULL;
            for (int k = 0; k < nslots; k++)
                if (slots[k].state != SL_FREE && slots[k].index == next_write && slots[k].len > 0) { sl = &slots[k]; break; }
            if (!sl || fwrite(sl->buf, 1, sl->len, f) != sl->len) break;
            int complete = sl->len == sl->expect;
            sl->state = SL_FREE;
            next_write++;
            if (!complete) break;
        }
    }
    for (int k = 0; k < nslots; k++) free(slots[k].buf);
    if (fclose(f) != 0 && result == HTTP_OK) {
        result = HTTP_ERR_FILE;
        str_copy(err, L("Errore di scrittura su disco (spazio esaurito?).", "Disk write error (out of space?)."), en);
    }
    return result;
}

int http_download_auto(const char *url, const char *dest, uint64_t resume_from, int conns, const http_opts_t *o,
                       uint64_t *total, char *err, size_t err_size)
{
    if (conns > 1) {
        int rc = http_download_parallel(url, dest, resume_from, conns, o, total, err, err_size);
        if (rc == HTTP_OK || rc == HTTP_ERR_CANCELED) return rc;
        /* HTML (link a una pagina) e errori del server (403/404/410) sarebbero
         * identici con una sola connessione: si riporta subito l'errore. */
        if (rc == HTTP_ERR_HTML || rc == HTTP_ERR_STATUS) return rc;
        /* Qualunque altro problema del percorso a più connessioni (server, rete,
         * memoria): il file parziale resta contiguo, quindi il download riparte
         * da lì con una sola connessione invece di fermarsi. */
        if (o && o->cancel && *o->cancel) return HTTP_ERR_CANCELED;
        int64_t have = plat_file_size(dest);
        uint64_t done = have > 0 ? (uint64_t)have : 0;
        if (rc == HTTP_ERR_FILE && done == 0) return rc;   /* disco o memoria: inutile riprovare */
        char err2[256];
        err2[0] = 0;
        int rc2 = http_download(url, dest, done, o, total, err2, sizeof(err2));
        if (rc2 != HTTP_ERR_CANCELED && err2[0]) str_copy(err, err2, err_size);
        return rc2;
    }
    return http_download(url, dest, resume_from, o, total, err, err_size);
}
