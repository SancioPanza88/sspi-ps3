#include "queue.h"
#include "http.h"
#include "extract.h"
#include "settings.h"
#include "sha256.h"
#include "platform.h"
#include "util.h"
#include "json.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MAX_ITEMS 256

typedef struct {
    qview_t v;
    char *urls;              /* link separati da '\n' */
    char local_path[512];
    char sha256[65];
    char password[128];
    char pkgs[2048];         /* .pkg pronti nella cartella packages, separati da '\n' */
    uint64_t expected;       /* dimensione dichiarata dal catalogo */
    int remove_requested, pause_requested, install_requested;
} qitem_t;

static qitem_t *g_items[MAX_ITEMS];
static int g_n;
static plat_mutex_t g_lock;
static volatile int g_cancel;   /* interrompe l'operazione corrente */
static volatile int g_quit;
static uint32_t g_next_id = 1;
static uint32_t g_current;
static int g_dirty;

/* stato per il calcolo della velocità */
static uint64_t sp_last_t, sp_last_b;
static double sp_ema;

const char *queue_state_label(qstate_t s)
{
    switch (s) {
    case Q_QUEUED: return L("In coda", "Queued");
    case Q_DOWNLOADING: return L("Download", "Downloading");
    case Q_PAUSED: return L("In pausa", "Paused");
    case Q_VERIFYING: return L("Verifica", "Verifying");
    case Q_EXTRACTING: return L("Estrazione", "Extracting");
    case Q_INSTALLING: return L("Installazione", "Installing");
    case Q_READY: return L("Pronto da installare", "Ready to install");
    case Q_DONE: return L("Completato", "Done");
    case Q_ERROR: return L("Errore", "Error");
    }
    return "?";
}

static qitem_t *find(uint32_t id)
{
    for (int i = 0; i < g_n; i++) if (g_items[i]->v.id == id) return g_items[i];
    return NULL;
}

static void item_dir(const qitem_t *it, char *out, size_t n)
{
    char staging[512], name[32];
    settings_staging_dir(staging, sizeof(staging));
    str_printf(name, sizeof(name), "q%u", (unsigned)it->v.id);
    path_join(out, n, staging, name);
}

static void free_item(qitem_t *it)
{
    free(it->urls);
    free(it);
}

/* ---------------- persistenza ---------------- */

static void queue_path(char *out, size_t n) { path_join(out, n, plat_data_dir(), "queue.json"); }

static void save_locked(void)
{
    sbuf_t b; sb_init(&b);
    sb_add(&b, "{\"nextId\": ");
    sb_printf(&b, "%u, \"items\": [\n", (unsigned)g_next_id);
    for (int i = 0; i < g_n; i++) {
        qitem_t *it = g_items[i];
        qstate_t st = it->v.state;
        if (st == Q_DOWNLOADING || st == Q_VERIFYING || st == Q_EXTRACTING || st == Q_INSTALLING) st = Q_QUEUED;
        sb_printf(&b, "  {\"id\": %u, \"state\": %d, \"done\": %llu, \"total\": %llu, \"expected\": %llu, \"local\": %d",
                  (unsigned)it->v.id, (int)st, (unsigned long long)it->v.done, (unsigned long long)it->v.total,
                  (unsigned long long)it->expected, it->v.local);
        sb_add(&b, ", \"title\": "); sb_json_str(&b, it->v.title);
        sb_add(&b, ", \"titleId\": "); sb_json_str(&b, it->v.title_id);
        sb_add(&b, ", \"kind\": "); sb_json_str(&b, it->v.kind);
        sb_add(&b, ", \"label\": "); sb_json_str(&b, it->v.label);
        sb_add(&b, ", \"fileName\": "); sb_json_str(&b, it->v.file_name);
        sb_add(&b, ", \"error\": "); sb_json_str(&b, it->v.error);
        sb_add(&b, ", \"note\": "); sb_json_str(&b, it->v.note);
        sb_add(&b, ", \"urls\": "); sb_json_str(&b, it->urls ? it->urls : "");
        sb_add(&b, ", \"localPath\": "); sb_json_str(&b, it->local_path);
        sb_add(&b, ", \"sha256\": "); sb_json_str(&b, it->sha256);
        sb_add(&b, ", \"password\": "); sb_json_str(&b, it->password);
        sb_add(&b, ", \"pkgs\": "); sb_json_str(&b, it->pkgs);
        sb_printf(&b, "}%s\n", i + 1 < g_n ? "," : "");
    }
    sb_add(&b, "]}\n");
    char p[512];
    queue_path(p, sizeof(p));
    file_write_atomic(p, b.data, b.len);
    sb_free(&b);
    g_dirty = 0;
}


void queue_init(void)
{
    plat_mutex_init(&g_lock);
    char p[512];
    queue_path(p, sizeof(p));
    size_t len;
    char *text = file_read_all(p, &len, 8 * 1024 * 1024);
    if (!text) return;
    json_t *root = json_parse(text, len, NULL, 0);
    free(text);
    if (!root) return;
    g_next_id = (uint32_t)json_num(root, "nextId", 1);
    const json_t *arr = json_get(root, "items");
    for (const json_t *e = arr ? arr->child : NULL; e && g_n < MAX_ITEMS; e = e->next) {
        qitem_t *it = calloc(1, sizeof(qitem_t));
        if (!it) break;
        it->v.id = (uint32_t)json_num(e, "id", 0);
        it->v.state = (qstate_t)CLAMP((int)json_num(e, "state", 0), 0, Q_ERROR);
        it->v.done = (uint64_t)json_num(e, "done", 0);
        it->v.total = (uint64_t)json_num(e, "total", 0);
        it->expected = (uint64_t)json_num(e, "expected", 0);
        it->v.local = (int)json_num(e, "local", 0);
        str_copy(it->v.title, json_str(e, "title", ""), sizeof(it->v.title));
        str_copy(it->v.title_id, json_str(e, "titleId", ""), sizeof(it->v.title_id));
        str_copy(it->v.kind, json_str(e, "kind", ""), sizeof(it->v.kind));
        str_copy(it->v.label, json_str(e, "label", ""), sizeof(it->v.label));
        str_copy(it->v.file_name, json_str(e, "fileName", ""), sizeof(it->v.file_name));
        str_copy(it->v.error, json_str(e, "error", ""), sizeof(it->v.error));
        str_copy(it->v.note, json_str(e, "note", ""), sizeof(it->v.note));
        it->urls = str_dup(json_str(e, "urls", ""));
        str_copy(it->local_path, json_str(e, "localPath", ""), sizeof(it->local_path));
        str_copy(it->sha256, json_str(e, "sha256", ""), sizeof(it->sha256));
        str_copy(it->password, json_str(e, "password", ""), sizeof(it->password));
        str_copy(it->pkgs, json_str(e, "pkgs", ""), sizeof(it->pkgs));
        int parts = 0;
        for (const char *c = it->urls; *c; c++) if (*c == '\n') parts++;
        it->v.parts = it->urls[0] ? parts + 1 : 1;
        if (!it->v.id) { free_item(it); continue; }
        if (it->v.id >= g_next_id) g_next_id = it->v.id + 1;
        g_items[g_n++] = it;
    }
    json_free(root);
}

/* ---------------- API pubblica ---------------- */

uint32_t queue_add(const qrequest_t *r)
{
    qitem_t *it = calloc(1, sizeof(qitem_t));
    if (!it) return 0;
    sbuf_t u; sb_init(&u);
    for (int i = 0; i < r->nurls && i < Q_MAX_PARTS; i++) {
        if (!r->urls[i] || !r->urls[i][0]) continue;
        if (u.len) sb_add(&u, "\n");
        sb_add(&u, r->urls[i]);
    }
    it->urls = u.data ? u.data : str_dup("");
    it->v.parts = MAX(1, r->nurls);
    str_copy(it->v.title, r->title && r->title[0] ? r->title : (r->file_name ? r->file_name : "Download"), sizeof(it->v.title));
    str_copy(it->v.title_id, r->title_id ? r->title_id : "", sizeof(it->v.title_id));
    str_copy(it->v.kind, r->kind && r->kind[0] ? r->kind : "base", sizeof(it->v.kind));
    str_copy(it->v.label, r->label ? r->label : "", sizeof(it->v.label));
    if (r->local_path) { str_copy(it->local_path, r->local_path, sizeof(it->local_path)); it->v.local = 1; }
    if (r->file_name && r->file_name[0]) str_copy(it->v.file_name, r->file_name, sizeof(it->v.file_name));
    else if (r->local_path) str_copy(it->v.file_name, path_basename(r->local_path), sizeof(it->v.file_name));
    else if (r->nurls > 0) url_filename(r->urls[0], it->v.file_name, sizeof(it->v.file_name));
    path_sanitize_name(it->v.file_name);
    if (r->sha256) str_copy(it->sha256, r->sha256, sizeof(it->sha256));
    if (r->password) str_copy(it->password, r->password, sizeof(it->password));
    it->expected = r->size;
    it->v.total = r->size;
    it->v.state = Q_QUEUED;

    plat_mutex_lock(&g_lock);
    if (g_n >= MAX_ITEMS) {
        /* fai spazio togliendo il più vecchio completato */
        for (int i = 0; i < g_n; i++)
            if (g_items[i]->v.state == Q_DONE) {
                free_item(g_items[i]);
                memmove(&g_items[i], &g_items[i + 1], sizeof(qitem_t *) * (size_t)(g_n - i - 1));
                g_n--;
                break;
            }
    }
    if (g_n >= MAX_ITEMS) { plat_mutex_unlock(&g_lock); free_item(it); return 0; }
    it->v.id = g_next_id++;
    g_items[g_n++] = it;
    save_locked();
    plat_mutex_unlock(&g_lock);
    return it->v.id;
}

int queue_count(void) { return g_n; }

int queue_snapshot(qview_t *out, int max)
{
    plat_mutex_lock(&g_lock);
    int n = MIN(max, g_n);
    for (int i = 0; i < n; i++) out[i] = g_items[i]->v;
    plat_mutex_unlock(&g_lock);
    return n;
}

int queue_active_count(void)
{
    int n = 0;
    plat_mutex_lock(&g_lock);
    for (int i = 0; i < g_n; i++) {
        qstate_t s = g_items[i]->v.state;
        if (s == Q_QUEUED || s == Q_DOWNLOADING || s == Q_VERIFYING || s == Q_EXTRACTING || s == Q_INSTALLING) n++;
    }
    plat_mutex_unlock(&g_lock);
    return n;
}

int queue_find_by_url(const char *url)
{
    int found = 0;
    plat_mutex_lock(&g_lock);
    for (int i = 0; i < g_n && !found; i++) {
        qitem_t *it = g_items[i];
        if (it->v.state == Q_DONE) continue;
        if (it->urls && strstr(it->urls, url)) found = (int)it->v.id;
    }
    plat_mutex_unlock(&g_lock);
    return found;
}

void queue_pause(uint32_t id)
{
    plat_mutex_lock(&g_lock);
    qitem_t *it = find(id);
    if (it) {
        if (id == g_current && it->v.state == Q_DOWNLOADING) { it->pause_requested = 1; g_cancel = 1; }
        else if (it->v.state == Q_QUEUED) { it->v.state = Q_PAUSED; save_locked(); }
    }
    plat_mutex_unlock(&g_lock);
}

void queue_resume(uint32_t id)
{
    plat_mutex_lock(&g_lock);
    qitem_t *it = find(id);
    if (it && (it->v.state == Q_PAUSED || it->v.state == Q_ERROR)) {
        it->v.state = Q_QUEUED;
        it->v.error[0] = 0;
        save_locked();
    }
    plat_mutex_unlock(&g_lock);
}

void queue_retry(uint32_t id) { queue_resume(id); }

void queue_pause_all(int pause)
{
    plat_mutex_lock(&g_lock);
    for (int i = 0; i < g_n; i++) {
        qitem_t *it = g_items[i];
        if (pause) {
            if (it->v.id == g_current && it->v.state == Q_DOWNLOADING) { it->pause_requested = 1; g_cancel = 1; }
            else if (it->v.state == Q_QUEUED) it->v.state = Q_PAUSED;
        } else if (it->v.state == Q_PAUSED) {
            it->v.state = Q_QUEUED;
        }
    }
    save_locked();
    plat_mutex_unlock(&g_lock);
}

static void remove_files(qitem_t *it)
{
    char dir[512];
    item_dir(it, dir, sizeof(dir));
    if (plat_exists(dir)) dir_remove_recursive(dir);
}

void queue_remove(uint32_t id)
{
    plat_mutex_lock(&g_lock);
    for (int i = 0; i < g_n; i++) {
        qitem_t *it = g_items[i];
        if (it->v.id != id) continue;
        if (id == g_current) {
            it->remove_requested = 1;
            g_cancel = 1;
        } else {
            remove_files(it);
            free_item(it);
            memmove(&g_items[i], &g_items[i + 1], sizeof(qitem_t *) * (size_t)(g_n - i - 1));
            g_n--;
            save_locked();
        }
        break;
    }
    plat_mutex_unlock(&g_lock);
}

void queue_install(uint32_t id)
{
    plat_mutex_lock(&g_lock);
    qitem_t *it = find(id);
    if (it && (it->v.state == Q_READY || it->v.state == Q_DONE) && it->pkgs[0]) {
        it->install_requested = 1;
        it->v.state = Q_QUEUED;
        save_locked();
    }
    plat_mutex_unlock(&g_lock);
}

void queue_clear_finished(void)
{
    plat_mutex_lock(&g_lock);
    int o = 0;
    for (int i = 0; i < g_n; i++) {
        qitem_t *it = g_items[i];
        if (it->v.state == Q_DONE || it->v.state == Q_READY) free_item(it);
        else g_items[o++] = it;
    }
    g_n = o;
    save_locked();
    plat_mutex_unlock(&g_lock);
}

/* ---------------- worker ---------------- */

static void set_state(qitem_t *it, qstate_t s)
{
    plat_mutex_lock(&g_lock);
    it->v.state = s;
    if (s != Q_ERROR) it->v.error[0] = 0;
    save_locked();
    plat_mutex_unlock(&g_lock);
}

static void set_error(qitem_t *it, const char *msg)
{
    plat_mutex_lock(&g_lock);
    it->v.state = Q_ERROR;
    str_copy(it->v.error, msg, sizeof(it->v.error));
    it->v.speed = 0;
    save_locked();
    plat_mutex_unlock(&g_lock);
}

static void reset_speed(void) { sp_last_t = plat_ticks_ms(); sp_last_b = 0; sp_ema = 0; }

static void on_progress(uint64_t done, uint64_t total, void *ctx)
{
    qitem_t *it = ctx;
    uint64_t now = plat_ticks_ms();
    plat_mutex_lock(&g_lock);
    it->v.done = done;
    if (total) it->v.total = total;
    if (!sp_last_b) { sp_last_b = done; sp_last_t = now; }
    if (now - sp_last_t >= 700) {
        double inst = (double)(done - sp_last_b) * 1000.0 / (double)(now - sp_last_t);
        sp_ema = sp_ema > 0 ? sp_ema * 0.6 + inst * 0.4 : inst;
        sp_last_b = done;
        sp_last_t = now;
        it->v.speed = sp_ema;
        if (sp_ema > 1 && it->v.total > done) it->v.eta = (uint32_t)((it->v.total - done) / sp_ema);
    }
    plat_mutex_unlock(&g_lock);
}

static void on_extract(uint64_t done, uint64_t total, const char *cur, void *ctx)
{
    qitem_t *it = ctx;
    plat_mutex_lock(&g_lock);
    it->v.done = done;
    it->v.total = total;
    if (cur) str_copy(it->v.note, path_basename(cur), sizeof(it->v.note));
    plat_mutex_unlock(&g_lock);
}

/* .pkg = magic 0x7F 'P' 'K' 'G' */
static int is_pkg_file(const char *path)
{
    unsigned char m[4] = { 0 };
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    size_t r = fread(m, 1, 4, f);
    fclose(f);
    return r == 4 && m[0] == 0x7F && m[1] == 'P' && m[2] == 'K' && m[3] == 'G';
}

typedef struct { char list[2048]; int count; int depth; } pkg_scan_t;

static void scan_pkgs(const char *dir, pkg_scan_t *s);

typedef struct { const char *dir; pkg_scan_t *s; } scan_ctx_t;

static void scan_cb(const char *name, int is_dir, uint64_t size, void *c)
{
    scan_ctx_t *ctx = c;
    char p[1024];
    (void)size;
    if (name[0] == '.') return;
    path_join(p, sizeof(p), ctx->dir, name);
    if (is_dir) {
        if (ctx->s->depth < 5) { ctx->s->depth++; scan_pkgs(p, ctx->s); ctx->s->depth--; }
    } else if (str_ends_ci(name, ".pkg") && ctx->s->count < 16) {
        if (strlen(ctx->s->list) + strlen(p) + 2 < sizeof(ctx->s->list)) {
            if (ctx->s->list[0]) str_cat(ctx->s->list, "\n", sizeof(ctx->s->list));
            str_cat(ctx->s->list, p, sizeof(ctx->s->list));
            ctx->s->count++;
        }
    }
}

static void scan_pkgs(const char *dir, pkg_scan_t *s)
{
    scan_ctx_t c = { dir, s };
    plat_list_dir(dir, scan_cb, &c);
}

int install_move_to_packages(const char *src, char *final_path, size_t n, volatile int *cancel,
                             void (*progress)(uint64_t, uint64_t, void *), void *ctx, char *err, size_t en)
{
    const char *pkgdir = plat_packages_dir();
    plat_mkdirs(pkgdir);
    char name[256], base[256], dest[600];
    str_copy(name, path_basename(src), sizeof(name));
    path_sanitize_name(name);
    if (!str_ends_ci(name, ".pkg")) str_cat(name, ".pkg", sizeof(name));
    str_copy(base, name, sizeof(base));
    base[strlen(base) - 4] = 0;
    path_join(dest, sizeof(dest), pkgdir, name);
    for (int i = 2; plat_exists(dest) && i < 100; i++) {
        char alt[300];
        str_printf(alt, sizeof(alt), "%s (%d).pkg", base, i);
        path_join(dest, sizeof(dest), pkgdir, alt);
    }
    if (plat_rename(src, dest) != 0) {
        uint64_t need = (uint64_t)MAX(0, plat_file_size(src));
        uint64_t free_b = plat_free_space(pkgdir);
        if (free_b && free_b < need) {
            str_copy(err, L("Spazio insufficiente sull'HDD per il pacchetto.", "Not enough HDD space for the package."), en);
            return -1;
        }
        int rc = file_copy(src, dest, cancel, progress, ctx);
        if (rc != 0) {
            str_copy(err, rc == -4 ? L("Interrotto", "Interrupted") : L("Copia del pacchetto non riuscita.", "Could not copy the package."), en);
            return -1;
        }
    }
    str_copy(final_path, dest, n);
    return 0;
}

static uint64_t wm_checked;
static int wm_present;

int webman_available(void)
{
    uint64_t now = plat_ticks_ms();
    if (wm_checked && now - wm_checked < 30000) return wm_present;
    char *body = NULL, err[64];
    size_t len = 0;
    wm_present = 0;
    if (http_get("http://127.0.0.1/cpursx.ps3", &body, &len, 256 * 1024, 3, err, sizeof(err)) == HTTP_OK && body) {
        wm_present = str_find_ci(body, "webman") != NULL || str_find_ci(body, "wMM") != NULL || len > 0;
    }
    free(body);
    wm_checked = plat_ticks_ms();
    return wm_present;
}

int webman_install(const char *pkg_path, char *err, size_t en)
{
    char enc[1024], url[1200];
    url_encode(pkg_path, enc, sizeof(enc));
    str_printf(url, sizeof(url), "http://127.0.0.1/install.ps3%s", enc);
    char *body = NULL;
    size_t len;
    int rc = http_get(url, &body, &len, 512 * 1024, 15, err, en);
    free(body);
    return rc == HTTP_OK ? 0 : -1;
}

static int is_cancelled(qitem_t *it)
{
    if (!g_cancel) return 0;
    plat_mutex_lock(&g_lock);
    if (it->remove_requested) {
        /* rimozione gestita da chi chiama */
    } else if (it->pause_requested) {
        it->v.state = Q_PAUSED;
        it->v.speed = 0;
        it->pause_requested = 0;
        save_locked();
    }
    plat_mutex_unlock(&g_lock);
    return 1;
}

/* Fase 1: ottiene i file (download o file locale). Restituisce la lista separata da '\n'. */
static int acquire_files(qitem_t *it, const char *dir, char *files, size_t fsize)
{
    char err[256];
    files[0] = 0;
    if (it->v.local) {
        if (!plat_exists(it->local_path)) { set_error(it, L("File non trovato (USB scollegata?)", "File not found (USB unplugged?)")); return -1; }
        str_copy(files, it->local_path, fsize);
        return 0;
    }
    char *urls = str_dup(it->urls);
    if (!urls || !urls[0]) { free(urls); set_error(it, L("Nessun link da scaricare", "No link to download")); return -1; }
    int part = 0;
    int rc = 0;
    char *save = NULL;
    for (char *u = strtok_r(urls, "\n", &save); u; u = strtok_r(NULL, "\n", &save)) {
        part++;
        char name[256], dest[700], tmp[720];
        if (it->v.parts == 1 && it->v.file_name[0]) str_copy(name, it->v.file_name, sizeof(name));
        else url_filename(u, name, sizeof(name));
        path_join(dest, sizeof(dest), dir, name);
        str_printf(tmp, sizeof(tmp), "%s.part", dest);
        if (files[0]) str_cat(files, "\n", fsize);
        str_cat(files, dest, fsize);
        if (plat_exists(dest) && !plat_exists(tmp)) continue; /* parte già completa */
        int64_t have = plat_file_size(tmp);
        uint64_t resume = have > 0 ? (uint64_t)have : 0;

        /* limite FAT32 per le chiavette USB */
        if (g_settings.staging > 0 && it->expected >= 0xFFFFFFFFULL && it->v.parts == 1) {
            set_error(it, L("File oltre 4 GB: le chiavette FAT32 non lo supportano. Usa l'HDD come area di lavoro.",
                            "File over 4 GB: FAT32 drives cannot hold it. Use the HDD as staging location."));
            rc = -1;
            break;
        }
        plat_mutex_lock(&g_lock);
        it->v.state = Q_DOWNLOADING;
        it->v.part = part;
        it->v.done = resume;
        it->v.speed = 0;
        it->v.note[0] = 0;
        if (it->v.parts > 1) it->v.total = 0;
        plat_mutex_unlock(&g_lock);
        reset_speed();
        http_opts_t o = { &g_cancel, on_progress, it, 1 };
        uint64_t total = 0;
        int hr = http_download(u, tmp, resume, &o, &total, err, sizeof(err));
        if (hr == HTTP_ERR_CANCELED || is_cancelled(it)) { rc = -2; break; }
        if (hr != HTTP_OK) {
            if (hr == HTTP_ERR_HTML || hr == HTTP_ERR_STATUS) plat_unlink(tmp);
            set_error(it, err);
            rc = -1;
            break;
        }
        int64_t got = plat_file_size(tmp);
        if (total && got >= 0 && (uint64_t)got != total) {
            str_printf(err, sizeof(err), "%s (%lld / %llu)", L("Download incompleto", "Incomplete download"),
                       (long long)got, (unsigned long long)total);
            set_error(it, err);
            rc = -1;
            break;
        }
        plat_unlink(dest);
        if (plat_rename(tmp, dest) != 0) { set_error(it, L("Impossibile rinominare il file scaricato", "Could not rename the downloaded file")); rc = -1; break; }
    }
    free(urls);
    return rc;
}

static void finish_install(qitem_t *it)
{
    char err[256];
    /* installazione automatica con webMAN MOD (un pacchetto alla volta) */
    int auto_ok = 0;
    int count = 0;
    for (const char *c = it->pkgs; *c; c++) if (*c == '\n') count++;
    count = it->pkgs[0] ? count + 1 : 0;
    if ((g_settings.webman_install || it->install_requested) && count == 1 && webman_available()) {
        set_state(it, Q_INSTALLING);
        if (webman_install(it->pkgs, err, sizeof(err)) == 0) auto_ok = 1;
    }
    plat_mutex_lock(&g_lock);
    it->install_requested = 0;
    it->v.pkg_count = count;
    it->v.speed = 0;
    if (auto_ok) {
        it->v.state = Q_DONE;
        str_copy(it->v.note, L("Installazione avviata da webMAN MOD: segui l'avanzamento sull'XMB.",
                               "Installation started by webMAN MOD: follow the progress on the XMB."), sizeof(it->v.note));
    } else {
        it->v.state = Q_READY;
        str_copy(it->v.note, L("Pronto in Gioco › Package Manager › Installa pacchetti › Disco rigido.",
                               "Ready in Game › Package Manager › Install Package Files › Standard."), sizeof(it->v.note));
    }
    save_locked();
    plat_mutex_unlock(&g_lock);
}

static void process(qitem_t *it)
{
    char dir[512], files[4096], err[256];
    item_dir(it, dir, sizeof(dir));

    /* solo reinstallazione */
    if (it->install_requested && it->pkgs[0]) {
        int all = 1;
        char tmp[2048];
        str_copy(tmp, it->pkgs, sizeof(tmp));
        char *save = NULL;
        for (char *p = strtok_r(tmp, "\n", &save); p; p = strtok_r(NULL, "\n", &save)) if (!plat_exists(p)) all = 0;
        if (all) { finish_install(it); return; }
        it->pkgs[0] = 0;
    }
    it->install_requested = 0;

    if (plat_mkdirs(dir) != 0 && !plat_is_dir(dir)) {
        set_error(it, L("Impossibile creare la cartella di lavoro", "Could not create the staging folder"));
        return;
    }
    /* spazio libero */
    if (it->expected && !it->v.local) {
        uint64_t free_b = plat_free_space(dir);
        uint64_t need = it->expected;
        if (archive_type(it->v.file_name) != ARC_NONE) need *= 2;
        if (free_b && free_b < need) {
            char a[32], b[32];
            format_size(need, a, sizeof(a));
            format_size(free_b, b, sizeof(b));
            str_printf(err, sizeof(err), "%s %s, %s %s", L("Spazio insufficiente: servono", "Not enough space: needs"), a,
                       L("liberi", "free"), b);
            set_error(it, err);
            return;
        }
    }

    int rc = acquire_files(it, dir, files, sizeof(files));
    if (rc != 0) return;

    /* verifica SHA-256 (solo file singoli) */
    if (it->sha256[0] && !strchr(files, '\n')) {
        set_state(it, Q_VERIFYING);
        char hex[65];
        int hr = sspi_sha256_file(files, hex, &g_cancel, on_progress, it);
        if (hr == -2 || is_cancelled(it)) return;
        if (hr != 0 || !str_eq_ci(hex, it->sha256)) {
            plat_unlink(files);
            set_error(it, L("Verifica SHA-256 fallita: il file è danneggiato. Riprova il download.",
                            "SHA-256 check failed: the file is damaged. Retry the download."));
            return;
        }
    }

    /* il primo file decide il tipo */
    char first[1024];
    str_copy(first, files, sizeof(first));
    char *nl = strchr(first, '\n');
    if (nl) *nl = 0;
    pkg_scan_t found;
    memset(&found, 0, sizeof(found));
    int arc = archive_type(first);
    if (arc == ARC_RAR && archive_is_secondary_volume(first)) {
        /* cerca la prima parte tra i file scaricati */
        char tmp[4096];
        str_copy(tmp, files, sizeof(tmp));
        char *save = NULL;
        for (char *p = strtok_r(tmp, "\n", &save); p; p = strtok_r(NULL, "\n", &save))
            if (!archive_is_secondary_volume(p)) { str_copy(first, p, sizeof(first)); break; }
    }
    if (arc != ARC_NONE) {
        char out[600];
        path_join(out, sizeof(out), dir, "extracted");
        plat_mutex_lock(&g_lock);
        it->v.state = Q_EXTRACTING;
        it->v.done = 0;
        it->v.total = 0;
        it->v.speed = 0;
        save_locked();
        plat_mutex_unlock(&g_lock);
        if (extract_archive(first, out, it->password, &g_cancel, on_extract, it, err, sizeof(err)) != 0) {
            if (is_cancelled(it)) return;
            set_error(it, err);
            return;
        }
        if (g_settings.delete_archives && !it->v.local) {
            char tmp[4096];
            str_copy(tmp, files, sizeof(tmp));
            char *save = NULL;
            for (char *p = strtok_r(tmp, "\n", &save); p; p = strtok_r(NULL, "\n", &save)) plat_unlink(p);
        }
        scan_pkgs(out, &found);
        if (!found.count) {
            set_error(it, L("Nessun file .pkg trovato nell'archivio.", "No .pkg file found in the archive."));
            return;
        }
    } else {
        if (!str_ends_ci(first, ".pkg") && !is_pkg_file(first)) {
            set_error(it, L("Il file scaricato non è un pacchetto PS3 (.pkg) né un archivio supportato.",
                            "The downloaded file is not a PS3 package (.pkg) nor a supported archive."));
            return;
        }
        str_copy(found.list, first, sizeof(found.list));
        found.count = 1;
    }

    /* sposta i .pkg nella cartella del Package Manager */
    plat_mutex_lock(&g_lock);
    it->v.state = Q_INSTALLING;
    it->v.done = 0;
    it->v.speed = 0;
    save_locked();
    plat_mutex_unlock(&g_lock);
    char result[2048] = { 0 };
    char tmp[2048];
    str_copy(tmp, found.list, sizeof(tmp));
    char *save = NULL;
    for (char *p = strtok_r(tmp, "\n", &save); p; p = strtok_r(NULL, "\n", &save)) {
        char final_path[600];
        int move_src = !it->v.local; /* i file su USB vengono copiati */
        int r;
        if (move_src) {
            r = install_move_to_packages(p, final_path, sizeof(final_path), &g_cancel, on_progress, it, err, sizeof(err));
        } else {
            /* copia senza toccare l'originale su USB */
            char copy[700];
            str_printf(copy, sizeof(copy), "%s/%s", dir, path_basename(p));
            if (arc != ARC_NONE) str_copy(copy, p, sizeof(copy));
            else if (file_copy(p, copy, &g_cancel, on_progress, it) != 0) {
                if (is_cancelled(it)) return;
                set_error(it, L("Copia dalla USB non riuscita.", "Copy from USB failed."));
                return;
            }
            r = install_move_to_packages(copy, final_path, sizeof(final_path), &g_cancel, on_progress, it, err, sizeof(err));
        }
        if (r != 0) {
            if (is_cancelled(it)) return;
            set_error(it, err);
            return;
        }
        if (result[0]) str_cat(result, "\n", sizeof(result));
        str_cat(result, final_path, sizeof(result));
    }
    plat_mutex_lock(&g_lock);
    str_copy(it->pkgs, result, sizeof(it->pkgs));
    save_locked();
    plat_mutex_unlock(&g_lock);

    /* pulizia della cartella di lavoro */
    dir_remove_recursive(dir);
    finish_install(it);
}

static void worker(void *arg)
{
    (void)arg;
    while (!g_quit) {
        qitem_t *it = NULL;
        plat_mutex_lock(&g_lock);
        for (int i = 0; i < g_n; i++)
            if (g_items[i]->v.state == Q_QUEUED) { it = g_items[i]; break; }
        if (it) {
            g_current = it->v.id;
            g_cancel = 0;
            it->pause_requested = it->remove_requested = 0;
        }
        plat_mutex_unlock(&g_lock);
        if (!it) { plat_sleep_ms(300); continue; }

        process(it);

        plat_mutex_lock(&g_lock);
        g_current = 0;
        g_cancel = 0;
        if (it->remove_requested) {
            remove_files(it);
            for (int i = 0; i < g_n; i++)
                if (g_items[i] == it) {
                    memmove(&g_items[i], &g_items[i + 1], sizeof(qitem_t *) * (size_t)(g_n - i - 1));
                    g_n--;
                    break;
                }
            free_item(it);
        } else if (it->v.state == Q_DOWNLOADING) {
            /* interrotto senza richiesta esplicita (uscita dall'app) */
            it->v.state = g_quit ? Q_QUEUED : Q_PAUSED;
        }
        save_locked();
        plat_mutex_unlock(&g_lock);
    }
}

static volatile int g_worker_done = 1;

static void worker_entry(void *arg)
{
    g_worker_done = 0;
    worker(arg);
    g_worker_done = 1;
}

void queue_start_worker(void)
{
    g_quit = 0;
    plat_thread_start(worker_entry, NULL, "sspi_queue", 1024);
}

void queue_shutdown(void)
{
    g_quit = 1;
    g_cancel = 1;
    for (int i = 0; i < 100 && !g_worker_done; i++) plat_sleep_ms(50);
    plat_mutex_lock(&g_lock);
    if (g_dirty) save_locked();
    save_locked();
    plat_mutex_unlock(&g_lock);
}
