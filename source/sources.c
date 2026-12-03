#include "sources.h"
#include "json.h"
#include "util.h"
#include "platform.h"
#include "sha256.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>

#define MAX_SOURCES 32
#define MAX_CATALOG_BYTES (24 * 1024 * 1024)
#define MAX_TITLES_PER_SOURCE 60000

static source_t g_src[MAX_SOURCES];
static int g_nsrc;
static int g_gen;

static void fix_indices(source_t *s, int idx);

int sources_count(void) { return g_nsrc; }
source_t *sources_get(int i) { return (i >= 0 && i < g_nsrc) ? &g_src[i] : NULL; }
int sources_generation(void) { return g_gen; }

int sources_total_titles(void)
{
    int n = 0;
    for (int i = 0; i < g_nsrc; i++) if (g_src[i].enabled) n += g_src[i].ntitles;
    return n;
}

int sources_enabled_count(void)
{
    int n = 0;
    for (int i = 0; i < g_nsrc; i++) if (g_src[i].enabled) n++;
    return n;
}

const char *pkg_kind_label(const char *k)
{
    if (!strcmp(k, "base")) return L("Gioco base", "Base package");
    if (!strcmp(k, "update")) return L("Aggiornamento", "Update");
    if (!strcmp(k, "dlc")) return "DLC";
    if (!strcmp(k, "theme")) return L("Tema", "Theme");
    if (!strcmp(k, "homebrew")) return "Homebrew";
    if (!strcmp(k, "file")) return L("File", "File");
    return L("Pacchetto", "Package");
}

/* ---------------- gestione memoria ---------------- */

static void free_titles(source_t *s)
{
    for (int i = 0; i < s->ntitles; i++) {
        title_t *t = &s->titles[i];
        for (int j = 0; j < t->npkgs; j++) {
            pkg_entry_t *p = &t->pkgs[j];
            free(p->label); free(p->url); free(p->password); free(p->version); free(p->fw); free(p->file_name);
        }
        free(t->pkgs);
        free(t->name); free(t->norm); free(t->group); free(t->desc); free(t->cover);
    }
    free(s->titles);
    s->titles = NULL;
    s->ntitles = s->npkgs = 0;
}

void sources_free_all(void)
{
    for (int i = 0; i < g_nsrc; i++) free_titles(&g_src[i]);
    g_nsrc = 0;
    g_gen++;
}

/* ---------------- normalizzazione ---------------- */

static const char *kind_normalize(const char *k, const char *name)
{
    char low[32];
    str_copy(low, k ? k : "", sizeof(low));
    for (char *p = low; *p; p++) *p = (char)tolower((unsigned char)*p);
    if (!strcmp(low, "base") || !strcmp(low, "game") || !strcmp(low, "app")) return "base";
    if (!strcmp(low, "update") || !strcmp(low, "patch")) return "update";
    if (!strcmp(low, "dlc") || !strcmp(low, "addon") || !strcmp(low, "add-on")) return "dlc";
    if (!strcmp(low, "theme")) return "theme";
    if (!strcmp(low, "homebrew") || !strcmp(low, "hb")) return "homebrew";
    if (name) {
        if (str_find_ci(name, "update") || str_find_ci(name, "patch")) return "update";
        if (str_find_ci(name, "dlc")) return "dlc";
        if (str_find_ci(name, "theme")) return "theme";
    }
    return low[0] ? "unknown" : "base";
}

static void region_normalize(const char *in, char out[8])
{
    char r[16];
    str_copy(r, in ? in : "", sizeof(r));
    str_trim(r);
    str_upper(r);
    if (!strcmp(r, "USA")) strcpy(r, "US");
    else if (!strcmp(r, "EUR") || !strcmp(r, "EUROPE")) strcpy(r, "EU");
    else if (!strcmp(r, "JPN") || !strcmp(r, "JAP") || !strcmp(r, "JAPAN")) strcpy(r, "JP");
    else if (!strcmp(r, "ASA") || !strcmp(r, "AS")) strcpy(r, "ASIA");
    str_copy(out, r, 8);
}

/* Regione dedotta dal Title ID del PS3 (BLUS/NPUB = US, BLES/NPEB = EU, ...) */
static void region_from_id(const char *id, char out[8])
{
    out[0] = 0;
    if (strlen(id) < 4) return;
    char c = (char)toupper((unsigned char)id[2]);
    if (id[0] == 'B' || id[0] == 'N') {
        if (c == 'U') strcpy(out, "US");
        else if (c == 'E') strcpy(out, "EU");
        else if (c == 'J') strcpy(out, "JP");
        else if (c == 'A' || c == 'H' || c == 'K') strcpy(out, "ASIA");
    }
}

/* Chiave di raggruppamento (come GameKey di SSPI): nome normalizzato senza tag di regione */
static char *group_key(const char *norm)
{
    static const char *drop[] = { "usa", "us", "eur", "eu", "europe", "jp", "jpn", "japan", "asia", "ps3", "psn" };
    sbuf_t b; sb_init(&b);
    const char *p = norm;
    while (*p) {
        const char *s = p;
        while (*p && *p != ' ') p++;
        size_t n = (size_t)(p - s);
        int skip = 0;
        for (size_t i = 0; i < ARRAY_LEN(drop); i++)
            if (strlen(drop[i]) == n && !strncmp(drop[i], s, n)) skip = 1;
        if (!skip) { if (b.len) sb_add(&b, " "); sb_addn(&b, s, n); }
        while (*p == ' ') p++;
    }
    if (!b.data) return str_dup(norm);
    return b.data;
}

static void finalize_title(title_t *t)
{
    char buf[1024];
    search_normalize(t->name, buf, sizeof(buf));
    t->norm = str_dup(buf);
    t->group = group_key(buf);
    if (!t->region[0]) region_from_id(t->title_id, t->region);
}

/* ---------------- parser catalogo JSON ---------------- */

static char *dup_field(const json_t *o, const char *k1, const char *k2)
{
    const char *v = json_str(o, k1, NULL);
    if (!v && k2) v = json_str(o, k2, NULL);
    return v ? str_dup(v) : NULL;
}

static int valid_url(const char *u)
{
    return u && (str_starts(u, "http://") || str_starts(u, "https://")) && !strchr(u, ' ');
}

static void parse_pkg(pkg_entry_t *p, const json_t *row, const char *title_name)
{
    memset(p, 0, sizeof(*p));
    const char *kind = json_str(row, "kind", json_str(row, "type", ""));
    p->label = dup_field(row, "label", "name");
    str_copy(p->kind, kind_normalize(kind, p->label ? p->label : title_name), sizeof(p->kind));
    p->url = dup_field(row, "url", "link");
    p->version = dup_field(row, "version", NULL);
    p->fw = dup_field(row, "requiredFirmware", "firmware");
    p->file_name = dup_field(row, "fileName", "filename");
    p->password = dup_field(row, "archivePassword", "password");
    double sz = json_num(row, "size", 0);
    p->size = sz > 0 ? (uint64_t)sz : 0;
    const char *sha = json_str(row, "sha256", "");
    if (strlen(sha) == 64) { str_copy(p->sha256, sha, sizeof(p->sha256)); for (char *c = p->sha256; *c; c++) *c = (char)tolower((unsigned char)*c); }
}

static int parse_json_catalog(source_t *s, const char *text, size_t len, char *err, size_t en)
{
    char perr[160];
    json_t *root = json_parse(text, len, perr, sizeof(perr));
    if (!root) { str_printf(err, en, "%s: %s", L("JSON non valido", "Invalid JSON"), perr); return -1; }
    const json_t *titles = json_get(root, "titles");
    if (!titles && root->type == JSON_ARRAY) titles = root;
    if (!titles || titles->type != JSON_ARRAY) {
        json_free(root);
        str_copy(err, L("Il catalogo non contiene l'elenco \"titles\".", "The catalog has no \"titles\" list."), en);
        return -1;
    }
    if (root->type == JSON_OBJECT) {
        const char *name = json_str(root, "name", NULL);
        if (name && !s->name[0]) str_copy(s->name, name, sizeof(s->name));
        const char *id = json_str(root, "id", NULL);
        if (id && !s->id[0]) str_copy(s->id, id, sizeof(s->id));
        const char *desc = json_str(root, "description", NULL);
        if (desc) str_copy(s->desc, desc, sizeof(s->desc));
    }
    int n = MIN(titles->count, MAX_TITLES_PER_SOURCE);
    s->titles = calloc((size_t)(n ? n : 1), sizeof(title_t));
    if (!s->titles) { json_free(root); str_copy(err, L("Memoria insufficiente", "Out of memory"), en); return -1; }
    int count = 0;
    for (const json_t *row = titles->child; row && count < n; row = row->next) {
        if (row->type != JSON_OBJECT) continue;
        title_t *t = &s->titles[count];
        const char *name = json_str(row, "name", json_str(row, "title", NULL));
        const char *id = json_str(row, "titleId", json_str(row, "id", ""));
        if (!name || !name[0]) continue;
        memset(t, 0, sizeof(*t));
        str_copy(t->title_id, id, sizeof(t->title_id));
        str_upper(t->title_id);
        region_normalize(json_str(row, "region", ""), t->region);
        t->name = str_dup(name);
        t->desc = dup_field(row, "description", NULL);
        t->cover = dup_field(row, "cover", NULL);
        if (t->cover && !valid_url(t->cover)) { free(t->cover); t->cover = NULL; }
        const json_t *pk = json_get(row, "packages");
        int np = (pk && pk->type == JSON_ARRAY) ? pk->count : 0;
        int single = (!np && valid_url(json_str(row, "url", NULL)));
        t->pkgs = calloc((size_t)(np + single ? np + single : 1), sizeof(pkg_entry_t));
        if (!t->pkgs) break;
        if (single) {
            parse_pkg(&t->pkgs[0], row, name);
            free(t->pkgs[0].label); t->pkgs[0].label = NULL;
            t->npkgs = 1;
        } else {
            for (const json_t *pr = pk ? pk->child : NULL; pr; pr = pr->next) {
                if (pr->type != JSON_OBJECT) continue;
                pkg_entry_t *p = &t->pkgs[t->npkgs];
                parse_pkg(p, pr, name);
                if (!valid_url(p->url)) {
                    free(p->label); free(p->url); free(p->password); free(p->version); free(p->fw); free(p->file_name);
                    continue;
                }
                t->npkgs++;
            }
        }
        finalize_title(t);
        s->npkgs += t->npkgs;
        count++;
    }
    s->ntitles = count;
    json_free(root);
    return 0;
}

/* ---------------- parser catalogo TSV / CSV ---------------- */

enum { C_ID, C_REGION, C_NAME, C_URL, C_SIZE, C_SHA, C_KIND, C_VERSION, C_PASSWORD, C_COUNT };

static int split_line(char *line, char sep, char **cols, int max)
{
    int n = 0;
    char *p = line;
    while (n < max) {
        cols[n++] = p;
        char *q = strchr(p, sep);
        if (!q) break;
        *q = 0;
        p = q + 1;
    }
    for (int i = 0; i < n; i++) {
        str_trim(cols[i]);
        size_t l = strlen(cols[i]);
        if (l >= 2 && cols[i][0] == '"' && cols[i][l - 1] == '"') { cols[i][l - 1] = 0; cols[i]++; }
    }
    return n;
}

static int header_col(const char *h)
{
    char k[64];
    search_normalize(h, k, sizeof(k));
    if (!strcmp(k, "title id") || !strcmp(k, "titleid") || !strcmp(k, "id")) return C_ID;
    if (!strcmp(k, "region")) return C_REGION;
    if (!strcmp(k, "name") || !strcmp(k, "title")) return C_NAME;
    if (!strcmp(k, "pkg direct link") || !strcmp(k, "url") || !strcmp(k, "link") || !strcmp(k, "pkg link")) return C_URL;
    if (!strcmp(k, "file size") || !strcmp(k, "size")) return C_SIZE;
    if (!strcmp(k, "sha256")) return C_SHA;
    if (!strcmp(k, "type") || !strcmp(k, "kind")) return C_KIND;
    if (!strcmp(k, "version")) return C_VERSION;
    if (!strcmp(k, "password")) return C_PASSWORD;
    return -1;
}

static int parse_tsv_catalog(source_t *s, char *text, char *err, size_t en)
{
    int map[C_COUNT];
    for (int i = 0; i < C_COUNT; i++) map[i] = -1;
    char sep = strchr(text, '\t') ? '\t' : (strchr(text, ';') ? ';' : ',');
    char *cols[32];
    char *line = text, *next;
    int have_header = 0, first = 1;
    int cap = 256, count = 0;
    s->titles = calloc((size_t)cap, sizeof(title_t));
    if (!s->titles) return -1;
    for (; line && *line; line = next) {
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        size_t l = strlen(line);
        if (l && line[l - 1] == '\r') line[l - 1] = 0;
        if (!line[0] || line[0] == '#') continue;
        int n = split_line(line, sep, cols, 32);
        if (first) {
            first = 0;
            int found = 0;
            for (int i = 0; i < n; i++) { int c = header_col(cols[i]); if (c >= 0 && map[c] < 0) { map[c] = i; found++; } }
            if (found >= 2 && map[C_URL] >= 0) { have_header = 1; continue; }
            /* nessuna intestazione: TITLEID, REGION, NAME, URL[, SIZE] */
            for (int i = 0; i < C_COUNT; i++) map[i] = -1;
            map[C_ID] = 0; map[C_REGION] = 1; map[C_NAME] = 2; map[C_URL] = 3; map[C_SIZE] = 4;
        }
        (void)have_header;
#define COL(c) ((map[c] >= 0 && map[c] < n) ? cols[map[c]] : "")
        const char *url = COL(C_URL);
        const char *name = COL(C_NAME);
        if (!valid_url(url) || !name[0]) continue;
        char id[12], region[8];
        str_copy(id, COL(C_ID), sizeof(id));
        str_upper(id);
        region_normalize(COL(C_REGION), region);
        /* raggruppa righe consecutive dello stesso titolo */
        title_t *t = NULL;
        if (count > 0) {
            title_t *prev = &s->titles[count - 1];
            if (!strcmp(prev->title_id, id) && !strcmp(prev->name, name)) t = prev;
        }
        if (!t) {
            if (count >= MAX_TITLES_PER_SOURCE) break;
            if (count == cap) {
                title_t *nt = realloc(s->titles, sizeof(title_t) * (size_t)cap * 2);
                if (!nt) break;
                memset(nt + cap, 0, sizeof(title_t) * (size_t)cap);
                s->titles = nt;
                cap *= 2;
            }
            t = &s->titles[count++];
            memset(t, 0, sizeof(*t));
            str_copy(t->title_id, id, sizeof(t->title_id));
            str_copy(t->region, region, sizeof(t->region));
            t->name = str_dup(name);
            finalize_title(t);
        }
        pkg_entry_t *np = realloc(t->pkgs, sizeof(pkg_entry_t) * (size_t)(t->npkgs + 1));
        if (!np) break;
        t->pkgs = np;
        pkg_entry_t *p = &t->pkgs[t->npkgs++];
        memset(p, 0, sizeof(*p));
        p->url = str_dup(url);
        str_copy(p->kind, kind_normalize(COL(C_KIND), name), sizeof(p->kind));
        if (COL(C_VERSION)[0]) p->version = str_dup(COL(C_VERSION));
        if (COL(C_PASSWORD)[0]) p->password = str_dup(COL(C_PASSWORD));
        p->size = (uint64_t)strtoull(COL(C_SIZE), NULL, 10);
        if (strlen(COL(C_SHA)) == 64) {
            str_copy(p->sha256, COL(C_SHA), sizeof(p->sha256));
            for (char *c = p->sha256; *c; c++) *c = (char)tolower((unsigned char)*c);
        }
        s->npkgs++;
#undef COL
    }
    s->ntitles = count;
    if (!count) {
        str_copy(err, L("Nessun pacchetto valido trovato nel file.", "No valid package found in the file."), en);
        return -1;
    }
    return 0;
}

static int parse_catalog(source_t *s, char *text, size_t len, char *err, size_t en)
{
    free_titles(s);
    const char *p = text;
    while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t' || (unsigned char)*p == 0xEF || (unsigned char)*p == 0xBB || (unsigned char)*p == 0xBF) p++;
    if (*p == '{' || *p == '[') return parse_json_catalog(s, text, len, err, en);
    if (*p == '<') {
        str_copy(err, L("Il link restituisce una pagina web, non un catalogo.", "The link returns a web page, not a catalog."), en);
        return -1;
    }
    return parse_tsv_catalog(s, text, err, en);
}

/* ---------------- registro sorgenti ---------------- */

static void registry_path(char *out, size_t n) { path_join(out, n, plat_data_dir(), "sources.json"); }

static void catalog_path(const source_t *s, char *out, size_t n)
{
    char dir[512];
    path_join(dir, sizeof(dir), plat_data_dir(), "sources");
    path_join(out, n, dir, s->file);
}

void sources_save_registry(void)
{
    sbuf_t b; sb_init(&b);
    sb_add(&b, "[\n");
    for (int i = 0; i < g_nsrc; i++) {
        source_t *s = &g_src[i];
        sb_add(&b, "  {\"id\": "); sb_json_str(&b, s->id);
        sb_add(&b, ", \"name\": "); sb_json_str(&b, s->name);
        sb_add(&b, ", \"url\": "); sb_json_str(&b, s->url);
        sb_add(&b, ", \"file\": "); sb_json_str(&b, s->file);
        sb_printf(&b, ", \"enabled\": %s, \"updated\": %u}%s\n", s->enabled ? "true" : "false", (unsigned)s->updated,
                  i + 1 < g_nsrc ? "," : "");
    }
    sb_add(&b, "]\n");
    char p[512];
    registry_path(p, sizeof(p));
    file_write_atomic(p, b.data, b.len);
    sb_free(&b);
}

static int load_source_file(source_t *s)
{
    char p[600];
    size_t len;
    catalog_path(s, p, sizeof(p));
    char *text = file_read_all(p, &len, MAX_CATALOG_BYTES);
    if (!text) { str_copy(s->error, L("File del catalogo mancante", "Catalog file missing"), sizeof(s->error)); return -1; }
    int rc = parse_catalog(s, text, len, s->error, sizeof(s->error));
    free(text);
    if (rc == 0) s->error[0] = 0;
    fix_indices(s, (int)(s - g_src));
    return rc;
}

int sources_find_id(const char *id)
{
    for (int i = 0; i < g_nsrc; i++) if (!strcmp(g_src[i].id, id)) return i;
    return -1;
}

void sources_catalog_path(int i, char *out, size_t n)
{
    if (i < 0 || i >= g_nsrc) { out[0] = 0; return; }
    catalog_path(&g_src[i], out, n);
}

static int g_lazy;

/* Legge solo l'elenco delle sorgenti: i cataloghi li carica l'interfaccia in background */
void sources_init_registry(void)
{
    g_lazy = 1;
    sources_init();
    g_lazy = 0;
}

void sources_init(void)
{
    char p[512], dir[512];
    sources_free_all();
    path_join(dir, sizeof(dir), plat_data_dir(), "sources");
    plat_mkdirs(dir);
    registry_path(p, sizeof(p));
    size_t len;
    char *text = file_read_all(p, &len, 1024 * 1024);
    if (!text) return;
    json_t *root = json_parse(text, len, NULL, 0);
    free(text);
    if (!root || root->type != JSON_ARRAY) { json_free(root); return; }
    for (const json_t *e = root->child; e && g_nsrc < MAX_SOURCES; e = e->next) {
        source_t *s = &g_src[g_nsrc];
        memset(s, 0, sizeof(*s));
        str_copy(s->id, json_str(e, "id", ""), sizeof(s->id));
        str_copy(s->name, json_str(e, "name", ""), sizeof(s->name));
        str_copy(s->url, json_str(e, "url", ""), sizeof(s->url));
        str_copy(s->file, json_str(e, "file", ""), sizeof(s->file));
        s->enabled = json_bool(e, "enabled", 1);
        s->updated = (uint32_t)json_num(e, "updated", 0);
        if (!s->file[0] || strchr(s->file, '/')) continue;
        g_nsrc++;
        if (!g_lazy) load_source_file(s);
    }
    json_free(root);
    g_gen++;
}

static void make_id(const char *seed, char *out, size_t n)
{
    sspi_sha256_t c; uint8_t d[32]; char hex[65];
    sspi_sha256_init(&c);
    sspi_sha256_update(&c, seed, strlen(seed));
    sspi_sha256_final(&c, d);
    sspi_sha256_hex(d, hex);
    hex[12] = 0;
    str_copy(out, hex, n);
}

static void fix_indices(source_t *s, int idx)
{
    for (int t = 0; t < s->ntitles; t++) s->titles[t].source = idx;
}

int sources_parse_file(const char *path, source_t *out, char *err, size_t en)
{
    size_t len;
    memset(out, 0, sizeof(*out));
    char *text = file_read_all(path, &len, MAX_CATALOG_BYTES);
    if (!text) { str_copy(err, L("Catalogo vuoto o troppo grande.", "Catalog empty or too large."), en); return -1; }
    int rc = parse_catalog(out, text, len, err, en);
    free(text);
    if (rc != 0) free_titles(out);
    return rc;
}

void sources_discard(source_t *parsed) { free_titles(parsed); }

int sources_commit(source_t *parsed, const char *text_path, int move_text, const char *origin_url, int replace,
                   char *err, size_t en)
{
    /* un URL già presente aggiorna la sorgente esistente */
    if (replace < 0 && origin_url && origin_url[0])
        for (int i = 0; i < g_nsrc; i++) if (!strcmp(g_src[i].url, origin_url)) replace = i;
    if (replace >= g_nsrc) replace = -1;
    if (replace < 0 && g_nsrc >= MAX_SOURCES) {
        free_titles(parsed);
        str_copy(err, L("Troppe sorgenti installate.", "Too many sources installed."), en);
        return -1;
    }
    int slot;
    source_t *s;
    if (replace >= 0) {
        slot = replace;
        s = &g_src[slot];
        free_titles(s);
        s->titles = parsed->titles;
        s->ntitles = parsed->ntitles;
        s->npkgs = parsed->npkgs;
        if (parsed->name[0]) str_copy(s->name, parsed->name, sizeof(s->name));
        if (parsed->desc[0]) str_copy(s->desc, parsed->desc, sizeof(s->desc));
    } else {
        slot = g_nsrc;
        s = &g_src[slot];
        *s = *parsed;
        char id[64];
        const char *seed = origin_url && origin_url[0] ? origin_url : text_path;
        if (parsed->id[0]) { str_copy(id, parsed->id, sizeof(id)); path_sanitize_name(id); }
        else make_id(seed, id, sizeof(id));
        for (int i = 0; i < g_nsrc; i++)
            if (!strcmp(g_src[i].id, id)) {
                char h[16];
                make_id(seed, h, 8);
                str_cat(id, "-", sizeof(id));
                str_cat(id, h, sizeof(id));
                break;
            }
        str_copy(s->id, id, sizeof(s->id));
        str_copy(s->url, origin_url ? origin_url : "", sizeof(s->url));
        str_printf(s->file, sizeof(s->file), "%s.cat", id);
        if (!s->name[0]) {
            if (origin_url && origin_url[0]) {
                char host[96];
                const char *h = strstr(origin_url, "://");
                str_copy(host, h ? h + 3 : origin_url, sizeof(host));
                char *slash = strchr(host, '/');
                if (slash) *slash = 0;
                str_copy(s->name, host, sizeof(s->name));
            } else {
                str_copy(s->name, path_basename(text_path), sizeof(s->name));
            }
        }
        s->enabled = 1;
        g_nsrc++;
    }
    memset(parsed, 0, sizeof(*parsed));
    fix_indices(s, slot);
    s->updated = (uint32_t)time(NULL);
    s->error[0] = 0;
    char dest[600];
    catalog_path(s, dest, sizeof(dest));
    if (strcmp(dest, text_path) != 0) {
        plat_unlink(dest);
        if (!move_text || plat_rename(text_path, dest) != 0) file_copy(text_path, dest, NULL, NULL, NULL);
    }
    sources_save_registry();
    g_gen++;
    return slot;
}

int sources_install_file(const char *path, const char *origin_url, int replace, char *err, size_t en)
{
    source_t parsed;
    if (sources_parse_file(path, &parsed, err, en) != 0) return -1;
    return sources_commit(&parsed, path, 0, origin_url, replace, err, en);
}

void sources_remove(int i)
{
    if (i < 0 || i >= g_nsrc) return;
    char p[600];
    catalog_path(&g_src[i], p, sizeof(p));
    plat_unlink(p);
    free_titles(&g_src[i]);
    memmove(&g_src[i], &g_src[i + 1], sizeof(source_t) * (size_t)(g_nsrc - i - 1));
    g_nsrc--;
    /* aggiorna gli indici sorgente dei titoli */
    for (int k = 0; k < g_nsrc; k++)
        for (int t = 0; t < g_src[k].ntitles; t++) g_src[k].titles[t].source = k;
    sources_save_registry();
    g_gen++;
}

void sources_toggle(int i)
{
    if (i < 0 || i >= g_nsrc) return;
    g_src[i].enabled = !g_src[i].enabled;
    sources_save_registry();
    g_gen++;
}

/* ---------------- ricerca (porting di SearchRank di SSPI) ---------------- */

static const char *roman[] = { "i", "ii", "iii", "iv", "v", "vi", "vii", "viii", "ix", "x",
                               "xi", "xii", "xiii", "xiv", "xv", "xvi", "xvii", "xviii", "xix", "xx" };

static int number_word(const char *w, size_t n)
{
    for (size_t i = 0; i < ARRAY_LEN(roman); i++)
        if (strlen(roman[i]) == n && !strncmp(roman[i], w, n)) return (int)i + 1;
    if (n == 0 || n > 4) return -1;
    int v = 0;
    for (size_t i = 0; i < n; i++) { if (!isdigit((unsigned char)w[i])) return -1; v = v * 10 + (w[i] - '0'); }
    return v;
}

static int word_matches(const char *text, const char *w, size_t n)
{
    int num = number_word(w, n);
    if (num < 0) {
        /* sottostringa */
        for (const char *p = text; *p; p++) if (!strncmp(p, w, n)) return 1;
        return 0;
    }
    /* i numeri dei seguiti sono parole intere: II trova 2, ma mai III o 2026 */
    const char *p = text;
    while (*p) {
        const char *s = p;
        while (*p && *p != ' ') p++;
        if (number_word(s, (size_t)(p - s)) == num) return 1;
        while (*p == ' ') p++;
    }
    return 0;
}

int search_rank(const char *id, const char *name, const char *q)
{
    if (!q[0]) return 4;
    if (id[0] && !strcmp(id, q)) return 0;
    if (!strcmp(name, q)) return 1;
    char text[1200];
    str_printf(text, sizeof(text), "%s %s", name, id);
    size_t ql = strlen(q);
    if (ql == 1 && isalpha((unsigned char)q[0])) {
        if (!strstr(text, q)) return -1;
        return str_starts(name, q) ? 2 : 3;
    }
    const char *p = q;
    while (*p) {
        const char *s = p;
        while (*p && *p != ' ') p++;
        if (!word_matches(text, s, (size_t)(p - s))) return -1;
        while (*p == ' ') p++;
    }
    return str_starts(name, q) ? 2 : 3;
}

static int cmp_result(const void *a, const void *b)
{
    const result_t *x = a, *y = b;
    if (x->rank != y->rank) return x->rank - y->rank;
    int c = strcmp(x->v[0]->norm, y->v[0]->norm);
    if (c) return c;
    return strcmp(x->v[0]->title_id, y->v[0]->title_id);
}

typedef struct { char *key; int idx; } gkey_t;

int sources_search(const char *query, int region, result_t **out)
{
    char q[512];
    search_normalize(query, q, sizeof(q));
    const char *region_name = region > 0 ? (region == 1 ? "US" : region == 2 ? "EU" : region == 3 ? "JP" : "ASIA") : "";
    int cap = 256, n = 0;
    result_t *res = malloc(sizeof(result_t) * (size_t)cap);
    if (!res) { *out = NULL; return 0; }
    /* indice per raggruppare: tabella hash semplice */
    int hcap = 4096;
    while (hcap < sources_total_titles() * 2) hcap *= 2;
    int *hash = malloc(sizeof(int) * (size_t)hcap);
    if (!hash) { free(res); *out = NULL; return 0; }
    for (int i = 0; i < hcap; i++) hash[i] = -1;

    for (int si = 0; si < g_nsrc; si++) {
        source_t *s = &g_src[si];
        if (!s->enabled) continue;
        for (int ti = 0; ti < s->ntitles; ti++) {
            title_t *t = &s->titles[ti];
            if (region_name[0] && t->region[0] && strcmp(t->region, region_name)) continue;
            char id_low[16];
            str_copy(id_low, t->title_id, sizeof(id_low));
            for (char *c = id_low; *c; c++) *c = (char)tolower((unsigned char)*c);
            int rank = search_rank(id_low, t->norm, q);
            if (rank < 0) continue;
            /* gruppo */
            uint32_t h = 2166136261u;
            for (const char *c = t->group; *c; c++) h = (h ^ (unsigned char)*c) * 16777619u;
            int slot = (int)(h & (uint32_t)(hcap - 1));
            int found = -1;
            while (hash[slot] >= 0) {
                if (!strcmp(res[hash[slot]].v[0]->group, t->group)) { found = hash[slot]; break; }
                slot = (slot + 1) & (hcap - 1);
            }
            if (found >= 0) {
                result_t *r = &res[found];
                if (rank < r->rank) r->rank = rank;
                if (r->nv < RESULT_MAX_VARIANTS) r->v[r->nv++] = t;
                r->npkgs += t->npkgs;
                if (t->region[0] && !strstr(r->regions, t->region) && strlen(r->regions) + 6 < sizeof(r->regions)) {
                    if (r->regions[0]) str_cat(r->regions, " · ", sizeof(r->regions));
                    str_cat(r->regions, t->region, sizeof(r->regions));
                }
                continue;
            }
            if (n == cap) {
                result_t *nr = realloc(res, sizeof(result_t) * (size_t)cap * 2);
                if (!nr) break;
                res = nr;
                cap *= 2;
            }
            result_t *r = &res[n];
            memset(r, 0, sizeof(*r));
            r->v[0] = t;
            r->nv = 1;
            r->rank = rank;
            r->npkgs = t->npkgs;
            str_copy(r->regions, t->region, sizeof(r->regions));
            hash[slot] = n;
            n++;
        }
    }
    free(hash);
    qsort(res, (size_t)n, sizeof(result_t), cmp_result);
    *out = res;
    return n;
}
