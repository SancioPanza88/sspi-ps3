#include "library.h"
#include "platform.h"
#include "util.h"

#include <stdlib.h>
#include <string.h>

#define LIB_MAX 2000

static lib_entry_t *g_lib;
static int g_nlib;

static uint32_t le32(const unsigned char *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint16_t le16(const unsigned char *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

/* PARAM.SFO è little-endian anche sul PS3 */
int sfo_parse(const unsigned char *d, unsigned len, sfo_info_t *o)
{
    memset(o, 0, sizeof(*o));
    if (len < 20 || memcmp(d, "\0PSF", 4)) return -1;
    uint32_t key_start = le32(d + 8), data_start = le32(d + 12), count = le32(d + 16);
    if (key_start >= len || data_start >= len || count > 256 || 20 + count * 16 > len) return -1;
    for (uint32_t i = 0; i < count; i++) {
        const unsigned char *e = d + 20 + i * 16;
        uint16_t key_off = le16(e);
        uint16_t fmt = le16(e + 2);
        uint32_t dlen = le32(e + 4);
        uint32_t doff = le32(e + 12);
        if (key_start + key_off >= len || data_start + doff + dlen > len) continue;
        const char *key = (const char *)d + key_start + key_off;
        const unsigned char *val = d + data_start + doff;
        if (fmt != 0x0204 && fmt != 0x0004) continue; /* solo stringhe */
        char tmp[256];
        size_t n = MIN(dlen, sizeof(tmp) - 1);
        memcpy(tmp, val, n);
        tmp[n] = 0;
        if (!strcmp(key, "TITLE")) str_copy(o->title, tmp, sizeof(o->title));
        else if (!strcmp(key, "TITLE_ID")) str_copy(o->title_id, tmp, sizeof(o->title_id));
        else if (!strcmp(key, "VERSION")) str_copy(o->version, tmp, sizeof(o->version));
        else if (!strcmp(key, "APP_VER")) str_copy(o->app_ver, tmp, sizeof(o->app_ver));
        else if (!strcmp(key, "CATEGORY")) str_copy(o->category, tmp, sizeof(o->category));
        else if (!strcmp(key, "PS3_SYSTEM_VER")) str_copy(o->sys_ver, tmp, sizeof(o->sys_ver));
    }
    /* i titoli possono contenere a capo */
    for (char *c = o->title; *c; c++) if (*c == '\n' || *c == '\r') *c = ' ';
    return o->title_id[0] || o->title[0] ? 0 : -1;
}

int sfo_read(const char *path, sfo_info_t *out)
{
    size_t len;
    char *data = file_read_all(path, &len, 64 * 1024);
    if (!data) return -1;
    int rc = sfo_parse((const unsigned char *)data, (unsigned)len, out);
    free(data);
    return rc;
}

typedef struct { const char *root; lib_entry_t *list; int n; } scan_ctx_t;

static void scan_cb(const char *name, int is_dir, uint64_t size, void *ctx)
{
    scan_ctx_t *c = ctx;
    (void)size;
    if (!is_dir || name[0] == '.' || c->n >= LIB_MAX) return;
    char dir[512], sfo[600];
    path_join(dir, sizeof(dir), c->root, name);
    path_join(sfo, sizeof(sfo), dir, "PARAM.SFO");
    sfo_info_t info;
    if (sfo_read(sfo, &info) != 0) return;
    lib_entry_t *e = &c->list[c->n++];
    memset(e, 0, sizeof(*e));
    str_copy(e->title_id, info.title_id[0] ? info.title_id : name, sizeof(e->title_id));
    str_copy(e->title, info.title[0] ? info.title : name, sizeof(e->title));
    str_copy(e->version, info.app_ver[0] ? info.app_ver : info.version, sizeof(e->version));
    str_copy(e->category, info.category, sizeof(e->category));
    str_copy(e->path, dir, sizeof(e->path));
}

static int cmp_lib(const void *a, const void *b)
{
    const lib_entry_t *x = a, *y = b;
    char nx[256], ny[256];
    search_normalize(x->title, nx, sizeof(nx));
    search_normalize(y->title, ny, sizeof(ny));
    int c = strcmp(nx, ny);
    return c ? c : strcmp(x->title_id, y->title_id);
}

static int build(lib_entry_t **out)
{
    char root[512];
#ifdef SSPI_PS3
    str_copy(root, "/dev_hdd0/game", sizeof(root));
#else
    const char *hr = getenv("SSPI_ROOT");
    str_printf(root, sizeof(root), "%s/game", hr ? hr : "./host_root");
#endif
    scan_ctx_t c = { root, calloc(LIB_MAX, sizeof(lib_entry_t)), 0 };
    *out = c.list;
    if (!c.list) return 0;
    plat_list_dir(root, scan_cb, &c);
    qsort(c.list, (size_t)c.n, sizeof(lib_entry_t), cmp_lib);
    return c.n;
}

void library_scan(void)
{
    lib_entry_t *list;
    int n = build(&list);
    if (!list) return;
    free(g_lib);
    g_lib = list;
    g_nlib = n;
}

/* scansione in background: centinaia di PARAM.SFO non devono bloccare l'interfaccia */
static lib_entry_t *g_new;
static int g_nnew;
static volatile int g_scan_state; /* 0 fermo, 1 in corso, 2 pronto */

static void scan_thread(void *arg)
{
    (void)arg;
    g_nnew = build(&g_new);
    g_scan_state = 2;
}

void library_scan_async(void)
{
    if (g_scan_state != 0) return;
    g_scan_state = 1;
    if (plat_thread_start(scan_thread, NULL, "sspi_library", 256) != 0) g_scan_state = 0;
}

int library_poll(void)
{
    if (g_scan_state != 2) return 0;
    if (g_new) {
        free(g_lib);
        g_lib = g_new;
        g_nlib = g_nnew;
    }
    g_new = NULL;
    g_scan_state = 0;
    return 1;
}

int library_busy(void) { return g_scan_state == 1; }

int library_count(void) { return g_nlib; }
const lib_entry_t *library_get(int i) { return (i >= 0 && i < g_nlib) ? &g_lib[i] : NULL; }

const lib_entry_t *library_find(const char *id)
{
    if (!id || !id[0]) return NULL;
    for (int i = 0; i < g_nlib; i++) if (str_eq_ci(g_lib[i].title_id, id)) return &g_lib[i];
    return NULL;
}

const char *library_category_label(const char *cat)
{
    if (!strcmp(cat, "HG")) return L("Gioco / App", "Game / App");
    if (!strcmp(cat, "GD")) return L("Dati / Aggiornamento", "Data / Update");
    if (!strcmp(cat, "DG")) return L("Gioco su disco", "Disc game");
    if (!strcmp(cat, "AP") || !strcmp(cat, "AM") || !strcmp(cat, "AV") || !strcmp(cat, "AT")) return "App";
    if (!strcmp(cat, "1P")) return "PS1 Classic";
    if (!strcmp(cat, "2P")) return "PS2 Classic";
    if (!strcmp(cat, "MN")) return "PSP Minis";
    if (!strcmp(cat, "PE") || !strcmp(cat, "PP")) return "PSP";
    return cat[0] ? cat : "?";
}
