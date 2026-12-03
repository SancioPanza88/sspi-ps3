/* Interfaccia di SSPI PS3: schede Cerca / Download / Libreria / Impostazioni.
 * Ricalca la struttura di SearchWindow di SSPI PS4 (barra superiore con L1/R1,
 * barra inferiore con i comandi del controller), adattata al pad del PS3. */
#include "ui.h"
#include "gfx.h"
#include "platform.h"
#include "util.h"
#include "settings.h"
#include "sources.h"
#include "queue.h"
#include "library.h"
#include "http.h"
#include "extract.h"
#include "pair.h"
#include "qrcodegen.h"
#include "install.h"
#include "cover.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>

#ifndef SSPI_VERSION
#define SSPI_VERSION "1.0.0"
#endif
#ifndef SSPI_BUILD
#define SSPI_BUILD "local"
#endif

enum { TAB_SEARCH, TAB_DOWNLOADS, TAB_LIBRARY, TAB_SETTINGS, TAB_COUNT };
enum { OV_NONE, OV_DETAILS, OV_SOURCES, OV_USB, OV_ABOUT };

/* glifi dei pulsanti */
enum { G_CROSS, G_CIRCLE, G_SQUARE, G_TRIANGLE, G_L1, G_R1, G_L2, G_R2, G_START, G_SELECT, G_DPAD };

typedef struct { int glyph; const char *label; } hint_t;

/* ---------------- stato ---------------- */

static int tab = TAB_SEARCH;
static int overlay = OV_NONE;
static uint32_t prev_held, pressed;
static uint64_t repeat_at;
static uint32_t repeat_btn;
static uint64_t now_ms;
static int frame_no;

/* ricerca */
static char query[256];
static result_t *results;
static int nresults, results_gen = -1, results_region = -1;
static char results_query[256] = "\x01";
static int sel_search = -1, scroll_search;

/* dettagli */
static result_t detail;
typedef struct { title_t *t; pkg_entry_t *p; } detail_row_t;
static detail_row_t drows[256];
static int ndrows, sel_detail, scroll_detail;

/* download */
static qview_t *qv;
static int nqv, sel_dl, scroll_dl, dl_filter;
static int qv_index[256], nqv_vis;

/* libreria */
static int sel_lib, scroll_lib;

/* impostazioni */
static int sel_set;

/* sorgenti */
static int sel_src, scroll_src;

/* USB */
typedef struct { char path[512]; char name[160]; uint64_t size; int dev; int kind; } usb_file_t;
enum { UF_PKG, UF_ARCHIVE, UF_CATALOG, UF_ISO };
static usb_file_t *usb_files;
static int nusb, sel_usb, scroll_usb;

/* tastiera */
typedef void (*kb_done_fn)(const char *text);
static struct {
    int open;
    char title[96];
    char text[1024];
    int row, col, shift;
    kb_done_fn done;
} kb;

/* dialogo */
typedef void (*dlg_fn)(int choice, void *arg);
static struct {
    int open;
    char title[96], msg[400];
    const char *opt[2];
    int nopt, sel;
    dlg_fn fn;
    void *arg;
} dlg;

/* notifiche */
typedef struct { char msg[200]; uint32_t color; uint64_t until; } toast_t;
static toast_t toasts[4];
static int ntoasts;

/* lavori in background sui cataloghi: download, importazione da USB, caricamento all'avvio.
 * Un solo thread li esegue in ordine; il thread UI applica i risultati (operazione rapida). */
enum { JOB_FETCH, JOB_FILE, JOB_LOAD };
typedef struct {
    int kind, started, quiet;
    char url[512], src[512], tmp[512], sid[64], err[256];
    int rc;
    source_t parsed;
    volatile int done;
} job_t;
#define MAX_JOBS 48
static job_t *jobs[MAX_JOBS];
static int njobs;
static plat_mutex_t job_lock;
static volatile int bg_quit;

/* informazioni aggiornate dal thread "info" */
static volatile uint64_t info_free_hdd;
static volatile int info_pending, info_usb_mask, info_ready;
static char fw[32];

/* stato della coda calcolato a ogni aggiornamento */
static int q_active, q_working;
static int detail_gen = -1, detail_dest;
static uint64_t next_redraw;
static int force_redraw = 1;
static uint32_t *bg_cache;

/* QR */
static uint8_t qr_code[qrcodegen_BUFFER_LEN_MAX];
static char qr_text[256];
static int qr_ok;

/* ---------------- utilità ---------------- */

void ui_toast(const char *msg, uint32_t color)
{
    if (ntoasts == 4) { memmove(&toasts[0], &toasts[1], sizeof(toast_t) * 3); ntoasts--; }
    str_copy(toasts[ntoasts].msg, msg, sizeof(toasts[0].msg));
    toasts[ntoasts].color = color;
    toasts[ntoasts].until = now_ms + 3500;
    ntoasts++;
}

static int btn(uint32_t b) { return (pressed & b) != 0; }

static void dialog_open(const char *title, const char *msg, const char *yes, const char *no, dlg_fn fn, void *arg)
{
    memset(&dlg, 0, sizeof(dlg));
    dlg.open = 1;
    str_copy(dlg.title, title, sizeof(dlg.title));
    str_copy(dlg.msg, msg, sizeof(dlg.msg));
    dlg.opt[0] = yes;
    dlg.opt[1] = no;
    dlg.nopt = no ? 2 : 1;
    dlg.sel = 0;
    dlg.fn = fn;
    dlg.arg = arg;
}

static void keyboard_open(const char *title, const char *initial, kb_done_fn done)
{
    memset(&kb, 0, sizeof(kb));
    kb.open = 1;
    str_copy(kb.title, title, sizeof(kb.title));
    str_copy(kb.text, initial ? initial : "", sizeof(kb.text));
    kb.row = 1;
    kb.done = done;
}

/* lista scorrevole: mantiene la selezione visibile */
static void list_nav_ex(int *sel, int *scroll, int count, int visible, int allow_minus1, int page_lr)
{
    int lo = allow_minus1 ? -1 : 0;
    if (count <= 0) { *sel = lo; *scroll = 0; return; }
    if (btn(BTN_DOWN)) (*sel)++;
    if (btn(BTN_UP)) (*sel)--;
    if (btn(BTN_RIGHT) && page_lr) *sel += visible;
    if (btn(BTN_LEFT) && page_lr) *sel -= visible;
    *sel = CLAMP(*sel, lo, count - 1);
    if (*sel >= 0) {
        if (*sel < *scroll) *scroll = *sel;
        if (*sel >= *scroll + visible) *scroll = *sel - visible + 1;
    } else {
        *scroll = 0;
    }
    *scroll = CLAMP(*scroll, 0, MAX(0, count - visible));
}

static void list_nav(int *sel, int *scroll, int count, int visible, int allow_minus1)
{
    list_nav_ex(sel, scroll, count, visible, allow_minus1, !allow_minus1);
}

/* ---------------- disegno di base ---------------- */

static int draw_glyph_btn(int x, int cy, int g)
{
    int enter_circle = plat_enter_is_circle();
    if (enter_circle) { if (g == G_CROSS) g = G_CIRCLE; else if (g == G_CIRCLE) g = G_CROSS; }
    float r = 12.0f, cx = x + r;
    switch (g) {
    case G_CROSS:
        gfx_ring(cx, cy, r, 1.6f, COL_TEXT2, 255);
        gfx_line(cx - 5, cy - 5, cx + 5, cy + 5, 2.0f, COL_BTN_CROSS, 255);
        gfx_line(cx + 5, cy - 5, cx - 5, cy + 5, 2.0f, COL_BTN_CROSS, 255);
        return 24;
    case G_CIRCLE:
        gfx_ring(cx, cy, r, 1.6f, COL_TEXT2, 255);
        gfx_ring(cx, cy, 6.0f, 2.0f, COL_BTN_CIRCLE, 255);
        return 24;
    case G_SQUARE:
        gfx_ring(cx, cy, r, 1.6f, COL_TEXT2, 255);
        gfx_rrect_outline((int)cx - 5, cy - 5, 11, 11, 1, 2, COL_BTN_SQUARE, 255);
        return 24;
    case G_TRIANGLE:
        gfx_ring(cx, cy, r, 1.6f, COL_TEXT2, 255);
        gfx_line(cx, cy - 6, cx + 6, cy + 4.5f, 1.8f, COL_BTN_TRI, 255);
        gfx_line(cx + 6, cy + 4.5f, cx - 6, cy + 4.5f, 1.8f, COL_BTN_TRI, 255);
        gfx_line(cx - 6, cy + 4.5f, cx, cy - 6, 1.8f, COL_BTN_TRI, 255);
        return 24;
    case G_DPAD: {
        gfx_rrect(x + 8, cy - 11, 8, 22, 2, COL_TEXT2, 255);
        gfx_rrect(x + 1, cy - 4, 22, 8, 2, COL_TEXT2, 255);
        return 24;
    }
    default: {
        const char *t = g == G_L1 ? "L1" : g == G_R1 ? "R1" : g == G_L2 ? "L2" : g == G_R2 ? "R2" : g == G_START ? "START" : "SELECT";
        int w = gfx_text_w(FONT_SMALL, t) + 12;
        gfx_rrect_outline(x, cy - 11, w, 22, 6, 2, COL_TEXT2, 255);
        gfx_text(FONT_SMALL, x + 6, cy - 9, t, COL_TEXT, 255);
        return w;
    }
    }
}

static int hints_width(const hint_t *h, int n)
{
    int w = 0;
    for (int i = 0; i < n; i++) {
        int gw = (h[i].glyph >= G_L1 && h[i].glyph <= G_SELECT)
                     ? gfx_text_w(FONT_SMALL, h[i].glyph == G_START ? "START" : h[i].glyph == G_SELECT ? "SELECT" : "L1") + 12
                     : 24;
        w += gw + 8 + gfx_text_w(FONT_BODY, h[i].label) + 22;
    }
    return w - 22;
}

static void draw_hints(int cx, int cy, const hint_t *h, int n)
{
    int x = cx - hints_width(h, n) / 2;
    for (int i = 0; i < n; i++) {
        x += draw_glyph_btn(x, cy, h[i].glyph) + 8;
        x += gfx_text(FONT_BODY, x, cy - 11, h[i].label, COL_TEXT, 255) + 22;
    }
}

static void spinner(int cx, int cy, int r, uint32_t c)
{
    int phase = (int)(now_ms / 90) % 8;
    for (int i = 0; i < 8; i++) {
        float a = (float)i * 3.14159f / 4.0f;
        int alpha = 40 + ((i - phase + 8) % 8) * 26;
        gfx_circle(cx + cosf(a) * r, cy + sinf(a) * r, 2.6f, c, alpha);
    }
}

static void progress_bar(int x, int y, int w, int h, double frac, uint32_t c)
{
    gfx_rrect(x, y, w, h, h / 2, COL_TRACK, 255);
    if (frac > 0) {
        int fw_ = (int)(w * CLAMP(frac, 0.0, 1.0));
        if (fw_ < h) fw_ = h;
        gfx_rrect(x, y, fw_, h, h / 2, c, 255);
    }
}

static void card(int x, int y, int w, int h, int selected)
{
    if (selected) {
        gfx_rrect(x, y, w, h, 10, COL_CARD_SEL, 255);
        gfx_rrect_outline(x, y, w, h, 10, 2, COL_BORDER_SEL, 255);
    } else {
        gfx_rrect(x, y, w, h, 10, COL_CARD, 255);
    }
}

static void chip(int x, int y, const char *text, uint32_t fg, uint32_t bg)
{
    int w = gfx_text_w(FONT_SMALL, text) + 16;
    gfx_rrect(x, y, w, 24, 12, bg, 255);
    gfx_text(FONT_SMALL, x + 8, y + 3, text, fg, 255);
}

static int chip_w(const char *text) { return gfx_text_w(FONT_SMALL, text) + 16; }

static void scrollbar(int x, int y, int h, int first, int visible, int total)
{
    if (total <= visible) return;
    gfx_rrect(x, y, 4, h, 2, COL_LINE, 255);
    int th = MAX(30, h * visible / total);
    int ty = y + (h - th) * first / MAX(1, total - visible);
    gfx_rrect(x, ty, 4, th, 2, COL_TEXT3, 255);
}

static void empty_state(const char *title, const char *msg)
{
    gfx_image(&g_logo_big, SCREEN_W / 2 - 75, 210, 70);
    gfx_text_center(FONT_LARGE, SCREEN_W / 2, 380, title, COL_TEXT, 255);
    gfx_text_center(FONT_BODY, SCREEN_W / 2, 428, msg, COL_TEXT2, 255);
}

/* ---------------- attività in background ---------------- */

static void job_run(job_t *j)
{
    http_opts_t o = { (volatile int *)&bg_quit, NULL, NULL, 0 };
    uint64_t total = 0;
    const char *path = j->tmp;
    switch (j->kind) {
    case JOB_FETCH:
        j->rc = http_download(j->url, j->tmp, 0, &o, &total, j->err, sizeof(j->err));
        if (j->rc != HTTP_OK) return;
        break;
    case JOB_FILE:
        if (file_copy(j->src, j->tmp, NULL, NULL, NULL) != 0) {
            j->rc = -1;
            str_copy(j->err, L("Lettura del file non riuscita", "Could not read the file"), sizeof(j->err));
            return;
        }
        break;
    default:
        path = j->src;
    }
    j->rc = sources_parse_file(path, &j->parsed, j->err, sizeof(j->err)) == 0 ? 0 : -2;
}

static void job_thread(void *arg)
{
    (void)arg;
    while (!bg_quit) {
        job_t *j = NULL;
        plat_mutex_lock(&job_lock);
        for (int i = 0; i < njobs; i++) if (!jobs[i]->started) { j = jobs[i]; j->started = 1; break; }
        plat_mutex_unlock(&job_lock);
        if (!j) { plat_sleep_ms(100); continue; }
        job_run(j);
        j->done = 1;
    }
}

static job_t *job_add(int kind)
{
    if (njobs >= MAX_JOBS) { ui_toast(L("Troppe operazioni in corso", "Too many operations running"), COL_WARN); return NULL; }
    job_t *j = calloc(1, sizeof(job_t));
    if (!j) return NULL;
    j->kind = kind;
    char name[48];
    str_printf(name, sizeof(name), "catalog_%u.tmp", (unsigned)(rand_u32() % 10000000));
    path_join(j->tmp, sizeof(j->tmp), plat_data_dir(), name);
    return j;
}

static void job_push(job_t *j)
{
    plat_mutex_lock(&job_lock);
    jobs[njobs++] = j;
    plat_mutex_unlock(&job_lock);
    force_redraw = 1;
}

static void start_source_download(const char *url, const char *sid)
{
    job_t *j = job_add(JOB_FETCH);
    if (!j) return;
    str_copy(j->url, url, sizeof(j->url));
    str_copy(j->sid, sid ? sid : "", sizeof(j->sid));
    job_push(j);
}

static void start_source_file(const char *path)
{
    job_t *j = job_add(JOB_FILE);
    if (!j) return;
    str_copy(j->src, path, sizeof(j->src));
    job_push(j);
}

static void start_source_load(int i)
{
    job_t *j = job_add(JOB_LOAD);
    if (!j) return;
    sources_catalog_path(i, j->src, sizeof(j->src));
    str_copy(j->sid, sources_get(i)->id, sizeof(j->sid));
    j->quiet = 1;
    job_push(j);
}

static int poll_jobs(void)
{
    int changed = 0;
    for (int i = 0; i < njobs; i++) {
        job_t *j = jobs[i];
        if (!j->done) continue;
        char msg[300], err[256];
        int replace = j->sid[0] ? sources_find_id(j->sid) : -1;
        if (j->rc == 0) {
            if (j->sid[0] && replace < 0) {
                sources_discard(&j->parsed); /* sorgente rimossa nel frattempo */
            } else {
                int idx = sources_commit(&j->parsed, j->kind == JOB_LOAD ? j->src : j->tmp, j->kind != JOB_LOAD,
                                         j->kind == JOB_FETCH ? j->url : (replace >= 0 ? sources_get(replace)->url : ""),
                                         replace, err, sizeof(err));
                if (idx >= 0 && !j->quiet) {
                    source_t *s = sources_get(idx);
                    str_printf(msg, sizeof(msg), "%s: %s (%d %s)", L("Sorgente pronta", "Source ready"), s->name, s->ntitles, L("titoli", "titles"));
                    ui_toast(msg, COL_OK);
                } else if (idx < 0) {
                    ui_toast(err, COL_ERR);
                }
            }
        } else {
            if (j->kind == JOB_FETCH) str_printf(msg, sizeof(msg), "%s: %s", L("Download sorgente fallito", "Source download failed"), j->err);
            else str_printf(msg, sizeof(msg), "%s: %s", L("Catalogo non valido", "Invalid catalog"), j->err);
            ui_toast(msg, COL_ERR);
            if (replace >= 0) str_copy(sources_get(replace)->error, j->err, sizeof(sources_get(replace)->error));
        }
        if (j->kind != JOB_LOAD) plat_unlink(j->tmp);
        plat_mutex_lock(&job_lock);
        memmove(&jobs[i], &jobs[i + 1], sizeof(job_t *) * (size_t)(njobs - i - 1));
        njobs--;
        plat_mutex_unlock(&job_lock);
        free(j);
        i--;
        changed = 1;
    }
    char url[512], note[200];
    while (pair_take_source(url, sizeof(url))) {
        ui_toast(L("Sorgente ricevuta dal telefono, download in corso…", "Source received from phone, downloading…"), COL_ACCENT);
        start_source_download(url, NULL);
        changed = 1;
    }
    while (pair_take_notice(note, sizeof(note))) { ui_toast(note, COL_OK); changed = 1; }
    return changed;
}

static void refresh_all_sources(void)
{
    int n = 0;
    for (int i = 0; i < sources_count(); i++) {
        source_t *s = sources_get(i);
        if (s->url[0]) { start_source_download(s->url, s->id); n++; }
    }
    if (!n) ui_toast(L("Nessuna sorgente da aggiornare", "No source to refresh"), COL_TEXT2);
    else ui_toast(L("Aggiornamento sorgenti…", "Refreshing sources…"), COL_ACCENT);
}

/* spazio libero, chiavette collegate e installazioni in attesa: letti fuori dal thread UI */
static void info_thread(void *arg)
{
    (void)arg;
    while (!bg_quit) {
        int mask = 0;
        for (int i = 0; i < plat_usb_count(); i++) if (plat_is_dir(plat_usb_root(i))) mask |= 1 << i;
        info_usb_mask = mask;
        info_free_hdd = plat_free_space(plat_hdd_root());
        info_pending = install_pending_tasks();
        info_ready = 1;
        for (int i = 0; i < 30 && !bg_quit; i++) plat_sleep_ms(100);
    }
}

static int usb_present(int dest) { return dest <= 0 || (info_usb_mask & (1 << (dest - 1))); }

/* ---------------- barra superiore e inferiore ---------------- */

static const char *tab_name(int t)
{
    switch (t) {
    case TAB_SEARCH: return L("Cerca", "Search");
    case TAB_DOWNLOADS: return L("Download", "Downloads");
    case TAB_LIBRARY: return L("Libreria", "Library");
    default: return L("Impostazioni", "Settings");
    }
}

static void draw_topbar(void)
{
    gfx_rect(0, 0, SCREEN_W, 84, COL_BAR);
    gfx_rect(0, 84, SCREEN_W, 1, COL_LINE);
    gfx_image(&g_logo_small, 40, 22, 255);
    gfx_text(FONT_MEDIUM, 90, 22, "SSPI", COL_TEXT, 255);
    gfx_text(FONT_SMALL, 90 + gfx_text_w(FONT_MEDIUM, "SSPI") + 6, 28, "PS3", COL_ACCENT, 255);

    /* schede */
    int total = 0, gap = 54;
    for (int i = 0; i < TAB_COUNT; i++) total += gfx_text_w(FONT_MEDIUM, tab_name(i)) + (i ? gap : 0);
    int x = SCREEN_W / 2 - total / 2;
    draw_glyph_btn(x - 60, 42, G_L1);
    for (int i = 0; i < TAB_COUNT; i++) {
        const char *n = tab_name(i);
        int w = gfx_text_w(FONT_MEDIUM, n);
        int active = i == tab;
        gfx_text(FONT_MEDIUM, x, 28, n, active ? COL_TEXT : COL_TEXT3, 255);
        if (i == TAB_DOWNLOADS) {
            int act = q_active;
            if (act > 0) {
                char c[8];
                str_printf(c, sizeof(c), "%d", act);
                int cw = MAX(20, gfx_text_w(FONT_SMALL, c) + 10);
                gfx_rrect(x + w + 4, 20, cw, 20, 10, COL_ACCENT, 255);
                gfx_text_center(FONT_SMALL, x + w + 4 + cw / 2, 21, c, 0xFFFFFF, 255);
            }
        }
        if (active) gfx_rect(x - 14, 82, w + 28, 3, COL_ACCENT);
        x += w + gap;
    }
    draw_glyph_btn(x - gap + 26, 42, G_R1);

    /* stato a destra */
    char st[96];
    if (njobs > 0) {
        spinner(SCREEN_W - 52, 42, 9, COL_ACCENT);
        gfx_text_right(FONT_SMALL, SCREEN_W - 70, 32, L("Caricamento sorgenti", "Loading sources"), COL_TEXT2, 255);
    } else {
        str_printf(st, sizeof(st), "%d %s · %d %s", sources_enabled_count(),
                   sources_enabled_count() == 1 ? L("sorgente", "source") : L("sorgenti", "sources"),
                   sources_total_titles(), L("titoli", "titles"));
        gfx_text_right(FONT_SMALL, SCREEN_W - 40, 32, st, COL_TEXT2, 255);
    }
}

static void draw_footer(const char *screen, const hint_t *h, int n)
{
    gfx_rect(0, SCREEN_H - 66, SCREEN_W, 66, COL_BAR);
    gfx_rect(0, SCREEN_H - 66, SCREEN_W, 1, COL_LINE);
    gfx_text(FONT_BODY, 40, SCREEN_H - 44, screen, COL_TEXT, 255);
    draw_hints(SCREEN_W / 2 + 20, SCREEN_H - 33, h, n);
    char v[64], b[16];
    str_copy(b, SSPI_BUILD, sizeof(b));
    if (strlen(b) > 12) b[12] = 0;
    str_printf(v, sizeof(v), "PS3 %s / %s", SSPI_VERSION, b);
    gfx_text_right(FONT_SMALL, SCREEN_W - 40, SCREEN_H - 41, v, COL_TEXT3, 255);
}

/* ---------------- scheda Cerca ---------------- */

static void update_results(void)
{
    if (results_gen == sources_generation() && results_region == g_settings.region && !strcmp(results_query, query)) return;
    free(results);
    results = NULL;
    nresults = sources_search(query, g_settings.region, &results);
    results_gen = sources_generation();
    results_region = g_settings.region;
    str_copy(results_query, query, sizeof(results_query));
    sel_search = nresults > 0 ? MIN(MAX(sel_search, 0), nresults - 1) : -1;
    if (query[0] && nresults > 0) sel_search = 0;
    scroll_search = 0;
}

static void open_details(const result_t *r)
{
    detail = *r;
    ndrows = 0;
    static const char *order[] = { "base", "update", "dlc", "theme", "homebrew", "unknown", "file" };
    for (size_t k = 0; k < ARRAY_LEN(order); k++)
        for (int v = 0; v < detail.nv; v++)
            for (int p = 0; p < detail.v[v]->npkgs && ndrows < 256; p++) {
                pkg_entry_t *pk = &detail.v[v]->pkgs[p];
                int known = 0;
                for (size_t q = 0; q < ARRAY_LEN(order); q++) if (!strcmp(pk->kind, order[q])) known = 1;
                if (strcmp(pk->kind, order[k]) && !(k == 5 && !known)) continue;
                drows[ndrows].t = detail.v[v];
                drows[ndrows].p = pk;
                ndrows++;
            }
    sel_detail = 0;
    scroll_detail = 0;
    overlay = OV_DETAILS;
    cover_request(detail.v[0]->title_id, detail.v[0]->cover);
    detail_gen = sources_generation();
    detail_dest = usb_present(g_settings.dest) ? g_settings.dest : 0;
}

/* descrizione breve della destinazione */
static void dest_label(int dest, char *out, size_t n)
{
    if (dest <= 0) str_printf(out, n, "HDD · %s", g_settings.pkg_mode == 0 ? L("installazione automatica", "automatic install")
                                                                            : L("Package Manager", "Package Manager"));
    else str_printf(out, n, "%s%s", dest_name(dest), usb_present(dest) ? "" : L(" (scollegata)", " (unplugged)"));
}

/* passa alla destinazione successiva tra HDD e chiavette collegate */
static int next_dest(int dest)
{
    for (int i = 1; i <= 9; i++) {
        int d = (dest + i) % 9;
        if (usb_present(d)) return d;
    }
    return 0;
}

static void search_done(const char *text)
{
    str_copy(query, text, sizeof(query));
    str_trim(query);
    sel_search = 0;
}

static void add_source_done(const char *text)
{
    char url[512];
    str_copy(url, text, sizeof(url));
    str_trim(url);
    if (!str_starts(url, "http://") && !str_starts(url, "https://")) {
        ui_toast(L("L'indirizzo deve iniziare con http:// o https://", "The address must start with http:// or https://"), COL_ERR);
        return;
    }
    ui_toast(L("Download del catalogo…", "Downloading catalog…"), COL_ACCENT);
    start_source_download(url, NULL);
}

static void search_input(void)
{
    update_results();
    if (btn(BTN_L2)) {
        g_settings.region = (g_settings.region + 1) % settings_region_count();
        settings_save();
    }
    if (btn(BTN_SQUARE)) keyboard_open(L("Cerca per titolo o Title ID", "Search by title or Title ID"), query, search_done);
    if (btn(BTN_TRIANGLE)) refresh_all_sources();
    if (btn(BTN_SELECT) && query[0]) { query[0] = 0; sel_search = -1; }
    list_nav(&sel_search, &scroll_search, nresults, 6, 1);
    if (btn(BTN_OK)) {
        if (sel_search < 0) keyboard_open(L("Cerca per titolo o Title ID", "Search by title or Title ID"), query, search_done);
        else if (sel_search < nresults) open_details(&results[sel_search]);
    }
}

static void draw_search(void)
{
    update_results();
    int x = 160, w = SCREEN_W - 320;
    /* campo di ricerca */
    int fy = 108;
    if (sel_search < 0) {
        gfx_rrect(x, fy, w, 54, 27, COL_CARD_SEL, 255);
        gfx_rrect_outline(x, fy, w, 54, 27, 2, COL_BORDER_SEL, 255);
    } else {
        gfx_rrect(x, fy, w, 54, 27, COL_CARD, 255);
    }
    /* lente */
    gfx_ring(x + 34, fy + 25, 9, 2.2f, COL_TEXT2, 255);
    gfx_line(x + 41, fy + 32, x + 48, fy + 39, 2.6f, COL_TEXT2, 255);
    if (query[0]) gfx_text_fit(FONT_MEDIUM, x + 64, fy + 14, query, w - 300, COL_TEXT, 255);
    else gfx_text(FONT_MEDIUM, x + 64, fy + 14, L("Cerca per titolo o Title ID", "Search by title or Title ID"), COL_TEXT3, 255);
    char reg[64];
    str_printf(reg, sizeof(reg), "%s: %s", L("Regione", "Region"), settings_region_name(g_settings.region));
    int rw = chip_w(reg);
    chip(x + w - rw - 60, fy + 15, reg, COL_TEXT, COL_TRACK);
    draw_glyph_btn(x + w - 52, fy + 27, G_L2);

    if (sources_count() == 0) {
        empty_state(L("Nessuna sorgente installata", "No package source installed"),
                    L("Aggiungi un catalogo da Impostazioni › Sorgenti, dalla USB o dal telefono.",
                      "Add a catalog from Settings › Sources, from USB or from your phone."));
        return;
    }
    char info[128];
    if (query[0]) str_printf(info, sizeof(info), "%d %s \"%s\"", nresults, L("risultati per", "results for"), query);
    else str_printf(info, sizeof(info), "%s · %d %s", L("Tutti i titoli", "All titles"), nresults, L("titoli", "titles"));
    gfx_text(FONT_SMALL, x + 8, fy + 66, info, COL_TEXT3, 255);

    if (nresults == 0) {
        gfx_text_center(FONT_MEDIUM, SCREEN_W / 2, 330, L("Nessun risultato", "No results"), COL_TEXT2, 255);
        gfx_text_center(FONT_BODY, SCREEN_W / 2, 370, L("Prova con meno parole o con il Title ID (es. NPUB30001).",
                                                         "Try fewer words or the Title ID (e.g. NPUB30001)."), COL_TEXT3, 255);
        return;
    }
    int y = 196, rh = 70;
    for (int i = scroll_search; i < nresults && i < scroll_search + 6; i++) {
        result_t *r = &results[i];
        title_t *t = r->v[0];
        int s = i == sel_search;
        card(x, y, w, rh - 8, s);
        gfx_text_fit(FONT_MEDIUM, x + 22, y + 8, t->name, w - 300, COL_TEXT, 255);
        char sub[200];
        source_t *src = sources_get(t->source);
        str_printf(sub, sizeof(sub), "%s%s%s  ·  %d %s%s%s", t->title_id, r->regions[0] ? "  ·  " : "", r->regions,
                   r->npkgs, r->npkgs == 1 ? L("pacchetto", "package") : L("pacchetti", "packages"),
                   src ? "  ·  " : "", src ? src->name : "");
        gfx_text_fit(FONT_SMALL, x + 22, y + 37, sub, w - 300, COL_TEXT2, 255);
        const lib_entry_t *le = library_find(t->title_id);
        if (le) {
            char b[48];
            str_printf(b, sizeof(b), "%s %s", L("Installato", "Installed"), le->version);
            int cw = chip_w(b);
            chip(x + w - cw - 20, y + 19, b, COL_OK, 0x1E3328);
        }
        y += rh;
    }
    scrollbar(x + w + 14, 196, 6 * rh - 8, scroll_search, 6, nresults);
}

/* ---------------- dettagli ---------------- */

static int queue_pkg(const title_t *t, const pkg_entry_t *p, int quiet)
{
    if (queue_find_by_url(p->url)) {
        if (!quiet) ui_toast(L("Già in coda", "Already queued"), COL_WARN);
        return 0;
    }
    qrequest_t r;
    memset(&r, 0, sizeof(r));
    r.title = t->name;
    r.title_id = t->title_id;
    r.kind = p->kind;
    r.label = p->label ? p->label : (p->version ? p->version : "");
    r.urls[0] = p->url;
    r.nurls = 1;
    r.file_name = p->file_name;
    r.sha256 = p->sha256;
    r.password = p->password;
    r.size = p->size;
    r.dest = detail_dest;
    if (!queue_add(&r)) { ui_toast(L("Coda piena", "Queue is full"), COL_ERR); return 0; }
    force_redraw = 1;
    if (!quiet) {
        char m[200];
        str_printf(m, sizeof(m), "%s: %s → %s", L("Aggiunto alla coda", "Added to queue"), pkg_kind_label(p->kind), dest_name(detail_dest));
        ui_toast(m, COL_OK);
    }
    return 1;
}

static void details_input(void)
{
    if (btn(BTN_BACK)) { cover_request(NULL, NULL); overlay = OV_NONE; return; }
    list_nav(&sel_detail, &scroll_detail, ndrows, 5, 0);
    if (btn(BTN_OK) && ndrows > 0) queue_pkg(drows[sel_detail].t, drows[sel_detail].p, 0);
    if (btn(BTN_SQUARE) && ndrows > 0) {
        int n = 0;
        for (int i = 0; i < ndrows; i++) n += queue_pkg(drows[i].t, drows[i].p, 1);
        char m[120];
        str_printf(m, sizeof(m), "%d %s", n, L("pacchetti aggiunti alla coda (base › aggiornamenti › DLC)", "packages queued (base › updates › DLC)"));
        ui_toast(m, n ? COL_OK : COL_WARN);
    }
    if (btn(BTN_TRIANGLE)) detail_dest = next_dest(detail_dest);
    if (btn(BTN_R2)) { cover_request(NULL, NULL); overlay = OV_NONE; tab = TAB_DOWNLOADS; }
}

static void draw_details(void)
{
    title_t *t = detail.v[0];
    int x = 160, w = SCREEN_W - 320;
    int cw = 214, gap = 24;
    int lw = w - cw - gap; /* spazio per la copertina a destra */
    gfx_text_fit(FONT_LARGE, x, 108, t->name, lw, COL_TEXT, 255);
    int cx = x;
    char tmp[96];
    chip(cx, 152, t->title_id[0] ? t->title_id : "—", COL_TEXT, COL_TRACK);
    cx += chip_w(t->title_id[0] ? t->title_id : "—") + 8;
    if (detail.regions[0]) { chip(cx, 152, detail.regions, COL_TEXT, COL_TRACK); cx += chip_w(detail.regions) + 8; }
    const lib_entry_t *le = library_find(t->title_id);
    if (le) {
        str_printf(tmp, sizeof(tmp), "%s · %s %s", L("Installato", "Installed"), L("versione", "version"), le->version);
        chip(cx, 152, tmp, COL_OK, 0x1E3328);
        cx += chip_w(tmp) + 8;
    }
    /* destinazione dei download, a destra */
    char dl[96], dtxt[128];
    dest_label(detail_dest, dl, sizeof(dl));
    str_printf(dtxt, sizeof(dtxt), "%s: %s", L("Destinazione", "Destination"), dl);
    int dw = chip_w(dtxt);
    chip(x + w - dw - 34, 152, dtxt, COL_ACCENT, 0x1D2A3F);
    draw_glyph_btn(x + w - 26, 164, G_TRIANGLE);
    if (t->desc) gfx_text_wrap(FONT_BODY, x, 188, t->desc, lw, 2, COL_TEXT2, 255);

    int y = t->desc ? 244 : 196, rh = 76;
    gfx_text(FONT_SMALL, x, y, L("PACCHETTI DISPONIBILI", "AVAILABLE PACKAGES"), COL_TEXT3, 255);
    y += 26;
    for (int i = scroll_detail; i < ndrows && i < scroll_detail + 5; i++) {
        pkg_entry_t *p = drows[i].p;
        title_t *vt = drows[i].t;
        int s = i == sel_detail;
        card(x, y, lw, rh - 8, s);
        char head[256];
        str_printf(head, sizeof(head), "%s%s%s", pkg_kind_label(p->kind), p->label ? "  —  " : "", p->label ? p->label : "");
        gfx_text_fit(FONT_MEDIUM, x + 22, y + 9, head, lw - 260, COL_TEXT, 255);
        char sub[256], size[32] = "";
        if (p->size) format_size(p->size, size, sizeof(size));
        source_t *src = sources_get(vt->source);
        str_printf(sub, sizeof(sub), "%s%s%s%s%s%s%s%s%s", vt->title_id, vt->region[0] ? " · " : "", vt->region,
                   p->version ? " · v" : "", p->version ? p->version : "",
                   p->fw ? " · FW " : "", p->fw ? p->fw : "",
                   src ? " · " : "", src ? src->name : "");
        gfx_text_fit(FONT_SMALL, x + 22, y + 40, sub, lw - 260, COL_TEXT2, 255);
        if (size[0]) gfx_text_right(FONT_BODY, x + lw - 24, y + 12, size, COL_TEXT, 255);
        const char *flag = queue_find_by_url(p->url) ? L("In coda", "Queued") : (archive_type(p->url) != ARC_NONE ? L("Archivio", "Archive") : "");
        if (flag[0]) gfx_text_right(FONT_SMALL, x + lw - 24, y + 40, flag, COL_ACCENT, 255);
        y += rh;
    }
    if (!ndrows) gfx_text(FONT_BODY, x, y + 10, L("Nessun pacchetto per questo titolo.", "No package for this title."), COL_TEXT2, 255);
    scrollbar(x + lw + 14, t->desc ? 270 : 222, 5 * rh - 8, scroll_detail, 5, ndrows);

    /* copertina */
    int px = x + w - cw, py = 196, ph = 300;
    gfx_rrect(px, py, cw, ph, 10, COL_CARD, 255);
    const image_t *ci = cover_acquire();
    if (ci) {
        int iw = cw - 16, ih = ph - 16;
        int dw = iw, dh = ci->w ? dw * ci->h / ci->w : ih;
        if (dh > ih) { dh = ih; dw = ci->h ? dh * ci->w / ci->h : iw; }
        gfx_image_scale(ci, px + (cw - dw) / 2, py + (ph - dh) / 2, dw, dh, 255);
        cover_release();
    } else if (cover_state() == COVER_LOADING) {
        spinner(px + cw / 2, py + ph / 2, 12, COL_ACCENT);
        gfx_text_center(FONT_SMALL, px + cw / 2, py + ph / 2 + 30, L("Caricamento copertina…", "Loading cover…"), COL_TEXT3, 255);
    } else {
        gfx_text_center(FONT_SMALL, px + cw / 2, py + ph / 2, L("Nessuna copertina", "No cover"), COL_TEXT3, 255);
    }
}

/* ---------------- scheda Download ---------------- */

static int filter_match(const qview_t *v)
{
    if (dl_filter == 1) return v->state == Q_QUEUED || v->state == Q_DOWNLOADING || v->state == Q_VERIFYING ||
                               v->state == Q_EXTRACTING || v->state == Q_INSTALLING || v->state == Q_PAUSED;
    if (dl_filter == 2) return v->state == Q_ERROR || v->state == Q_READY;
    return 1;
}

static void refresh_queue_view(void)
{
    if (!qv) qv = malloc(sizeof(qview_t) * 256);
    if (!qv) return;
    nqv = queue_snapshot(qv, 256);
    nqv_vis = 0;
    q_active = q_working = 0;
    for (int i = 0; i < nqv; i++) {
        qstate_t st = qv[i].state;
        if (st == Q_QUEUED || st == Q_DOWNLOADING || st == Q_VERIFYING || st == Q_EXTRACTING || st == Q_INSTALLING) q_active++;
        if (st == Q_DOWNLOADING || st == Q_VERIFYING || st == Q_EXTRACTING || st == Q_INSTALLING) q_working++;
        if (filter_match(&qv[i])) qv_index[nqv_vis++] = i;
    }
}

static void confirm_remove(int choice, void *arg)
{
    if (choice == 0) {
        queue_remove((uint32_t)(uintptr_t)arg);
        ui_toast(L("Rimosso dalla coda", "Removed from queue"), COL_TEXT2);
        force_redraw = 1;
    }
}

static void scan_usb(void);

static void downloads_input(void)
{
    if (btn(BTN_L2)) { dl_filter = (dl_filter + 1) % 3; sel_dl = 0; scroll_dl = 0; refresh_queue_view(); }
    list_nav(&sel_dl, &scroll_dl, nqv_vis, 5, 0);
    if (btn(BTN_TRIANGLE)) { scan_usb(); overlay = OV_USB; return; }
    if (btn(BTN_SELECT)) {
        int any_active = 0;
        for (int i = 0; i < nqv; i++) if (qv[i].state == Q_QUEUED || qv[i].state == Q_DOWNLOADING) any_active = 1;
        queue_pause_all(any_active);
        ui_toast(any_active ? L("Tutti i download in pausa", "All downloads paused") : L("Download ripresi", "Downloads resumed"), COL_TEXT2);
    }
    if (btn(BTN_START)) { queue_clear_finished(); ui_toast(L("Completati rimossi dall'elenco", "Finished items cleared"), COL_TEXT2); }
    if (nqv_vis == 0) return;
    qview_t *v = &qv[qv_index[CLAMP(sel_dl, 0, nqv_vis - 1)]];
    if (btn(BTN_OK)) {
        switch (v->state) {
        case Q_DOWNLOADING: case Q_QUEUED: queue_pause(v->id); break;
        case Q_PAUSED: case Q_ERROR: queue_resume(v->id); break;
        case Q_READY:
            queue_install(v->id);
            ui_toast(L("Preparazione dell'installazione automatica…", "Preparing the automatic install…"), COL_ACCENT);
            break;
        default: break;
        }
    }
    if (btn(BTN_SQUARE)) {
        static char msg[300];
        str_printf(msg, sizeof(msg), "%s\n\"%s\"", L("Rimuovere questo download? I file parziali verranno eliminati.",
                                                     "Remove this download? Partial files will be deleted."), v->title);
        dialog_open(L("Rimuovi download", "Remove download"), msg, L("Rimuovi", "Remove"), L("Annulla", "Cancel"),
                    confirm_remove, (void *)(uintptr_t)v->id);
    }
}

static uint32_t state_color(qstate_t s)
{
    switch (s) {
    case Q_ERROR: return COL_ERR;
    case Q_READY: case Q_DONE: return COL_OK;
    case Q_PAUSED: return COL_WARN;
    default: return COL_ACCENT;
    }
}

static void draw_downloads(void)
{
    int x = 160, w = SCREEN_W - 320;
    int fx = x;
    for (int i = 0; i < 3; i++) {
        const char *f = i == 0 ? L("Tutti", "All") : i == 1 ? L("Attivi", "Active") : L("Attenzione", "Attention");
        int fw_ = gfx_text_w(FONT_BODY, f);
        gfx_text(FONT_BODY, fx, 104, f, i == dl_filter ? COL_TEXT : COL_TEXT3, 255);
        if (i == dl_filter) gfx_rect(fx, 132, fw_, 2, COL_TEXT);
        fx += fw_ + 28;
    }
    draw_glyph_btn(fx, 116, G_L2);
    char fs[160], s1[32];
    if (info_pending > 0) {
        str_printf(fs, sizeof(fs), "\xE2\x98\x85 %d %s", info_pending,
                   info_pending == 1 ? L("pacchetto da installare all'uscita", "package to install on exit")
                                     : L("pacchetti da installare all'uscita", "packages to install on exit"));
        gfx_text_right(FONT_SMALL, x + w, 100, fs, COL_OK, 255);
    }
    if (info_free_hdd) {
        format_size(info_free_hdd, s1, sizeof(s1));
        str_printf(fs, sizeof(fs), "HDD: %s %s", s1, L("liberi", "free"));
        gfx_text_right(FONT_SMALL, x + w, info_pending > 0 ? 120 : 108, fs, COL_TEXT2, 255);
    }
    if (nqv_vis == 0) {
        empty_state(dl_filter ? L("Niente da mostrare qui", "Nothing to show here") : L("Nessun download", "No downloads"),
                    L("Scegli un pacchetto da Cerca, invia link dal telefono o installa dalla USB con △.",
                      "Pick a package from Search, send links from your phone or install from USB with △."));
        return;
    }
    sel_dl = CLAMP(sel_dl, 0, nqv_vis - 1);
    int y = 150, rh = 98;
    for (int i = scroll_dl; i < nqv_vis && i < scroll_dl + 5; i++) {
        qview_t *v = &qv[qv_index[i]];
        int s = i == sel_dl;
        card(x, y, w, rh - 10, s);
        gfx_text_fit(FONT_MEDIUM, x + 22, y + 8, v->title, w - 360, COL_TEXT, 255);
        char sub[256];
        str_printf(sub, sizeof(sub), "%s%s%s%s%s  ·  → %s", v->title_id[0] ? v->title_id : "", v->title_id[0] ? "  ·  " : "",
                   pkg_kind_label(v->kind), v->label[0] ? "  ·  " : "", v->label, v->local ? "HDD" : dest_name(v->dest));
        gfx_text_fit(FONT_SMALL, x + 22, y + 37, sub, w - 380, COL_TEXT2, 255);

        /* stato a destra */
        char st[64];
        if (v->state == Q_DOWNLOADING && v->parts > 1) str_printf(st, sizeof(st), "%s %d/%d", queue_state_label(v->state), v->part, v->parts);
        else if (v->state == Q_DONE && v->install_on_exit) str_copy(st, L("Installazione all'uscita", "Installs on exit"), sizeof(st));
        else str_copy(st, queue_state_label(v->state), sizeof(st));
        gfx_text_right(FONT_BODY, x + w - 22, y + 10, st, state_color(v->state), 255);

        int active = v->state == Q_DOWNLOADING || v->state == Q_EXTRACTING || v->state == Q_VERIFYING || v->state == Q_INSTALLING;
        if (v->state == Q_ERROR) {
            gfx_text_fit(FONT_SMALL, x + 22, y + 60, v->error, w - 44, COL_ERR, 255);
        } else if (v->state == Q_READY || v->state == Q_DONE) {
            gfx_text_fit(FONT_SMALL, x + 22, y + 60, v->note, w - 44, COL_OK, 255);
        } else {
            double frac = v->total ? (double)v->done / (double)v->total : 0;
            progress_bar(x + 22, y + 62, w - 380, 6, frac, state_color(v->state));
            char info[160] = "", a[32], b[32], sp[32], eta[32];
            if (v->state == Q_EXTRACTING && !v->total) {
                str_printf(info, sizeof(info), "%s", v->note);
            } else if (v->total) {
                format_size(v->done, a, sizeof(a));
                format_size(v->total, b, sizeof(b));
                if ((v->state == Q_DOWNLOADING || v->state == Q_INSTALLING) && v->speed > 1) {
                    format_speed(v->speed, sp, sizeof(sp));
                    format_eta(v->eta, eta, sizeof(eta));
                    str_printf(info, sizeof(info), "%s / %s  ·  %s  ·  %s", a, b, sp, eta);
                } else {
                    str_printf(info, sizeof(info), "%s / %s", a, b);
                }
            } else if (v->done) {
                format_size(v->done, a, sizeof(a));
                str_copy(info, a, sizeof(info));
            } else if (v->state == Q_QUEUED && v->note[0]) {
                str_copy(info, v->note, sizeof(info));
            }
            gfx_text_fit(FONT_SMALL, x + w - 340, y + 55, info, 320, COL_TEXT2, 255);
            if (active && v->state != Q_DOWNLOADING) spinner(x + w - 360 - 20, y + 65, 6, COL_ACCENT);
            if (v->state == Q_DOWNLOADING && v->conns > 1) {
                char cn[32];
                str_printf(cn, sizeof(cn), "%d %s", v->conns, L("conn.", "conn."));
                gfx_text_right(FONT_SMALL, x + w - 22, y + 37, cn, COL_TEXT3, 255);
            }
        }
        y += rh;
    }
    scrollbar(x + w + 14, 150, 5 * rh - 10, scroll_dl, 5, nqv_vis);
}

/* ---------------- USB ---------------- */

#define USB_MAX 300
typedef struct { usb_file_t *list; int n; int dev; int depth; char dir[512]; } usb_scan_t;
static usb_file_t *usb_new;
static int nusb_new;
static volatile int usb_scan_state; /* 0 fermo, 1 in corso, 2 pronto */
static void usb_scan_dir(usb_scan_t *s);

static void usb_cb(const char *name, int is_dir, uint64_t size, void *ctx)
{
    usb_scan_t *s = ctx;
    if (name[0] == '.' || s->n >= USB_MAX) return;
    char p[700];
    path_join(p, sizeof(p), s->dir, name);
    if (is_dir) {
        /* la cartella di lavoro di SSPI non è interessante */
        if (s->depth < 2 && strcmp(name, "staging")) {
            usb_scan_t sub = *s;
            sub.depth++;
            str_copy(sub.dir, p, sizeof(sub.dir));
            usb_scan_dir(&sub);
            s->n = sub.n;
        }
        return;
    }
    int kind = -1;
    if (str_ends_ci(name, ".pkg")) kind = UF_PKG;
    else if (str_ends_ci(name, ".iso")) kind = UF_ISO;
    else if (archive_type(name) != ARC_NONE && !archive_is_secondary_volume(name)) kind = UF_ARCHIVE;
    else if (str_ends_ci(name, ".json") || str_ends_ci(name, ".tsv")) kind = UF_CATALOG;
    if (kind < 0) return;
    usb_file_t *f = &s->list[s->n++];
    str_copy(f->path, p, sizeof(f->path));
    str_copy(f->name, name, sizeof(f->name));
    f->size = size;
    f->dev = s->dev;
    f->kind = kind;
}

static void usb_scan_dir(usb_scan_t *s) { plat_list_dir(s->dir, usb_cb, s); }

static void usb_scan_thread(void *arg)
{
    (void)arg;
    usb_file_t *list = calloc(USB_MAX, sizeof(usb_file_t));
    int n = 0;
    if (list) {
        for (int d = 0; d < plat_usb_count(); d++) {
            const char *root = plat_usb_root(d);
            if (!plat_is_dir(root)) continue;
            usb_scan_t sc;
            memset(&sc, 0, sizeof(sc));
            sc.list = list;
            sc.n = n;
            sc.dev = d;
            str_copy(sc.dir, root, sizeof(sc.dir));
            usb_scan_dir(&sc);
            n = sc.n;
        }
    }
    usb_new = list;
    nusb_new = n;
    usb_scan_state = 2;
}

static void scan_usb(void)
{
    if (usb_scan_state != 0) return;
    usb_scan_state = 1;
    if (plat_thread_start(usb_scan_thread, NULL, "sspi_usbscan", 256) != 0) usb_scan_state = 0;
    force_redraw = 1;
}

static int poll_usb(void)
{
    if (usb_scan_state != 2) return 0;
    if (usb_new) {
        free(usb_files);
        usb_files = usb_new;
        nusb = nusb_new;
    }
    usb_new = NULL;
    usb_scan_state = 0;
    sel_usb = CLAMP(sel_usb, 0, MAX(0, nusb - 1));
    scroll_usb = 0;
    return 1;
}

static void usb_input(void)
{
    if (btn(BTN_BACK)) { overlay = OV_NONE; return; }
    if (btn(BTN_TRIANGLE)) scan_usb();
    list_nav(&sel_usb, &scroll_usb, nusb, 6, 0);
    if (btn(BTN_OK) && nusb > 0) {
        usb_file_t *f = &usb_files[sel_usb];
        if (f->kind == UF_CATALOG) {
            start_source_file(f->path);
            ui_toast(L("Importazione del catalogo…", "Importing the catalog…"), COL_ACCENT);
        } else {
            qrequest_t r;
            memset(&r, 0, sizeof(r));
            r.title = f->name;
            r.kind = "file";
            r.label = "USB";
            r.local_path = f->path;
            r.dest = DEST_HDD;   /* dalla USB verso l'HDD interno */
            if (queue_add(&r)) {
                force_redraw = 1;
                ui_toast(f->kind == UF_PKG ? L("In coda: verrà preparato per l'installazione sull'HDD", "Queued: it will be prepared for install on the HDD")
                                           : L("In coda: verrà copiato sull'HDD", "Queued: it will be copied to the HDD"), COL_OK);
            }
        }
    }
}

static void draw_usb(void)
{
    int x = 160, w = SCREEN_W - 320;
    gfx_text(FONT_LARGE, x, 106, L("Installa dalla USB", "Install from USB"), COL_TEXT, 255);
    gfx_text(FONT_BODY, x, 148, L("File .pkg e .iso, archivi ZIP/RAR/7z e cataloghi (.json/.tsv) su /dev_usb00x, copiati sull'HDD.",
                                  ".pkg and .iso files, ZIP/RAR/7z archives and catalogs (.json/.tsv) on /dev_usb00x, copied to the HDD."), COL_TEXT2, 255);
    if (usb_scan_state == 1) spinner(x + w - 12, 120, 9, COL_ACCENT);
    if (!nusb) {
        if (usb_scan_state == 1) {
            gfx_text_center(FONT_MEDIUM, SCREEN_W / 2, 330, L("Ricerca dei file…", "Looking for files…"), COL_TEXT2, 255);
            return;
        }
        gfx_text_center(FONT_MEDIUM, SCREEN_W / 2, 330, L("Nessun file trovato", "No file found"), COL_TEXT2, 255);
        gfx_text_center(FONT_BODY, SCREEN_W / 2, 370, L("Collega una chiavetta FAT32 e premi △ per aggiornare.", "Plug a FAT32 drive and press △ to rescan."), COL_TEXT3, 255);
        return;
    }
    int y = 190, rh = 70;
    for (int i = scroll_usb; i < nusb && i < scroll_usb + 6; i++) {
        usb_file_t *f = &usb_files[i];
        card(x, y, w, rh - 8, i == sel_usb);
        gfx_text_fit(FONT_MEDIUM, x + 22, y + 8, f->name, w - 260, COL_TEXT, 255);
        char s[32];
        format_size(f->size, s, sizeof(s));
        gfx_text_fit(FONT_SMALL, x + 22, y + 37, f->path, w - 260, COL_TEXT2, 255);
        gfx_text_right(FONT_BODY, x + w - 22, y + 10, s, COL_TEXT, 255);
        const char *k = f->kind == UF_PKG ? "PKG" : f->kind == UF_ISO ? "ISO" : f->kind == UF_ARCHIVE ? L("Archivio", "Archive") : L("Catalogo", "Catalog");
        gfx_text_right(FONT_SMALL, x + w - 22, y + 38, k, COL_ACCENT, 255);
        y += rh;
    }
    scrollbar(x + w + 14, 190, 6 * rh - 8, scroll_usb, 6, nusb);
}

/* ---------------- scheda Libreria ---------------- */

static void library_input(void)
{
    list_nav(&sel_lib, &scroll_lib, library_count(), 6, 0);
    if (btn(BTN_TRIANGLE)) library_scan_async();
    if (btn(BTN_OK) && library_count() > 0) {
        const lib_entry_t *e = library_get(sel_lib);
        str_copy(query, e->title_id, sizeof(query));
        tab = TAB_SEARCH;
        sel_search = 0;
    }
}

static void draw_library(void)
{
    int x = 160, w = SCREEN_W - 320;
    char h[96];
    str_printf(h, sizeof(h), "%d %s /dev_hdd0/game", library_count(), L("contenuti in", "items in"));
    gfx_text(FONT_SMALL, x + 8, 104, h, COL_TEXT3, 255);
    if (library_busy()) {
        spinner(x + w - 12, 112, 8, COL_ACCENT);
        gfx_text_right(FONT_SMALL, x + w - 30, 104, L("Aggiornamento…", "Refreshing…"), COL_TEXT2, 255);
    }
    if (!library_count()) {
        if (library_busy()) return;
        empty_state(L("Nessun contenuto trovato", "Nothing found"), L("Premi △ per analizzare di nuovo l'HDD.", "Press △ to scan the HDD again."));
        return;
    }
    int y = 134, rh = 78;
    for (int i = scroll_lib; i < library_count() && i < scroll_lib + 6; i++) {
        const lib_entry_t *e = library_get(i);
        card(x, y, w, rh - 8, i == sel_lib);
        gfx_text_fit(FONT_MEDIUM, x + 22, y + 10, e->title, w - 240, COL_TEXT, 255);
        char sub[160];
        str_printf(sub, sizeof(sub), "%s  ·  %s", e->title_id, library_category_label(e->category));
        gfx_text_fit(FONT_SMALL, x + 22, y + 42, sub, w - 240, COL_TEXT2, 255);
        if (e->version[0]) {
            char v[32];
            str_printf(v, sizeof(v), "v%s", e->version);
            gfx_text_right(FONT_BODY, x + w - 22, y + 24, v, COL_TEXT, 255);
        }
        y += rh;
    }
    scrollbar(x + w + 14, 134, 6 * rh - 8, scroll_lib, 6, library_count());
}

/* ---------------- sorgenti ---------------- */

static void confirm_source_remove(int choice, void *arg)
{
    if (choice == 0) {
        sources_remove((int)(uintptr_t)arg);
        ui_toast(L("Sorgente rimossa", "Source removed"), COL_TEXT2);
        sel_src = 0;
    }
}

static void sources_input(void)
{
    if (btn(BTN_BACK)) { overlay = OV_NONE; return; }
    int n = sources_count() + 1; /* riga 0 = aggiungi */
    list_nav(&sel_src, &scroll_src, n, 6, 0);
    if (btn(BTN_OK)) {
        if (sel_src == 0) keyboard_open(L("Indirizzo del catalogo (JSON o TSV)", "Catalog address (JSON or TSV)"), "https://", add_source_done);
        else sources_toggle(sel_src - 1);
    }
    if (sel_src > 0) {
        source_t *s = sources_get(sel_src - 1);
        if (btn(BTN_TRIANGLE) && s) {
            if (s->url[0]) { start_source_download(s->url, s->id); ui_toast(L("Aggiornamento…", "Refreshing…"), COL_ACCENT); }
            else ui_toast(L("Sorgente importata da file: reimportala dalla USB", "Source imported from file: import it again from USB"), COL_WARN);
        }
        if (btn(BTN_SQUARE) && s) {
            static char msg[300];
            str_printf(msg, sizeof(msg), "%s \"%s\"?", L("Rimuovere la sorgente", "Remove the source"), s->name);
            dialog_open(L("Rimuovi sorgente", "Remove source"), msg, L("Rimuovi", "Remove"), L("Annulla", "Cancel"),
                        confirm_source_remove, (void *)(uintptr_t)(sel_src - 1));
        }
    }
}

static void draw_sources(void)
{
    int x = 160, w = SCREEN_W - 320;
    gfx_text(FONT_LARGE, x, 106, L("Sorgenti dei pacchetti", "Package sources"), COL_TEXT, 255);
    gfx_text(FONT_BODY, x, 148, L("Cataloghi JSON (sspi-ps3-catalog-v1) o TSV con link diretti. Vedi docs/CATALOG.md.",
                                  "JSON catalogs (sspi-ps3-catalog-v1) or TSV with direct links. See docs/CATALOG.md."), COL_TEXT2, 255);
    int n = sources_count() + 1;
    int y = 190, rh = 74;
    for (int i = scroll_src; i < n && i < scroll_src + 6; i++) {
        card(x, y, w, rh - 8, i == sel_src);
        if (i == 0) {
            gfx_text(FONT_MEDIUM, x + 22, y + 10, L("+  Aggiungi sorgente da URL", "+  Add source from URL"), COL_ACCENT, 255);
            gfx_text(FONT_SMALL, x + 22, y + 40, L("Più comodo: incolla il link dalla pagina del telefono (Impostazioni).",
                                                   "Easier: paste the link in the phone page (Settings)."), COL_TEXT2, 255);
        } else {
            source_t *s = sources_get(i - 1);
            gfx_text_fit(FONT_MEDIUM, x + 22, y + 8, s->name, w - 300, s->enabled ? COL_TEXT : COL_TEXT3, 255);
            char sub[700], d[32] = "";
            if (s->updated) {
                time_t tt = (time_t)s->updated;
                struct tm *tmv = localtime(&tt);
                if (tmv) str_printf(d, sizeof(d), "%02d/%02d/%04d", tmv->tm_mday, tmv->tm_mon + 1, tmv->tm_year + 1900);
            }
            if (s->error[0]) str_printf(sub, sizeof(sub), "%s", s->error);
            else str_printf(sub, sizeof(sub), "%d %s · %d %s%s%s%s%s", s->ntitles, L("titoli", "titles"), s->npkgs,
                            L("pacchetti", "packages"), d[0] ? " · " : "", d, s->url[0] ? " · " : "", s->url);
            gfx_text_fit(FONT_SMALL, x + 22, y + 39, sub, w - 260, s->error[0] ? COL_ERR : COL_TEXT2, 255);
            chip(x + w - 22 - chip_w(s->enabled ? L("Attiva", "Enabled") : L("Disattivata", "Disabled")), y + 20,
                 s->enabled ? L("Attiva", "Enabled") : L("Disattivata", "Disabled"), s->enabled ? COL_OK : COL_TEXT3,
                 s->enabled ? 0x1E3328 : COL_TRACK);
        }
        y += rh;
    }
    scrollbar(x + w + 14, 190, 6 * rh - 8, scroll_src, 6, n);
}

/* ---------------- scheda Impostazioni ---------------- */

enum { S_LANG, S_STAGING, S_DEST, S_PKGMODE, S_CONNS, S_TLS, S_DELARC, S_PHONE, S_SOURCES, S_ADDSRC, S_CLEAR, S_TOKEN, S_ABOUT, S_EXIT, S_COUNT };

static void confirm_exit(int choice, void *arg)
{
    (void)arg;
    if (choice == 0) plat_request_exit();
}

static void update_qr(void)
{
    char url[256];
    if (pair_url(url, sizeof(url)) != 0) { qr_ok = 0; qr_text[0] = 0; return; }
    if (!strcmp(url, qr_text) && qr_ok) return;
    uint8_t tmp[qrcodegen_BUFFER_LEN_MAX];
    qr_ok = qrcodegen_encodeText(url, tmp, qr_code, qrcodegen_Ecc_MEDIUM, qrcodegen_VERSION_MIN, qrcodegen_VERSION_MAX,
                                 qrcodegen_Mask_AUTO, true);
    str_copy(qr_text, url, sizeof(qr_text));
}

static void settings_change(int dir)
{
    switch (sel_set) {
    case S_LANG: g_settings.lang = (g_settings.lang + (dir > 0 ? 1 : 5)) % 6; g_lang = g_settings.lang; break;
    case S_STAGING: {
        int n = plat_usb_count() + 1;
        g_settings.staging = (g_settings.staging + dir + n) % n;
        break;
    }
    case S_DEST: {
        int n = plat_usb_count() + 1;
        g_settings.dest = (g_settings.dest + dir + n) % n;
        break;
    }
    case S_PKGMODE: g_settings.pkg_mode = !g_settings.pkg_mode; break;
    case S_CONNS: g_settings.conns = (g_settings.conns - 1 + dir + 8) % 8 + 1; break;
    case S_TLS: g_settings.verify_tls = !g_settings.verify_tls; break;
    case S_DELARC: g_settings.delete_archives = !g_settings.delete_archives; break;
    case S_PHONE:
        g_settings.phone_enabled = !g_settings.phone_enabled;
        if (g_settings.phone_enabled) pair_start(); else pair_stop();
        break;
    default: return;
    }
    settings_save();
}

static void settings_input(void)
{
    int dummy = 0;
    list_nav_ex(&sel_set, &dummy, S_COUNT, S_COUNT, 0, 0);
    if (btn(BTN_LEFT)) settings_change(-1);
    if (btn(BTN_RIGHT)) settings_change(1);
    if (btn(BTN_OK)) {
        switch (sel_set) {
        case S_SOURCES: overlay = OV_SOURCES; sel_src = 0; scroll_src = 0; break;
        case S_ADDSRC: keyboard_open(L("Indirizzo del catalogo (JSON o TSV)", "Catalog address (JSON or TSV)"), "https://", add_source_done); break;
        case S_CLEAR: queue_clear_finished(); ui_toast(L("Download completati rimossi dall'elenco", "Finished downloads cleared"), COL_TEXT2); break;
        case S_TOKEN:
            random_token(g_settings.phone_token, 6);
            settings_save();
            qr_ok = 0;
            ui_toast(L("Nuovo codice: riapri la pagina sul telefono", "New code: reopen the page on your phone"), COL_OK);
            break;
        case S_ABOUT: overlay = OV_ABOUT; break;
        case S_EXIT: {
            static char msg[400];
            msg[0] = 0;
            if (q_active) str_cat(msg, L("I download attivi verranno messi in pausa e ripresi al prossimo avvio. ",
                                         "Running downloads will pause and resume next time. "), sizeof(msg));
            if (info_pending > 0) {
                char m[160];
                str_printf(m, sizeof(m), L("L'XMB installerà %d pacchetti in coda.", "The XMB will install %d queued packages."), info_pending);
                str_cat(msg, m, sizeof(msg));
            }
            if (!msg[0]) str_copy(msg, L("Tornare all'XMB?", "Return to the XMB?"), sizeof(msg));
            dialog_open(L("Esci da SSPI", "Quit SSPI"), msg, L("Esci", "Quit"), L("Annulla", "Cancel"), confirm_exit, NULL);
            break;
        }
        default: settings_change(1);
        }
    }
}

static void device_label(int dev, char *out, size_t n)
{
    if (dev <= 0) str_copy(out, L("HDD interno", "Internal HDD"), n);
    else str_printf(out, n, "%s%s", dest_name(dev), usb_present(dev) ? "" : L(" (scollegata)", " (unplugged)"));
}

static void draw_settings(void)
{
    int x = 120, w = 640;
    int y = 100, rh = 38;
    for (int i = 0; i < S_COUNT; i++) {
        int s = i == sel_set;
        if (s) {
            gfx_rrect(x, y, w, rh - 4, 8, COL_CARD_SEL, 255);
            gfx_rrect_outline(x, y, w, rh - 4, 8, 2, COL_BORDER_SEL, 255);
        }
        const char *label = "";
        char val[96] = "";
        switch (i) {
        case S_LANG: label = L("Lingua", "Language"); {
            static const char *names[] = { "Italiano", "English", "Español", "Português", "Русский", "Français" };
            str_copy(val, names[CLAMP(g_settings.lang, 0, 5)], sizeof(val));
        } break;
        case S_STAGING: label = L("Scarica in (area di lavoro)", "Download to (staging)"); device_label(g_settings.staging, val, sizeof(val)); break;
        case S_DEST: label = L("Installa / salva in", "Install / save to"); device_label(g_settings.dest, val, sizeof(val)); break;
        case S_PKGMODE: label = L("Pacchetti .pkg sull'HDD", ".pkg packages on the HDD"); str_copy(val, g_settings.pkg_mode == 0 ? L("Installazione automatica", "Automatic install") : "Package Manager", sizeof(val)); break;
        case S_CONNS: label = L("Connessioni per download", "Connections per download"); str_printf(val, sizeof(val), "%d", g_settings.conns); break;
        case S_TLS: label = L("Verifica certificati HTTPS", "Verify HTTPS certificates"); str_copy(val, g_settings.verify_tls ? L("Sì", "On") : L("No", "Off"), sizeof(val)); break;
        case S_DELARC: label = L("Elimina archivi dopo l'estrazione", "Delete archives after extraction"); str_copy(val, g_settings.delete_archives ? L("Sì", "On") : L("No", "Off"), sizeof(val)); break;
        case S_PHONE: label = L("Pagina per il telefono", "Phone page"); str_copy(val, g_settings.phone_enabled ? (pair_running() ? L("Attiva", "On") : L("Avvio…", "Starting…")) : L("Disattivata", "Off"), sizeof(val)); break;
        case S_SOURCES: label = L("Gestisci sorgenti", "Manage sources"); str_printf(val, sizeof(val), "%d ›", sources_count()); break;
        case S_ADDSRC: label = L("Aggiungi sorgente da URL", "Add source from URL"); str_copy(val, "›", sizeof(val)); break;
        case S_CLEAR: label = L("Svuota download completati", "Clear finished downloads"); break;
        case S_TOKEN: label = L("Nuovo codice di abbinamento", "New pairing code"); str_copy(val, g_settings.phone_token, sizeof(val)); break;
        case S_ABOUT: label = L("Informazioni", "About"); str_copy(val, "›", sizeof(val)); break;
        case S_EXIT: label = L("Esci da SSPI", "Quit SSPI"); break;
        }
        gfx_text(FONT_BODY, x + 18, y + 6, label, COL_TEXT, 255);
        if (val[0]) gfx_text_right(FONT_BODY, x + w - 18, y + 6, val, s ? COL_TEXT : COL_TEXT2, 255);
        y += rh;
    }

    /* spiegazione della voce selezionata */
    const char *help = "";
    switch (sel_set) {
    case S_STAGING: help = L("Dove scaricare ed estrarre. Su USB FAT32 i file oltre 4 GB vengono scaricati sull'HDD.",
                             "Where to download and extract. On FAT32 USB, files over 4 GB go to the HDD."); break;
    case S_DEST: help = L("HDD: .pkg installati dal sistema. USB: .pkg pronti per Package Manager, giochi in GAMES, ISO in PS3ISO.",
                          "HDD: .pkg installed by the system. USB: .pkg ready for Package Manager, games in GAMES, ISOs in PS3ISO."); break;
    case S_PKGMODE: help = L("Automatica: il PS3 installa i .pkg quando torni all'XMB. Package Manager: li installi tu.",
                             "Automatic: the PS3 installs the .pkg files when you go back to the XMB. Package Manager: you install them."); break;
    case S_CONNS: help = L("Più connessioni = download più veloci, se il server lo permette. Consigliato: 8.",
                           "More connections = faster downloads, if the server allows it. Recommended: 8."); break;
    case S_TLS: help = L("Disattiva solo se un server dà errori di certificato.", "Turn off only if a server gives certificate errors."); break;
    default: break;
    }
    if (help[0]) gfx_text_fit(FONT_SMALL, x + 4, y + 2, help, SCREEN_W - x - 60, COL_TEXT3, 255);

    /* pannello destro: telefono */
    int px = 800, pw = 360, py = 104;
    gfx_rrect(px, py, pw, 510, 14, COL_CARD, 255);
    gfx_text(FONT_MEDIUM, px + 24, py + 20, L("Collega il telefono", "Connect your phone"), COL_TEXT, 255);
    update_qr();
    if (g_settings.phone_enabled && qr_ok) {
        int size = qrcodegen_getSize(qr_code);
        int scale = MAX(1, 220 / (size + 8));
        int qs = (size + 8) * scale;
        int qx = px + (pw - qs) / 2, qy = py + 64;
        gfx_rect(qx, qy, qs, qs, 0xFFFFFF);
        for (int yy = 0; yy < size; yy++)
            for (int xx = 0; xx < size; xx++)
                if (qrcodegen_getModule(qr_code, xx, yy)) gfx_rect(qx + (xx + 4) * scale, qy + (yy + 4) * scale, scale, scale, 0x000000);
        int ty = qy + qs + 16;
        gfx_text_wrap(FONT_SMALL, px + 24, ty, L("Inquadra il codice con il telefono (stessa rete Wi-Fi) per aggiungere link e sorgenti e controllare la coda.",
                                                  "Scan the code with your phone (same Wi-Fi) to add links and sources and control the queue."), pw - 48, 3, COL_TEXT2, 255);
        char ip[64] = "", line[128];
        plat_local_ip(ip, sizeof(ip));
        str_printf(line, sizeof(line), "http://%s:%d", ip, g_settings.phone_port);
        gfx_text_fit(FONT_BODY, px + 24, ty + 72, line, pw - 48, COL_ACCENT, 255);
        str_printf(line, sizeof(line), "%s: %s", L("Codice", "Code"), g_settings.phone_token);
        gfx_text(FONT_BODY, px + 24, ty + 100, line, COL_TEXT, 255);
    } else {
        gfx_text_wrap(FONT_BODY, px + 24, py + 80,
                      !g_settings.phone_enabled ? L("La pagina per il telefono è disattivata.", "The phone page is turned off.")
                                                : L("In attesa della rete… Controlla che il PS3 sia connesso.", "Waiting for the network… Check that the PS3 is online."),
                      pw - 48, 4, COL_TEXT2, 255);
    }
}

static void about_input(void) { if (btn(BTN_BACK) || btn(BTN_OK)) overlay = OV_NONE; }

static void draw_about(void)
{
    int x = 160;
    gfx_image(&g_logo_big, x, 120, 255);
    gfx_text(FONT_HUGE, x + 190, 140, "SSPI PS3", COL_TEXT, 255);
    gfx_text(FONT_MEDIUM, x + 192, 200, "Super Simple Package Installer", COL_TEXT2, 255);
    char line[256], s[32];
    str_printf(line, sizeof(line), "%s %s  ·  build %s", L("Versione", "Version"), SSPI_VERSION, SSPI_BUILD);
    gfx_text(FONT_BODY, x + 192, 240, line, COL_TEXT, 255);
    int y = 320;
    str_printf(line, sizeof(line), "%s: %s", L("Firmware", "Firmware"), fw[0] ? fw : "?");
    gfx_text(FONT_BODY, x, y, line, COL_TEXT2, 255); y += 32;
    format_size(info_free_hdd, s, sizeof(s));
    str_printf(line, sizeof(line), "%s: %s", L("Spazio libero HDD", "Free HDD space"), s);
    gfx_text(FONT_BODY, x, y, line, COL_TEXT2, 255); y += 32;
    str_printf(line, sizeof(line), "%s: %s", L("Dati dell'app", "App data"), plat_data_dir());
    gfx_text(FONT_BODY, x, y, line, COL_TEXT2, 255); y += 32;
    str_printf(line, sizeof(line), "%s: %s", L("Pacchetti pronti in", "Packages ready in"), plat_packages_dir());
    gfx_text(FONT_BODY, x, y, line, COL_TEXT2, 255); y += 48;
    gfx_text_wrap(FONT_SMALL, x, y,
                  L("Porting per PS3 di SSPI di Xyhlo (licenza MIT). Font Inter (OFL). QR: qrcodegen di Project Nayuki (MIT). "
                    "Usa SSPI solo per contenuti che possiedi legalmente o homebrew.",
                    "PS3 port of SSPI by Xyhlo (MIT license). Inter font (OFL). QR: qrcodegen by Project Nayuki (MIT). "
                    "Use SSPI only for content you legally own or homebrew."),
                  SCREEN_W - 2 * x, 3, COL_TEXT3, 255);
}

/* ---------------- tastiera virtuale ---------------- */

static const char *kb_rows[2][4] = {
    { "1234567890-=", "qwertyuiop/\\", "asdfghjkl:;'", "zxcvbnm,.?&%" },
    { "!@#$%^*()_+~", "QWERTYUIOP[]", "ASDFGHJKL\"|<", "ZXCVBNM<>{}#" },
};
static const char *kb_special_label(int c)
{
    switch (c) {
    case 0: return L("Maiusc", "Shift");
    case 1: return L("Spazio", "Space");
    case 2: return L("Cancella", "Delete");
    case 3: return "https://";
    case 4: return ".com";
    default: return "OK";
    }
}

static void kb_press(int row, int col)
{
    size_t l = strlen(kb.text);
    if (row < 4) {
        if (l + 1 < sizeof(kb.text)) { kb.text[l] = kb_rows[kb.shift][row][col]; kb.text[l + 1] = 0; }
        return;
    }
    switch (col) {
    case 0: kb.shift = !kb.shift; break;
    case 1: str_cat(kb.text, " ", sizeof(kb.text)); break;
    case 2:
        if (l) {
            l--;
            while (l > 0 && ((unsigned char)kb.text[l] & 0xC0) == 0x80) l--;
            kb.text[l] = 0;
        }
        break;
    case 3: str_cat(kb.text, "https://", sizeof(kb.text)); break;
    case 4: str_cat(kb.text, ".com", sizeof(kb.text)); break;
    case 5: {
        kb.open = 0;
        if (kb.done) kb.done(kb.text);
        break;
    }
    }
}

static void keyboard_input(void)
{
    if (btn(BTN_BACK)) { kb.open = 0; return; }
    int cols = kb.row < 4 ? 12 : 6;
    if (btn(BTN_UP)) kb.row = (kb.row + 4) % 5;
    if (btn(BTN_DOWN)) kb.row = (kb.row + 1) % 5;
    int ncols = kb.row < 4 ? 12 : 6;
    if (ncols != cols) kb.col = ncols == 6 ? kb.col / 2 : MIN(kb.col * 2, 11);
    if (btn(BTN_LEFT)) kb.col = (kb.col + ncols - 1) % ncols;
    if (btn(BTN_RIGHT)) kb.col = (kb.col + 1) % ncols;
    kb.col = CLAMP(kb.col, 0, ncols - 1);
    if (btn(BTN_OK)) kb_press(kb.row, kb.col);
    if (btn(BTN_SQUARE)) kb_press(4, 2);
    if (btn(BTN_TRIANGLE)) kb_press(4, 1);
    if (btn(BTN_L2)) kb.text[0] = 0;
    if (btn(BTN_R2) || btn(BTN_L3)) kb.shift = !kb.shift;
    if (btn(BTN_START) && kb.open) kb_press(4, 5);
}

static void draw_keyboard(void)
{
    gfx_rect_a(0, 0, SCREEN_W, SCREEN_H, 0x000000, 170);
    int w = 900, h = 470, x = (SCREEN_W - w) / 2, y = 110;
    gfx_rrect(x, y, w, h, 18, 0x1A1A1C, 255);
    gfx_rrect_outline(x, y, w, h, 18, 1, COL_LINE, 255);
    gfx_text(FONT_MEDIUM, x + 30, y + 22, kb.title, COL_TEXT, 255);
    gfx_rrect(x + 30, y + 64, w - 60, 52, 10, COL_BG_BOTTOM, 255);
    /* mostra la parte finale del testo se è lungo */
    const char *t = kb.text;
    while (gfx_text_w(FONT_MEDIUM, t) > w - 110 && *t) t++;
    int tw = gfx_text(FONT_MEDIUM, x + 46, y + 77, t, COL_TEXT, 255);
    if ((now_ms / 500) % 2) gfx_rect(x + 48 + tw, y + 76, 2, 28, COL_ACCENT);

    int ky = y + 136, kw = 62, kh = 50, gap = 7;
    int gx = x + (w - (12 * kw + 11 * gap)) / 2;
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 12; c++) {
            int kx = gx + c * (kw + gap);
            int s = kb.row == r && kb.col == c;
            gfx_rrect(kx, ky, kw, kh, 8, s ? COL_TEXT : COL_CARD_SEL, 255);
            char ch[2] = { kb_rows[kb.shift][r][c], 0 };
            gfx_text_center(FONT_MEDIUM, kx + kw / 2, ky + 12, ch, s ? 0x111111 : COL_TEXT, 255);
        }
        ky += kh + gap;
    }
    int sw = (12 * kw + 11 * gap - 5 * gap) / 6;
    for (int c = 0; c < 6; c++) {
        int kx = gx + c * (sw + gap);
        int s = kb.row == 4 && kb.col == c;
        uint32_t bg = c == 5 ? COL_ACCENT : (c == 0 && kb.shift ? 0x3A3A60 : COL_CARD_SEL);
        gfx_rrect(kx, ky, sw, kh, 8, s ? COL_TEXT : bg, 255);
        const char *lab = kb_special_label(c);
        gfx_text_center(FONT_BODY, kx + sw / 2, ky + 14, lab, s ? 0x111111 : COL_TEXT, 255);
    }
}

/* ---------------- dialogo ---------------- */

static void dialog_input(void)
{
    if (btn(BTN_LEFT) || btn(BTN_RIGHT)) dlg.sel = dlg.nopt > 1 ? !dlg.sel : 0;
    if (btn(BTN_BACK)) { dlg.open = 0; if (dlg.fn && dlg.nopt > 1) dlg.fn(1, dlg.arg); return; }
    if (btn(BTN_OK)) { dlg.open = 0; if (dlg.fn) dlg.fn(dlg.sel, dlg.arg); }
}

static void draw_dialog(void)
{
    gfx_rect_a(0, 0, SCREEN_W, SCREEN_H, 0x000000, 170);
    int w = 640, h = 280, x = (SCREEN_W - w) / 2, y = (SCREEN_H - h) / 2 - 20;
    gfx_rrect(x, y, w, h, 18, 0x1A1A1C, 255);
    gfx_rrect_outline(x, y, w, h, 18, 1, COL_LINE, 255);
    gfx_text(FONT_LARGE, x + 32, y + 26, dlg.title, COL_TEXT, 255);
    gfx_text_wrap(FONT_BODY, x + 32, y + 84, dlg.msg, w - 64, 4, COL_TEXT2, 255);
    int bw = 200, bh = 50, by = y + h - bh - 26;
    for (int i = 0; i < dlg.nopt; i++) {
        int bx = x + w - 32 - (dlg.nopt - i) * (bw + 14) + 14;
        int s = i == dlg.sel;
        gfx_rrect(bx, by, bw, bh, 25, s ? COL_TEXT : COL_CARD_SEL, 255);
        gfx_text_center(FONT_BODY, bx + bw / 2, by + 13, dlg.opt[i], s ? 0x111111 : COL_TEXT, 255);
    }
}

/* ---------------- notifiche ---------------- */

static void draw_toasts(void)
{
    int y = SCREEN_H - 90;
    for (int i = ntoasts - 1; i >= 0; i--) {
        toast_t *t = &toasts[i];
        if (now_ms > t->until) continue;
        int a = t->until - now_ms < 400 ? (int)((t->until - now_ms) * 255 / 400) : 255;
        int w = MIN(gfx_text_w(FONT_BODY, t->msg) + 56, 760);
        int x = SCREEN_W - 40 - w;
        y -= 56;
        gfx_rrect(x, y, w, 48, 12, 0x262628, a);
        gfx_circle(x + 22, y + 24, 5, t->color, a);
        gfx_text_fit(FONT_BODY, x + 38, y + 12, t->msg, w - 52, COL_TEXT, a);
    }
    int o = 0;
    for (int i = 0; i < ntoasts; i++) if (toasts[i].until > now_ms) toasts[o++] = toasts[i];
    ntoasts = o;
}

/* ---------------- ciclo principale ---------------- */

void ui_init(void)
{
    plat_mutex_init(&job_lock);
    plat_firmware(fw, sizeof(fw));
    library_scan_async();
    plat_thread_start(job_thread, NULL, "sspi_catalogs", 512);
    plat_thread_start(info_thread, NULL, "sspi_info", 128);
    /* i cataloghi si caricano in background: l'interfaccia è subito utilizzabile */
    for (int i = 0; i < sources_count(); i++) start_source_load(i);
}

void ui_shutdown(void)
{
    bg_quit = 1;
    for (int i = 0; i < 40; i++) {
        int busy = 0;
        for (int k = 0; k < njobs; k++) if (jobs[k]->started && !jobs[k]->done) busy = 1;
        if (!busy) break;
        plat_sleep_ms(50);
    }
    free(results);
    results = NULL;
    free(qv);
    qv = NULL;
    free(usb_files);
    usb_files = NULL;
    free(bg_cache);
    bg_cache = NULL;
}

static void compute_pressed(uint32_t held)
{
    pressed = held & ~prev_held;
    /* ripetizione automatica per le frecce */
    uint32_t dirs = held & (BTN_UP | BTN_DOWN | BTN_LEFT | BTN_RIGHT);
    if (dirs) {
        if (dirs != repeat_btn) { repeat_btn = dirs; repeat_at = now_ms + 380; }
        else if (now_ms >= repeat_at) { pressed |= dirs; repeat_at = now_ms + 70; }
    } else {
        repeat_btn = 0;
    }
    prev_held = held;
}

/* sfondo sfumato calcolato una volta sola e poi copiato */
static void draw_background(void)
{
    fb_t *fb = gfx_target();
    size_t bytes = (size_t)fb->w * (size_t)fb->h * 4;
    if (bg_cache) { memcpy(fb->px, bg_cache, bytes); return; }
    gfx_vgrad(0, 0, fb->w, fb->h, COL_BG_TOP, COL_BG_BOTTOM);
    bg_cache = malloc(bytes);
    if (bg_cache) memcpy(bg_cache, fb->px, bytes);
}

/* Elabora input ed eventi; disegna solo quando serve. Restituisce 1 se il fotogramma è nuovo. */
int ui_frame(uint32_t held)
{
    now_ms = plat_ticks_ms();
    compute_pressed(held);
    int changed = poll_jobs();
    changed |= library_poll();
    changed |= poll_usb();
    /* i cataloghi sono cambiati mentre si guardano i dettagli: i dati vecchi non valgono più */
    if (overlay == OV_DETAILS && detail_gen != sources_generation()) {
        overlay = OV_NONE;
        changed = 1;
    }
    int need = pressed || changed || force_redraw || now_ms >= next_redraw;
    if (!need) return 0;
    refresh_queue_view();

    /* ingresso */
    if (dlg.open) dialog_input();
    else if (kb.open) keyboard_input();
    else if (overlay == OV_DETAILS) details_input();
    else if (overlay == OV_SOURCES) sources_input();
    else if (overlay == OV_USB) usb_input();
    else if (overlay == OV_ABOUT) about_input();
    else {
        int old_tab = tab;
        if (btn(BTN_L1)) { tab = (tab + TAB_COUNT - 1) % TAB_COUNT; pressed = 0; }
        if (btn(BTN_R1)) { tab = (tab + 1) % TAB_COUNT; pressed = 0; }
        if (tab != old_tab && tab == TAB_LIBRARY) library_scan_async();
        if (btn(BTN_R2) && tab == TAB_SEARCH) { tab = TAB_DOWNLOADS; pressed = 0; }
        switch (tab) {
        case TAB_SEARCH: search_input(); break;
        case TAB_DOWNLOADS: downloads_input(); break;
        case TAB_LIBRARY: library_input(); break;
        case TAB_SETTINGS: settings_input(); break;
        }
    }
    if (pressed) refresh_queue_view();
    force_redraw = 0;
    frame_no++;

    /* disegno */
    draw_background();
    draw_topbar();
    const char *screen = tab_name(tab);
    hint_t h[7];
    int nh = 0;
#define HINT(g, l) do { h[nh].glyph = (g); h[nh].label = (l); nh++; } while (0)
    gfx_clip(0, 86, SCREEN_W, SCREEN_H - 86 - 66);
    switch (overlay) {
    case OV_DETAILS:
        draw_details();
        screen = L("Dettagli", "Details");
        HINT(G_CROSS, L("Scarica", "Download")); HINT(G_SQUARE, L("Scarica tutto", "Download all"));
        HINT(G_TRIANGLE, L("Destinazione", "Destination"));
        HINT(G_R2, L("Download", "Downloads")); HINT(G_CIRCLE, L("Indietro", "Back"));
        break;
    case OV_SOURCES:
        draw_sources();
        screen = L("Sorgenti", "Sources");
        HINT(G_CROSS, sel_src == 0 ? L("Aggiungi", "Add") : L("Attiva/Disattiva", "Toggle"));
        if (sel_src > 0) { HINT(G_TRIANGLE, L("Aggiorna", "Refresh")); HINT(G_SQUARE, L("Rimuovi", "Remove")); }
        HINT(G_CIRCLE, L("Indietro", "Back"));
        break;
    case OV_USB:
        draw_usb();
        screen = "USB";
        HINT(G_CROSS, (nusb && usb_files[sel_usb].kind == UF_CATALOG) ? L("Importa sorgente", "Import source") : L("Installa", "Install"));
        HINT(G_TRIANGLE, L("Aggiorna", "Rescan")); HINT(G_CIRCLE, L("Indietro", "Back"));
        break;
    case OV_ABOUT:
        draw_about();
        screen = L("Informazioni", "About");
        HINT(G_CIRCLE, L("Indietro", "Back"));
        break;
    default:
        switch (tab) {
        case TAB_SEARCH:
            draw_search();
            HINT(G_CROSS, sel_search < 0 ? L("Scrivi", "Type") : L("Apri", "Open"));
            HINT(G_SQUARE, L("Cerca", "Search")); HINT(G_TRIANGLE, L("Aggiorna sorgenti", "Refresh sources"));
            HINT(G_L2, L("Regione", "Region")); HINT(G_R2, L("Download", "Downloads"));
            break;
        case TAB_DOWNLOADS: {
            draw_downloads();
            const char *act = L("Azione", "Action");
            if (nqv_vis > 0) {
                qstate_t s = qv[qv_index[CLAMP(sel_dl, 0, nqv_vis - 1)]].state;
                act = (s == Q_DOWNLOADING || s == Q_QUEUED) ? L("Pausa", "Pause")
                    : (s == Q_PAUSED) ? L("Riprendi", "Resume")
                    : (s == Q_ERROR) ? L("Riprova", "Retry")
                    : (s == Q_READY) ? L("Installa all'uscita", "Install on exit")
                    : (s == Q_DONE) ? L("Completato", "Done") : L("Attendi", "Wait");
            }
            HINT(G_CROSS, act); HINT(G_SQUARE, L("Rimuovi", "Remove")); HINT(G_TRIANGLE, "USB");
            HINT(G_SELECT, L("Pausa tutto", "Pause all")); HINT(G_START, L("Pulisci", "Clear"));
            break;
        }
        case TAB_LIBRARY:
            draw_library();
            HINT(G_CROSS, L("Cerca aggiornamenti", "Find updates")); HINT(G_TRIANGLE, L("Aggiorna", "Rescan"));
            break;
        case TAB_SETTINGS:
            draw_settings();
            HINT(G_CROSS, L("Seleziona", "Select")); HINT(G_DPAD, L("Cambia", "Change"));
            break;
        }
        if (overlay == OV_NONE) HINT(G_L1, L("Schede", "Tabs"));
        break;
    }
    gfx_noclip();
    if (kb.open) {
        draw_keyboard();
        nh = 0;
        screen = L("Tastiera", "Keyboard");
        HINT(G_CROSS, L("Scrivi", "Type")); HINT(G_SQUARE, L("Cancella", "Delete")); HINT(G_TRIANGLE, L("Spazio", "Space"));
        HINT(G_R2, L("Maiusc", "Shift")); HINT(G_START, "OK"); HINT(G_CIRCLE, L("Annulla", "Cancel"));
    }
    if (dlg.open) {
        draw_dialog();
        nh = 0;
        HINT(G_CROSS, L("Conferma", "Confirm")); HINT(G_CIRCLE, L("Annulla", "Cancel"));
    }
#undef HINT
    draw_footer(screen, h, nh);
    draw_toasts();

    /* quando ridisegnare la prossima volta se non succede nulla */
    uint64_t interval = 1000;
    if (q_active > 0) interval = 250;
    if (njobs > 0 || library_busy() || usb_scan_state == 1 || q_working > 0) interval = MIN(interval, 90);
    if (kb.open) interval = MIN(interval, 250);
    for (int i = 0; i < ntoasts; i++) {
        uint64_t left = toasts[i].until > now_ms ? toasts[i].until - now_ms : 0;
        if (left <= 450) interval = MIN(interval, 50);
        else interval = MIN(interval, left - 450);
    }
    next_redraw = now_ms + MAX(interval, 16);
    return 1;
}
