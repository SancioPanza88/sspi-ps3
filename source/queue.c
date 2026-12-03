/* Coda dei download.
 * Un solo thread di lavoro esegue gli elementi in ordine. L'interfaccia legge solo una copia
 * dello stato (queue_snapshot) e non scrive mai su disco: i salvataggi di queue.json li fa
 * il thread di lavoro, fuori dal lock, così l'interfaccia non resta mai in attesa del disco. */
#include "queue.h"
#include "http.h"
#include "extract.h"
#include "install.h"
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
#define MAX_OUTPUTS 32

typedef struct {
    qview_t v;
    char *urls;              /* link separati da '\n' */
    char local_path[512];
    char sha256[65];
    char password[128];
    char results[2048];      /* percorsi finali, separati da '\n' */
    char staging[512];       /* area di lavoro scelta al primo avvio dell'elemento */
    uint64_t expected;       /* dimensione dichiarata dal catalogo */
    int remove_requested, pause_requested, install_requested;
} qitem_t;

static qitem_t *g_items[MAX_ITEMS];
static int g_n;
static plat_mutex_t g_lock, g_io;
static volatile int g_cancel;   /* interrompe l'operazione corrente */
static volatile int g_quit;
static uint32_t g_next_id = 1;
static uint32_t g_current;
static volatile int g_dirty;
static uint64_t g_last_flush;

/* velocità e limitazione degli aggiornamenti */
static uint64_t sp_last_t, sp_last_b, pg_last;
static double sp_ema;

const char *queue_state_label(qstate_t s)
{
    switch (s) {
    case Q_QUEUED: return L("In coda", "Queued");
    case Q_DOWNLOADING: return L("Download", "Downloading");
    case Q_PAUSED: return L("In pausa", "Paused");
    case Q_VERIFYING: return L("Verifica", "Verifying");
    case Q_EXTRACTING: return L("Estrazione", "Extracting");
    case Q_INSTALLING: return L("Copia nella destinazione", "Moving to destination");
    case Q_READY: return L("Pronto da installare", "Ready to install");
    case Q_DONE: return L("Completato", "Done");
    case Q_ERROR: return L("Errore", "Error");
    }
    return "?";
}

static const char *usb_names[] = { "USB000", "USB001", "USB002", "USB003", "USB004", "USB005", "USB006", "USB007" };

const char *dest_name(int d) { return d <= 0 ? "HDD" : usb_names[CLAMP(d - 1, 0, 7)]; }
const char *dest_root(int d) { return d <= 0 ? plat_hdd_root() : plat_usb_root(CLAMP(d - 1, 0, 7)); }

static qitem_t *find(uint32_t id)
{
    for (int i = 0; i < g_n; i++) if (g_items[i]->v.id == id) return g_items[i];
    return NULL;
}

static void item_dir(const qitem_t *it, char *out, size_t n)
{
    char name[32];
    str_printf(name, sizeof(name), "q%u", (unsigned)it->v.id);
    if (it->staging[0]) path_join(out, n, it->staging, name);
    else out[0] = 0;
}

static void free_item(qitem_t *it)
{
    free(it->urls);
    free(it);
}

/* ---------------- persistenza ---------------- */

static void queue_path(char *out, size_t n) { path_join(out, n, plat_data_dir(), "queue.json"); }

static void serialize_locked(sbuf_t *b)
{
    sb_printf(b, "{\"nextId\": %u, \"items\": [\n", (unsigned)g_next_id);
    for (int i = 0; i < g_n; i++) {
        qitem_t *it = g_items[i];
        qstate_t st = it->v.state;
        if (st == Q_DOWNLOADING || st == Q_VERIFYING || st == Q_EXTRACTING || st == Q_INSTALLING) st = Q_QUEUED;
        sb_printf(b, "  {\"id\": %u, \"state\": %d, \"done\": %llu, \"total\": %llu, \"expected\": %llu, \"local\": %d,"
                     " \"dest\": %d, \"installOnExit\": %d",
                  (unsigned)it->v.id, (int)st, (unsigned long long)it->v.done, (unsigned long long)it->v.total,
                  (unsigned long long)it->expected, it->v.local, it->v.dest, it->v.install_on_exit);
        sb_add(b, ", \"title\": "); sb_json_str(b, it->v.title);
        sb_add(b, ", \"titleId\": "); sb_json_str(b, it->v.title_id);
        sb_add(b, ", \"kind\": "); sb_json_str(b, it->v.kind);
        sb_add(b, ", \"label\": "); sb_json_str(b, it->v.label);
        sb_add(b, ", \"fileName\": "); sb_json_str(b, it->v.file_name);
        sb_add(b, ", \"error\": "); sb_json_str(b, it->v.error);
        sb_add(b, ", \"note\": "); sb_json_str(b, it->v.note);
        sb_add(b, ", \"urls\": "); sb_json_str(b, it->urls ? it->urls : "");
        sb_add(b, ", \"localPath\": "); sb_json_str(b, it->local_path);
        sb_add(b, ", \"sha256\": "); sb_json_str(b, it->sha256);
        sb_add(b, ", \"password\": "); sb_json_str(b, it->password);
        sb_add(b, ", \"results\": "); sb_json_str(b, it->results);
        sb_add(b, ", \"staging\": "); sb_json_str(b, it->staging);
        sb_printf(b, "}%s\n", i + 1 < g_n ? "," : "");
    }
    sb_add(b, "]}\n");
}

/* Salva queue.json. Va chiamata dal thread di lavoro (o all'uscita), mai dall'interfaccia. */
static void flush_save(int force)
{
    if (!g_dirty && !force) return;
    sbuf_t b;
    sb_init(&b);
    plat_mutex_lock(&g_lock);
    g_dirty = 0;
    serialize_locked(&b);
    plat_mutex_unlock(&g_lock);
    char p[512];
    queue_path(p, sizeof(p));
    plat_mutex_lock(&g_io);
    if (b.data) file_write_atomic(p, b.data, b.len);
    plat_mutex_unlock(&g_io);
    sb_free(&b);
    g_last_flush = plat_ticks_ms();
}

static void mark_dirty(void) { g_dirty = 1; }

void queue_init(void)
{
    plat_mutex_init(&g_lock);
    plat_mutex_init(&g_io);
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
        /* Se l'app è stata chiusa o il PS3 si è spento durante il download, l'elemento
         * era salvato come "in corso": senza questa conversione restava fermo per sempre
         * e ri-aggiungendo lo stesso link l'app rispondeva "già in coda". */
        if (it->v.state == Q_DOWNLOADING || it->v.state == Q_VERIFYING ||
            it->v.state == Q_EXTRACTING || it->v.state == Q_INSTALLING) it->v.state = Q_QUEUED;
        it->v.done = (uint64_t)json_num(e, "done", 0);
        it->v.total = (uint64_t)json_num(e, "total", 0);
        it->expected = (uint64_t)json_num(e, "expected", 0);
        it->v.local = (int)json_num(e, "local", 0);
        it->v.dest = CLAMP((int)json_num(e, "dest", 0), 0, 8);
        it->v.install_on_exit = (int)json_num(e, "installOnExit", 0);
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
        str_copy(it->results, json_str(e, "results", json_str(e, "pkgs", "")), sizeof(it->results));
        str_copy(it->staging, json_str(e, "staging", ""), sizeof(it->staging));
        int parts = 0;
        for (const char *c = it->urls; *c; c++) if (*c == '\n') parts++;
        it->v.parts = it->urls[0] ? parts + 1 : 1;
        if (!it->v.id) { free_item(it); continue; }
        if (it->v.id >= g_next_id) g_next_id = it->v.id + 1;
        g_items[g_n++] = it;
    }
    json_free(root);
}

/* ---------------- API pubblica (chiamabile da qualsiasi thread, nessun I/O) ---------------- */

uint32_t queue_add(const qrequest_t *r)
{
    qitem_t *it = calloc(1, sizeof(qitem_t));
    if (!it) return 0;
    sbuf_t u;
    sb_init(&u);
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
    it->v.dest = r->dest >= 0 ? CLAMP(r->dest, 0, 8) : g_settings.dest;
    it->v.state = Q_QUEUED;

    plat_mutex_lock(&g_lock);
    if (g_n >= MAX_ITEMS) {
        /* fai spazio togliendo il più vecchio completato (mai quello in corso) */
        for (int i = 0; i < g_n; i++) {
            qitem_t *old = g_items[i];
            if (old->v.state == Q_DONE && old->v.id != g_current) {
                free_item(old);
                memmove(&g_items[i], &g_items[i + 1], sizeof(qitem_t *) * (size_t)(g_n - i - 1));
                g_n--;
                break;
            }
        }
    }
    if (g_n >= MAX_ITEMS) { plat_mutex_unlock(&g_lock); free_item(it); return 0; }
    it->v.id = g_next_id++;
    g_items[g_n++] = it;
    mark_dirty();
    plat_mutex_unlock(&g_lock);
    return it->v.id;
}

int queue_count(void) { return g_n; }

/* Gli elementi in rimozione restano in memoria finché il thread di lavoro non
 * cancella i file, ma spariscono subito da questa copia: togliere un download
 * dall'elenco (o dal telefono) ha effetto immediato. */
int queue_snapshot(qview_t *out, int max)
{
    plat_mutex_lock(&g_lock);
    int n = 0;
    for (int i = 0; i < g_n && n < max; i++)
        if (!g_items[i]->remove_requested) out[n++] = g_items[i]->v;
    plat_mutex_unlock(&g_lock);
    return n;
}

int queue_find_by_url(const char *url)
{
    int found = 0;
    plat_mutex_lock(&g_lock);
    for (int i = 0; i < g_n && !found; i++) {
        qitem_t *it = g_items[i];
        /* completati e falliti non bloccano un nuovo tentativo */
        if (it->remove_requested || it->v.state == Q_DONE || it->v.state == Q_ERROR) continue;
        /* confronto esatto riga per riga (un link non deve "contenerne" un altro) */
        size_t ul = strlen(url);
        for (const char *p = it->urls ? it->urls : ""; *p && !found;) {
            const char *e = strchr(p, '\n');
            size_t l = e ? (size_t)(e - p) : strlen(p);
            if (l == ul && !strncmp(p, url, l)) found = (int)it->v.id;
            p = e ? e + 1 : p + l;
        }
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
        else if (it->v.state == Q_QUEUED) { it->v.state = Q_PAUSED; mark_dirty(); }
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
        mark_dirty();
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
    mark_dirty();
    plat_mutex_unlock(&g_lock);
}

/* La rimozione dei file la fa il thread di lavoro (vedi worker): qui solo la segnalazione. */
void queue_remove(uint32_t id)
{
    plat_mutex_lock(&g_lock);
    qitem_t *it = find(id);
    if (it) {
        it->remove_requested = 1;
        if (id == g_current) g_cancel = 1;
        mark_dirty();
    }
    plat_mutex_unlock(&g_lock);
}

void queue_install(uint32_t id)
{
    plat_mutex_lock(&g_lock);
    qitem_t *it = find(id);
    if (it && it->v.state == Q_READY && it->results[0]) {
        it->install_requested = 1;
        it->v.state = Q_QUEUED;
        mark_dirty();
    }
    plat_mutex_unlock(&g_lock);
}

/* I completati non vengono liberati qui: il thread di lavoro potrebbe averne
 * uno appena finito in mano (o l'interfaccia potrebbe starlo mostrando). Si
 * segnano come rimossi, spariscono dall'elenco e il thread li libera. */
void queue_clear_finished(void)
{
    plat_mutex_lock(&g_lock);
    for (int i = 0; i < g_n; i++) {
        qitem_t *it = g_items[i];
        if (it->v.state == Q_DONE || it->v.state == Q_READY) it->remove_requested = 1;
    }
    mark_dirty();
    plat_mutex_unlock(&g_lock);
}

/* ---------------- worker: stato e avanzamento ---------------- */

static void set_state(qitem_t *it, qstate_t s)
{
    plat_mutex_lock(&g_lock);
    it->v.state = s;
    it->v.done = 0;
    it->v.speed = 0;
    if (s != Q_ERROR) it->v.error[0] = 0;
    mark_dirty();
    plat_mutex_unlock(&g_lock);
    flush_save(0);
}

static void set_error(qitem_t *it, const char *msg)
{
    plat_mutex_lock(&g_lock);
    it->v.state = Q_ERROR;
    str_copy(it->v.error, msg, sizeof(it->v.error));
    it->v.speed = 0;
    mark_dirty();
    plat_mutex_unlock(&g_lock);
    flush_save(0);
}

static void reset_speed(void) { sp_last_t = plat_ticks_ms(); sp_last_b = 0; sp_ema = 0; pg_last = 0; }

/* chiamata molto spesso da curl: aggiorna lo stato condiviso al massimo ~8 volte al secondo */
static void on_progress(uint64_t done, uint64_t total, void *ctx)
{
    qitem_t *it = ctx;
    uint64_t now = plat_ticks_ms();
    if (now - pg_last < 120 && (!total || done < total)) return;
    pg_last = now;
    plat_mutex_lock(&g_lock);
    it->v.done = done;
    if (total) it->v.total = total;
    if (!sp_last_b) { sp_last_b = done; sp_last_t = now; }
    if (now - sp_last_t >= 1000) {
        double inst = (double)(done - sp_last_b) * 1000.0 / (double)(now - sp_last_t);
        sp_ema = sp_ema > 0 ? sp_ema * 0.65 + inst * 0.35 : inst;
        sp_last_b = done;
        sp_last_t = now;
        it->v.speed = sp_ema;
        if (sp_ema > 1 && it->v.total > done) it->v.eta = (uint32_t)((it->v.total - done) / sp_ema);
    }
    plat_mutex_unlock(&g_lock);
    /* Nessun salvataggio da qui: questo callback lo chiama curl dentro il
     * trasferimento e scrivere queue.json lo rallenterebbe. Ci pensa il ciclo
     * del thread di lavoro (flush_save) quando la rete è libera. */
}

static void on_extract(uint64_t done, uint64_t total, const char *cur, void *ctx)
{
    qitem_t *it = ctx;
    uint64_t now = plat_ticks_ms();
    if (now - pg_last < 150) return;
    pg_last = now;
    plat_mutex_lock(&g_lock);
    it->v.done = done;
    it->v.total = total;
    if (cur) str_copy(it->v.note, path_basename(cur), sizeof(it->v.note));
    plat_mutex_unlock(&g_lock);
}

static int is_cancelled(qitem_t *it)
{
    if (!g_cancel) return 0;
    plat_mutex_lock(&g_lock);
    if (!it->remove_requested && it->pause_requested) {
        it->v.state = Q_PAUSED;
        it->v.speed = 0;
        it->pause_requested = 0;
        mark_dirty();
    }
    plat_mutex_unlock(&g_lock);
    return 1;
}

/* ---------------- fase 1: ottenere i file ---------------- */

static int choose_staging(qitem_t *it)
{
    if (it->staging[0]) {
        /* area scelta in precedenza: la chiavetta deve essere ancora collegata */
        if (install_is_usb(it->staging)) {
            char dev[32];
            str_copy(dev, it->staging, sizeof(dev));
            char *s = strchr(dev + 1, '/');
            if (s) *s = 0;
            if (!plat_is_dir(dev)) {
                set_error(it, L("La chiavetta dell'area di download è scollegata: ricollegala e riprova.",
                                "The staging USB drive is unplugged: plug it back in and retry."));
                return -1;
            }
        }
        return 0;
    }
    char dir[512];
    int usb = g_settings.staging > 0 && g_settings.staging <= plat_usb_count() &&
              plat_is_dir(plat_usb_root(g_settings.staging - 1));
    if (usb && it->expected > FAT32_MAX_FILE && it->v.parts <= 1) {
        /* FAT32 non accetta file oltre 4 GB: per questo download si usa l'HDD */
        usb = 0;
        str_copy(it->v.note, L("File oltre 4 GB: scaricato sull'HDD (le chiavette FAT32 non lo accettano).",
                               "File over 4 GB: downloaded to the HDD (FAT32 drives cannot hold it)."), sizeof(it->v.note));
    }
    if (usb) path_join(dir, sizeof(dir), plat_usb_root(g_settings.staging - 1), "SSPI/staging");
    else path_join(dir, sizeof(dir), plat_data_dir(), "staging");
    plat_mutex_lock(&g_lock);
    str_copy(it->staging, dir, sizeof(it->staging));
    mark_dirty();
    plat_mutex_unlock(&g_lock);
    return 0;
}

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
    int part = 0, rc = 0;
    char *save = NULL;
    int on_usb = install_is_usb(dir);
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

        plat_mutex_lock(&g_lock);
        it->v.state = Q_DOWNLOADING;
        it->v.part = part;
        it->v.done = resume;
        it->v.speed = 0;
        it->v.conns = g_settings.conns;
        if (it->v.parts > 1) it->v.total = 0;
        if (!strstr(it->v.note, "4 GB")) it->v.note[0] = 0;
        mark_dirty();
        plat_mutex_unlock(&g_lock);
        reset_speed();
        http_opts_t o = { &g_cancel, on_progress, it, 1 };
        uint64_t total = 0;
        int hr = http_download_auto(u, tmp, resume, g_settings.conns, &o, &total, err, sizeof(err));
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
        if (on_usb && got > (int64_t)FAT32_MAX_FILE) {
            set_error(it, L("File oltre 4 GB su chiavetta FAT32: scegli l'HDD come area di download.",
                            "File over 4 GB on a FAT32 drive: choose the HDD as staging location."));
            rc = -1;
            break;
        }
        plat_unlink(dest);
        if (plat_rename(tmp, dest) != 0) { set_error(it, L("Impossibile rinominare il file scaricato", "Could not rename the downloaded file")); rc = -1; break; }
    }
    free(urls);
    return rc;
}

/* ---------------- fase 2: riconoscere i contenuti ---------------- */

typedef struct { int type; char path[700]; } output_t;
typedef struct { output_t o[MAX_OUTPUTS]; int n; int depth; } outputs_t;

static int is_pkg_file(const char *path)
{
    unsigned char m[4] = { 0 };
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    size_t r = fread(m, 1, 4, f);
    fclose(f);
    return r == 4 && m[0] == 0x7F && m[1] == 'P' && m[2] == 'K' && m[3] == 'G';
}

static void add_output(outputs_t *o, int type, const char *path)
{
    if (o->n >= MAX_OUTPUTS) return;
    o->o[o->n].type = type;
    str_copy(o->o[o->n].path, path, sizeof(o->o[0].path));
    o->n++;
}

static int is_game_dir(const char *dir)
{
    char p[800];
    path_join(p, sizeof(p), dir, "PS3_GAME/PARAM.SFO");
    return plat_exists(p);
}

typedef struct { outputs_t *o; const char *dir; } walk_t;
static void walk_dir(const char *dir, outputs_t *o);

static void walk_cb(const char *name, int is_dir, uint64_t size, void *ctx)
{
    walk_t *w = ctx;
    char p[800];
    (void)size;
    if (name[0] == '.') return;
    path_join(p, sizeof(p), w->dir, name);
    if (is_dir) {
        if (is_game_dir(p)) add_output(w->o, CONTENT_GAME, p);
        else if (w->o->depth < 6) { w->o->depth++; walk_dir(p, w->o); w->o->depth--; }
    } else if (str_ends_ci(name, ".pkg")) {
        add_output(w->o, CONTENT_PKG, p);
    } else if (str_ends_ci(name, ".iso")) {
        add_output(w->o, CONTENT_ISO, p);
    }
}

static void walk_dir(const char *dir, outputs_t *o)
{
    walk_t w = { o, dir };
    plat_list_dir(dir, walk_cb, &w);
}

/* ---------------- fase 3: sistemare i contenuti ---------------- */

static void note_add(char *note, size_t n, int *count, const char *msg)
{
    if (*count == 0) str_copy(note, msg, n);
    (*count)++;
}

static int place_outputs(qitem_t *it, outputs_t *outs, int keep_source, char *note, size_t nn, int *manual_pkgs)
{
    char err[256], final_path[760], msg[300];
    int dest = it->v.dest;
    const char *root = dest_root(dest);
    if (dest > 0 && !plat_is_dir(root)) {
        str_printf(msg, sizeof(msg), "%s %s %s", L("La destinazione", "The destination"), dest_name(dest),
                   L("non è collegata.", "is not connected."));
        set_error(it, msg);
        return -1;
    }
    inst_ctx_t c = { &g_cancel, on_progress, it, it->v.title, keep_source };
    int notes = 0;
    sbuf_t res;
    sb_init(&res);
    *manual_pkgs = 0;
    int auto_pkgs = 0;
    for (int i = 0; i < outs->n; i++) {
        output_t *o = &outs->o[i];
        int rc = -1;
        err[0] = 0;
        reset_speed();
        switch (o->type) {
        case CONTENT_PKG: {
            int to_hdd = dest == 0;
            if (!to_hdd) {
                rc = install_pkg_to_folder(o->path, root, &c, final_path, sizeof(final_path), err, sizeof(err));
                if (rc == 0) {
                    (*manual_pkgs)++;
                    str_printf(msg, sizeof(msg), "%s %s: %s", L("Pacchetto salvato su", "Package saved on"), dest_name(dest),
                               L("installalo da Package Manager › Installa pacchetti.", "install it from Package Manager › Install Package Files."));
                    note_add(note, nn, &notes, msg);
                } else if (rc == -2) {
                    to_hdd = 2; /* oltre 4 GB: si ripiega sull'HDD */
                }
            }
            if (to_hdd) {
                const char *pre = to_hdd == 2 ? L("Oltre 4 GB, salvato sull'HDD. ", "Over 4 GB, saved to the HDD. ") : "";
                if (g_settings.pkg_mode == 0) {
                    rc = install_pkg_xmb_task(o->path, &c, final_path, sizeof(final_path), err, sizeof(err));
                    if (rc == 0) {
                        auto_pkgs++;
                        str_printf(msg, sizeof(msg), "%s%s", pre, L("Verrà installato dall'XMB quando esci da SSPI (se non parte, riavvia il PS3).",
                                                                   "It will be installed by the XMB when you quit SSPI (restart the PS3 if it doesn't start)."));
                        note_add(note, nn, &notes, msg);
                    }
                } else {
                    rc = install_pkg_to_folder(o->path, plat_packages_dir(), &c, final_path, sizeof(final_path), err, sizeof(err));
                    if (rc == 0) {
                        (*manual_pkgs)++;
                        str_printf(msg, sizeof(msg), "%s%s", pre, L("Pronto in Gioco › Package Manager › Installa pacchetti › Standard.",
                                                                   "Ready in Game › Package Manager › Install Package Files › Standard."));
                        note_add(note, nn, &notes, msg);
                    }
                }
            }
            break;
        }
        case CONTENT_GAME:
            rc = install_game_folder(o->path, root, &c, final_path, sizeof(final_path), err, sizeof(err));
            if (rc == 0) {
                str_printf(msg, sizeof(msg), "%s %s/GAMES: %s", L("Gioco copiato in", "Game copied to"), root,
                           L("avvialo da webMAN MOD o multiMAN.", "launch it from webMAN MOD or multiMAN."));
                note_add(note, nn, &notes, msg);
            }
            break;
        case CONTENT_ISO:
            rc = install_iso(o->path, root, &c, final_path, sizeof(final_path), err, sizeof(err));
            if (rc == -2) rc = install_iso(o->path, plat_hdd_root(), &c, final_path, sizeof(final_path), err, sizeof(err));
            if (rc == 0) {
                char dir[300];
                str_copy(dir, final_path, sizeof(dir));
                char *s = strrchr(dir, '/');
                if (s) *s = 0;
                str_printf(msg, sizeof(msg), "%s %s: %s", L("ISO copiata in", "ISO copied to"), dir,
                           L("montala con webMAN MOD.", "mount it with webMAN MOD."));
                note_add(note, nn, &notes, msg);
            }
            break;
        case CONTENT_FILES: {
            char target[700], name[200];
            str_copy(name, it->v.title, sizeof(name));
            path_sanitize_name(name);
            str_printf(target, sizeof(target), "%s/SSPI/download/%s", root, name);
            if (plat_is_dir(o->path)) rc = move_or_copy_tree(o->path, target, install_is_usb(root), &c, err, sizeof(err));
            else {
                char file[760];
                path_join(file, sizeof(file), target, path_basename(o->path));
                rc = move_or_copy_file(o->path, file, 0, 0, &c, err, sizeof(err));
            }
            str_copy(final_path, target, sizeof(final_path));
            if (rc == 0) {
                str_printf(msg, sizeof(msg), "%s %s", L("File salvati in", "Files saved in"), target);
                note_add(note, nn, &notes, msg);
            }
            break;
        }
        }
        if (rc != 0) {
            sb_free(&res);
            if (is_cancelled(it)) return -2;
            set_error(it, err[0] ? err : L("Copia nella destinazione non riuscita.", "Could not copy to the destination."));
            return -1;
        }
        if (res.len) sb_add(&res, "\n");
        sb_add(&res, final_path);
    }
    if (notes > 1) {
        char more[32];
        str_printf(more, sizeof(more), "  (+%d)", notes - 1);
        str_cat(note, more, nn);
    }
    plat_mutex_lock(&g_lock);
    str_copy(it->results, res.data ? res.data : "", sizeof(it->results));
    it->v.pkg_count = auto_pkgs + *manual_pkgs;
    it->v.install_on_exit = auto_pkgs > 0;
    mark_dirty();
    plat_mutex_unlock(&g_lock);
    sb_free(&res);
    return 0;
}

static void finish(qitem_t *it, const char *note, int manual_pkgs)
{
    plat_mutex_lock(&g_lock);
    it->v.state = manual_pkgs > 0 ? Q_READY : Q_DONE;
    it->v.speed = 0;
    it->v.done = it->v.total;
    str_copy(it->v.note, note, sizeof(it->v.note));
    mark_dirty();
    plat_mutex_unlock(&g_lock);
    flush_save(0);
}

/* "Installa": trasforma i .pkg pronti (packages o USB) in installazioni automatiche dall'XMB */
static void install_existing(qitem_t *it)
{
    char list[2048], err[256], final_path[760], out[2048] = "";
    str_copy(list, it->results, sizeof(list));
    set_state(it, Q_INSTALLING);
    int ok = 0;
    char *save = NULL;
    for (char *p = strtok_r(list, "\n", &save); p; p = strtok_r(NULL, "\n", &save)) {
        if (!str_ends_ci(p, ".pkg") || !plat_exists(p)) continue;
        inst_ctx_t c = { &g_cancel, on_progress, it, it->v.title, install_is_usb(p) };
        if (install_pkg_xmb_task(p, &c, final_path, sizeof(final_path), err, sizeof(err)) != 0) {
            if (is_cancelled(it)) return;
            set_error(it, err);
            return;
        }
        if (out[0]) str_cat(out, "\n", sizeof(out));
        str_cat(out, final_path, sizeof(out));
        ok++;
    }
    plat_mutex_lock(&g_lock);
    it->install_requested = 0;
    if (ok) {
        str_copy(it->results, out, sizeof(it->results));
        it->v.install_on_exit = 1;
        it->v.state = Q_DONE;
        str_copy(it->v.note, L("Verrà installato dall'XMB quando esci da SSPI (se non parte, riavvia il PS3).",
                               "It will be installed by the XMB when you quit SSPI (restart the PS3 if it doesn't start)."), sizeof(it->v.note));
    } else {
        it->v.state = Q_ERROR;
        str_copy(it->v.error, L("Il pacchetto non è più nella sua cartella.", "The package is no longer in its folder."), sizeof(it->v.error));
    }
    mark_dirty();
    plat_mutex_unlock(&g_lock);
    flush_save(0);
}

static void process(qitem_t *it)
{
    char dir[600], files[4096], err[256], note[300] = "";
    if (it->install_requested) { install_existing(it); return; }
    if (choose_staging(it) != 0) return;
    item_dir(it, dir, sizeof(dir));
    if (plat_mkdirs(dir) != 0 && !plat_is_dir(dir)) {
        set_error(it, L("Impossibile creare la cartella di lavoro", "Could not create the staging folder"));
        return;
    }
    /* spazio libero nell'area di lavoro */
    if (it->expected && !it->v.local) {
        uint64_t free_b = plat_free_space(dir);
        uint64_t need = it->expected;
        if (archive_type(it->v.file_name) != ARC_NONE) need *= 2;
        int64_t have = 0;
        char part[700];
        str_printf(part, sizeof(part), "%s/%s.part", dir, it->v.file_name);
        have = plat_file_size(part);
        if (have > 0 && (uint64_t)have < need) need -= (uint64_t)have;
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

    if (acquire_files(it, dir, files, sizeof(files)) != 0) return;

    /* verifica SHA-256 (solo file singoli) */
    if (it->sha256[0] && !strchr(files, '\n')) {
        set_state(it, Q_VERIFYING);
        reset_speed();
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

    char first[1024];
    str_copy(first, files, sizeof(first));
    char *nl = strchr(first, '\n');
    if (nl) *nl = 0;
    int arc = archive_type(first);
    if (arc == ARC_RAR && archive_is_secondary_volume(first)) {
        char tmp[4096];
        str_copy(tmp, files, sizeof(tmp));
        char *save = NULL;
        for (char *p = strtok_r(tmp, "\n", &save); p; p = strtok_r(NULL, "\n", &save))
            if (!archive_is_secondary_volume(p)) { str_copy(first, p, sizeof(first)); break; }
    }

    outputs_t *outs = calloc(1, sizeof(outputs_t));
    if (!outs) { set_error(it, L("Memoria insufficiente", "Out of memory")); return; }
    char extracted[700];
    path_join(extracted, sizeof(extracted), dir, "extracted");
    if (arc != ARC_NONE) {
        set_state(it, Q_EXTRACTING);
        reset_speed();
        if (extract_archive(first, extracted, it->password, &g_cancel, on_extract, it, err, sizeof(err)) != 0) {
            free(outs);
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
        if (is_game_dir(extracted)) add_output(outs, CONTENT_GAME, extracted);
        else walk_dir(extracted, outs);
        if (!outs->n) add_output(outs, CONTENT_FILES, extracted);
    } else if (str_ends_ci(first, ".pkg") || is_pkg_file(first)) {
        add_output(outs, CONTENT_PKG, first);
    } else if (str_ends_ci(first, ".iso")) {
        add_output(outs, CONTENT_ISO, first);
    } else {
        add_output(outs, CONTENT_FILES, first);
    }

    set_state(it, Q_INSTALLING);
    plat_mutex_lock(&g_lock);
    it->v.total = 0;
    plat_mutex_unlock(&g_lock);
    int manual = 0;
    int rc = place_outputs(it, outs, it->v.local && arc == ARC_NONE, note, sizeof(note), &manual);
    free(outs);
    if (rc != 0) return;

    /* pulizia dell'area di lavoro */
    dir_remove_recursive(dir);
    finish(it, note, manual);
}

static void worker(void *arg)
{
    (void)arg;
    while (!g_quit) {
        /* rimozioni richieste dall'interfaccia: file cancellati qui, non nel thread UI */
        for (;;) {
            qitem_t *rm = NULL;
            plat_mutex_lock(&g_lock);
            for (int i = 0; i < g_n; i++)
                if (g_items[i]->remove_requested && g_items[i]->v.id != g_current) {
                    rm = g_items[i];
                    memmove(&g_items[i], &g_items[i + 1], sizeof(qitem_t *) * (size_t)(g_n - i - 1));
                    g_n--;
                    mark_dirty();
                    break;
                }
            plat_mutex_unlock(&g_lock);
            if (!rm) break;
            char dir[600];
            item_dir(rm, dir, sizeof(dir));
            if (dir[0] && plat_exists(dir)) dir_remove_recursive(dir);
            free_item(rm);
        }

        qitem_t *it = NULL;
        plat_mutex_lock(&g_lock);
        for (int i = 0; i < g_n; i++)
            if (g_items[i]->v.state == Q_QUEUED && !g_items[i]->remove_requested) { it = g_items[i]; break; }
        if (it) {
            g_current = it->v.id;
            g_cancel = 0;
            it->pause_requested = 0;
        }
        plat_mutex_unlock(&g_lock);
        flush_save(0);
        if (!it) { plat_sleep_ms(250); continue; }

        process(it);

        plat_mutex_lock(&g_lock);
        g_current = 0;
        g_cancel = 0;
        if (it->v.state == Q_DOWNLOADING || it->v.state == Q_VERIFYING || it->v.state == Q_EXTRACTING ||
            it->v.state == Q_INSTALLING) {
            /* interrotto senza richiesta esplicita (uscita dall'app) */
            it->v.state = g_quit ? Q_QUEUED : Q_PAUSED;
            it->v.speed = 0;
        }
        mark_dirty();
        plat_mutex_unlock(&g_lock);
        flush_save(0);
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
    g_worker_done = 0;
    plat_thread_start(worker_entry, NULL, "sspi_queue", 1024);
}

void queue_shutdown(void)
{
    /* salva subito lo stato (gli elementi in corso tornano in coda) e non far
     * aspettare l'uscita all'XMB: al massimo mezzo secondo per il thread */
    flush_save(1);
    g_quit = 1;
    g_cancel = 1;
    for (int i = 0; i < 10 && !g_worker_done; i++) plat_sleep_ms(50);
    flush_save(1);
}
