/* Copertine: thread in background che scarica la JPEG del titolo, la decodifica
 * (jpgd) e la tiene pronta per il disegno. Il risultato viene salvato anche su
 * disco (userdata/covers/<ID>.cov) così alla riapertura compare subito.
 * L'interfaccia non aspetta mai la rete: chiede la copertina e continua a
 * disegnare; quando è pronta il prossimo fotogramma la mostra. */
#include "cover.h"
#include "http.h"
#include "jpeg_loader.h"
#include "platform.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COVER_SLOTS 3
#define COVER_MAX_BYTES (4 * 1024 * 1024)
#define COVER_MAX_CACHE (4 * 1024 * 1024)

enum { CS_NONE, CS_LOADING, CS_READY, CS_ERROR };

typedef struct {
    char magic[4];
    uint16_t w, h;
} cover_header_t;

static plat_mutex_t lock;
static image_t slots[COVER_SLOTS];
static int refs[COVER_SLOTS];
static int active = -1;
static int state = CS_NONE;
static int ui_slot = -1;
static unsigned want_gen;
static int pending;
static char req_id[24], req_url[600];
static char active_id[24], active_url[600];
static volatile int quit;
static volatile int worker_done = 1;

static void cache_dir(char *out, size_t n)
{
    path_join(out, n, plat_data_dir(), "covers");
}

/* L'ID arriva dal catalogo: solo lettere, cifre, '-' e '_' finiscono nel nome file. */
static void sanitize_id(const char *in, char *out, size_t n)
{
    size_t j = 0;
    for (size_t i = 0; in && in[i] && j + 1 < n; i++) {
        char c = in[i];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_')
            out[j++] = c;
        else if (c == '/' || c == '\\')
            break;
    }
    out[j] = 0;
    if (!out[0]) str_copy(out, "cover", n);
}

static void cache_path(const char *id, char *out, size_t n)
{
    char dir[600], name[80];
    cache_dir(dir, sizeof(dir));
    sanitize_id(id, name, sizeof(name));
    str_cat(name, ".cov", sizeof(name));
    path_join(out, n, dir, name);
}

static uint32_t *load_cache(const char *id, int *w, int *h)
{
    char p[700];
    cache_path(id, p, sizeof(p));
    size_t len = 0;
    char *data = file_read_all(p, &len, COVER_MAX_CACHE);
    if (!data) return NULL;
    if (len < sizeof(cover_header_t)) { free(data); return NULL; }
    cover_header_t hd;
    memcpy(&hd, data, sizeof(hd));
    if (memcmp(hd.magic, "SSCV", 4) != 0 || hd.w == 0 || hd.h == 0 || hd.w > 1024 || hd.h > 1024) {
        free(data);
        return NULL;
    }
    size_t need = sizeof(hd) + (size_t)hd.w * hd.h * 4;
    if (len != need) { free(data); plat_unlink(p); return NULL; }
    uint32_t *pix = malloc((size_t)hd.w * hd.h * 4);
    if (!pix) { free(data); return NULL; }
    memcpy(pix, data + sizeof(hd), (size_t)hd.w * hd.h * 4);
    free(data);
    *w = hd.w;
    *h = hd.h;
    return pix;
}

static void save_cache(const char *id, int w, int h, const uint32_t *pix)
{
    if (w <= 0 || h <= 0) return;
    char p[700];
    cache_path(id, p, sizeof(p));
    cover_header_t hd;
    memcpy(hd.magic, "SSCV", 4);
    hd.w = (uint16_t)w;
    hd.h = (uint16_t)h;
    size_t len = sizeof(hd) + (size_t)w * h * 4;
    char *data = malloc(len);
    if (!data) return;
    memcpy(data, &hd, sizeof(hd));
    memcpy(data + sizeof(hd), pix, (size_t)w * h * 4);
    file_write_atomic(p, data, len);
    free(data);
}

/* Pubblica l'immagine nella copertina attiva. Se pix == NULL segnala l'errore. */
static void publish(unsigned gen, uint32_t *pix, int w, int h, const char *id)
{
    if (!pix) {
        plat_mutex_lock(&lock);
        if (gen == want_gen && !quit) state = CS_ERROR;
        plat_mutex_unlock(&lock);
        return;
    }
    int idx = -1;
    for (int tries = 0; tries < 12 && idx < 0; tries++) {
        plat_mutex_lock(&lock);
        if (gen != want_gen || quit) {
            plat_mutex_unlock(&lock);
            free(pix);
            return;
        }
        for (int i = 0; i < COVER_SLOTS; i++)
            if (i != active && refs[i] == 0) { idx = i; break; }
        if (idx < 0) { plat_mutex_unlock(&lock); plat_sleep_ms(20); }
    }
    if (idx < 0) {
        plat_mutex_lock(&lock);
        if (gen == want_gen && !quit) state = CS_ERROR;
        plat_mutex_unlock(&lock);
        free(pix);
        return;
    }
    free((void *)slots[idx].argb);
    slots[idx].argb = pix;
    slots[idx].w = w;
    slots[idx].h = h;
    refs[idx] = 0;
    active = idx;
    state = CS_READY;
    str_copy(active_id, id, sizeof(active_id));
    str_copy(active_url, req_url, sizeof(active_url));
    plat_mutex_unlock(&lock);
}

static void worker(void *arg)
{
    (void)arg;
    while (!quit) {
        char id[24], url[600];
        unsigned gen;
        plat_mutex_lock(&lock);
        if (!pending || quit) { plat_mutex_unlock(&lock); plat_sleep_ms(40); continue; }
        pending = 0;
        gen = want_gen;
        str_copy(id, req_id, sizeof(id));
        str_copy(url, req_url, sizeof(url));
        plat_mutex_unlock(&lock);

        if (!id[0] || !url[0] || (!str_starts(url, "http://") && !str_starts(url, "https://"))) {
            publish(gen, NULL, 0, 0, id);
            continue;
        }

        int w = 0, h = 0;
        uint32_t *pix = load_cache(id, &w, &h);
        if (pix) { publish(gen, pix, w, h, id); continue; }

        char *mem = NULL;
        size_t len = 0;
        char err[160];
        int rc = http_get(url, &mem, &len, COVER_MAX_BYTES, 20, err, sizeof(err));
        if (rc != HTTP_OK || !mem) { free(mem); publish(gen, NULL, 0, 0, id); continue; }
        unsigned char *rgba = sspi_jpeg_decode((const unsigned char *)mem, (int)len, &w, &h);
        free(mem);
        if (!rgba || w <= 0 || h <= 0 || w > 1024 || h > 1024) {
            free(rgba);
            publish(gen, NULL, 0, 0, id);
            continue;
        }
        pix = malloc((size_t)w * h * 4);
        if (!pix) { free(rgba); publish(gen, NULL, 0, 0, id); continue; }
        for (int i = 0; i < w * h; i++)
            pix[i] = 0xFF000000u | ((uint32_t)rgba[i * 4] << 16) | ((uint32_t)rgba[i * 4 + 1] << 8) | rgba[i * 4 + 2];
        free(rgba);
        save_cache(id, w, h, pix);
        publish(gen, pix, w, h, id);
    }
    worker_done = 1;
}

void cover_init(void)
{
    memset(slots, 0, sizeof(slots));
    memset(refs, 0, sizeof(refs));
    plat_mutex_init(&lock);
    char dir[600];
    cache_dir(dir, sizeof(dir));
    plat_mkdirs(dir);
    quit = 0;
    worker_done = 0;
    plat_thread_start(worker, NULL, "sspi_cover", 512);
}

void cover_shutdown(void)
{
    plat_mutex_lock(&lock);
    quit = 1;
    pending = 0;
    want_gen++;
    plat_mutex_unlock(&lock);
    /* Non si aspetta una rete bloccata: al massimo pochi secondi, poi il
     * processo termina e la memoria viene liberata dal sistema. */
    for (int i = 0; i < 100 && !worker_done; i++) plat_sleep_ms(50);
    plat_mutex_lock(&lock);
    if (worker_done) {
        for (int i = 0; i < COVER_SLOTS; i++) {
            free((void *)slots[i].argb);
            slots[i].argb = NULL;
        }
    }
    active = -1;
    state = CS_NONE;
    plat_mutex_unlock(&lock);
}

void cover_request(const char *title_id, const char *url)
{
    if (!url || !url[0]) {
        plat_mutex_lock(&lock);
        state = CS_NONE;
        pending = 0;
        want_gen++;
        plat_mutex_unlock(&lock);
        return;
    }
    plat_mutex_lock(&lock);
    if (state == CS_READY && title_id && !strcmp(title_id, active_id) && !strcmp(url, active_url)) {
        plat_mutex_unlock(&lock);
        return;
    }
    str_copy(req_id, title_id ? title_id : "", sizeof(req_id));
    str_copy(req_url, url, sizeof(req_url));
    want_gen++;
    pending = 1;
    state = CS_LOADING;
    plat_mutex_unlock(&lock);
}

int cover_state(void)
{
    plat_mutex_lock(&lock);
    int s = state;
    plat_mutex_unlock(&lock);
    return s;
}

const image_t *cover_acquire(void)
{
    plat_mutex_lock(&lock);
    if (state != CS_READY || active < 0) {
        plat_mutex_unlock(&lock);
        return NULL;
    }
    refs[active]++;
    ui_slot = active;
    const image_t *img = &slots[active];
    plat_mutex_unlock(&lock);
    return img;
}

void cover_release(void)
{
    plat_mutex_lock(&lock);
    if (ui_slot >= 0 && ui_slot < COVER_SLOTS && refs[ui_slot] > 0) refs[ui_slot]--;
    ui_slot = -1;
    plat_mutex_unlock(&lock);
}
