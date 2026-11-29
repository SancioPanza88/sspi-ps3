#include "install.h"
#include "platform.h"
#include "library.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#define COPY_BUF (4 * 1024 * 1024)

int install_is_usb(const char *path)
{
    for (int i = 0; i < plat_usb_count(); i++)
        if (str_starts(path, plat_usb_root(i))) return 1;
    return 0;
}

static void unique_path(char *path, size_t n)
{
    if (!plat_exists(path)) return;
    char base[700], ext[32] = "";
    str_copy(base, path, sizeof(base));
    char *slash = strrchr(base, '/');
    char *dot = strrchr(base, '.');
    if (dot && (!slash || dot > slash) && strlen(dot) < sizeof(ext)) { str_copy(ext, dot, sizeof(ext)); *dot = 0; }
    for (int i = 2; i < 1000; i++) {
        str_printf(path, n, "%s (%d)%s", base, i, ext);
        if (!plat_exists(path)) return;
    }
}

/* copia [offset, offset+len) di src in dst */
static int copy_range(FILE *in, uint64_t offset, uint64_t len, const char *dst, char *buf, uint64_t *done,
                      uint64_t total, const inst_ctx_t *c)
{
    FILE *out = fopen(dst, "wb");
    if (!out) return -2;
    if (fseek(in, (long)offset, SEEK_SET) != 0) { fclose(out); return -1; }
    uint64_t left = len;
    int rc = 0;
    while (left > 0) {
        if (c && c->cancel && *c->cancel) { rc = -4; break; }
        size_t want = (size_t)MIN((uint64_t)COPY_BUF, left);
        size_t r = fread(buf, 1, want, in);
        if (r == 0) { rc = -1; break; }
        if (fwrite(buf, 1, r, out) != r) { rc = -2; break; }
        left -= r;
        *done += r;
        if (c && c->progress) c->progress(*done, total, c->ctx);
    }
    if (fclose(out) != 0 && rc == 0) rc = -2;
    if (rc != 0) plat_unlink(dst);
    return rc;
}

static void copy_error(int rc, char *err, size_t en)
{
    if (rc == -4) str_copy(err, L("Interrotto", "Interrupted"), en);
    else if (rc == -2) str_copy(err, L("Scrittura non riuscita sulla destinazione (spazio esaurito?).", "Could not write to the destination (out of space?)."), en);
    else str_copy(err, L("Lettura del file non riuscita.", "Could not read the file."), en);
}

int move_or_copy_file(const char *src, const char *dst, uint64_t split_size, int split_iso, const inst_ctx_t *c,
                      char *err, size_t en)
{
    char parent[700];
    str_copy(parent, dst, sizeof(parent));
    char *s = strrchr(parent, '/');
    if (s) { *s = 0; plat_mkdirs(parent); }
    int64_t size = plat_file_size(src);
    if (size < 0) { str_copy(err, L("File di origine non trovato.", "Source file not found."), en); return -1; }
    /* su FAT32 un file oltre il limite va sempre diviso: niente rename */
    int must_split = split_size && (uint64_t)size > FAT32_MAX_FILE;
    if (!must_split && !(c && c->keep_source) && plat_rename(src, dst) == 0) return 0;
    uint64_t free_b = plat_free_space(dst);
    if (free_b && free_b < (uint64_t)size) {
        char a[32], b[32];
        format_size((uint64_t)size, a, sizeof(a));
        format_size(free_b, b, sizeof(b));
        str_printf(err, en, "%s (%s, %s %s)", L("Spazio insufficiente sulla destinazione", "Not enough space on the destination"),
                   a, L("liberi", "free"), b);
        return -1;
    }
    char *buf = malloc(COPY_BUF);
    FILE *in = fopen(src, "rb");
    if (!buf || !in) { free(buf); if (in) fclose(in); str_copy(err, L("Lettura del file non riuscita.", "Could not read the file."), en); return -1; }
    uint64_t done = 0;
    int rc = 0;
    if (must_split) {
        uint64_t parts = ((uint64_t)size + split_size - 1) / split_size;
        for (uint64_t i = 0; i < parts && rc == 0; i++) {
            char part[760];
            if (split_iso) str_printf(part, sizeof(part), "%s.%u", dst, (unsigned)i);
            else str_printf(part, sizeof(part), "%s.666%02u", dst, (unsigned)i);
            uint64_t off = i * split_size;
            rc = copy_range(in, off, MIN(split_size, (uint64_t)size - off), part, buf, &done, (uint64_t)size, c);
        }
    } else {
        rc = copy_range(in, 0, (uint64_t)size, dst, buf, &done, (uint64_t)size, c);
    }
    fclose(in);
    free(buf);
    if (rc != 0) { copy_error(rc, err, en); return -1; }
    if (!(c && c->keep_source)) plat_unlink(src);
    return 0;
}

/* ---------- alberi di cartelle ---------- */

typedef struct { char **names; int *dirs; uint64_t *sizes; int n, cap; } entries_t;

static void collect_cb(const char *name, int is_dir, uint64_t size, void *ctx)
{
    entries_t *e = ctx;
    if (e->n == e->cap) {
        int cap = e->cap ? e->cap * 2 : 32;
        char **nn = realloc(e->names, sizeof(char *) * (size_t)cap);
        int *nd = realloc(e->dirs, sizeof(int) * (size_t)cap);
        uint64_t *ns = realloc(e->sizes, sizeof(uint64_t) * (size_t)cap);
        if (nn) e->names = nn;
        if (nd) e->dirs = nd;
        if (ns) e->sizes = ns;
        if (!nn || !nd || !ns) return;
        e->cap = cap;
    }
    e->names[e->n] = str_dup(name);
    e->dirs[e->n] = is_dir;
    e->sizes[e->n] = size;
    e->n++;
}

static void entries_free(entries_t *e)
{
    for (int i = 0; i < e->n; i++) free(e->names[i]);
    free(e->names); free(e->dirs); free(e->sizes);
    memset(e, 0, sizeof(*e));
}

static uint64_t tree_size(const char *dir)
{
    entries_t e = { 0 };
    uint64_t total = 0;
    plat_list_dir(dir, collect_cb, &e);
    for (int i = 0; i < e.n; i++) {
        char p[1024];
        path_join(p, sizeof(p), dir, e.names[i]);
        total += e.dirs[i] ? tree_size(p) : e.sizes[i];
    }
    entries_free(&e);
    return total;
}

static int tree_has_big_file(const char *dir)
{
    entries_t e = { 0 };
    int big = 0;
    plat_list_dir(dir, collect_cb, &e);
    for (int i = 0; i < e.n && !big; i++) {
        char p[1024];
        path_join(p, sizeof(p), dir, e.names[i]);
        big = e.dirs[i] ? tree_has_big_file(p) : e.sizes[i] > FAT32_MAX_FILE;
    }
    entries_free(&e);
    return big;
}

typedef struct { const inst_ctx_t *outer; uint64_t base, total; } tree_prog_t;

static void tree_progress(uint64_t done, uint64_t total, void *ctx)
{
    tree_prog_t *t = ctx;
    (void)total;
    if (t->outer && t->outer->progress) t->outer->progress(t->base + done, t->total, t->outer->ctx);
}

static int copy_tree_rec(const char *src, const char *dst, int fat32, tree_prog_t *tp, char *err, size_t en)
{
    if (plat_mkdirs(dst) != 0) { str_copy(err, L("Impossibile creare la cartella di destinazione.", "Could not create the destination folder."), en); return -1; }
    entries_t e = { 0 };
    plat_list_dir(src, collect_cb, &e);
    int rc = 0;
    for (int i = 0; i < e.n && rc == 0; i++) {
        char sp[1024], dp[1024];
        path_join(sp, sizeof(sp), src, e.names[i]);
        path_join(dp, sizeof(dp), dst, e.names[i]);
        if (e.dirs[i]) {
            rc = copy_tree_rec(sp, dp, fat32, tp, err, en);
        } else {
            inst_ctx_t c2 = { tp->outer ? tp->outer->cancel : NULL, tree_progress, tp, NULL,
                              tp->outer ? tp->outer->keep_source : 0 };
            rc = move_or_copy_file(sp, dp, fat32 ? FILE_SPLIT_SIZE : 0, 0, &c2, err, en);
            tp->base += e.sizes[i];
        }
    }
    entries_free(&e);
    if (rc == 0 && !(tp->outer && tp->outer->keep_source)) plat_rmdir(src);
    return rc;
}

int move_or_copy_tree(const char *src, const char *dst, int fat32, const inst_ctx_t *c, char *err, size_t en)
{
    char parent[700];
    str_copy(parent, dst, sizeof(parent));
    char *s = strrchr(parent, '/');
    if (s) { *s = 0; plat_mkdirs(parent); }
    if (!(c && c->keep_source) && !(fat32 && tree_has_big_file(src)) && plat_rename(src, dst) == 0) return 0;
    tree_prog_t tp = { c, 0, tree_size(src) };
    uint64_t free_b = plat_free_space(parent);
    if (free_b && free_b < tp.total) {
        str_copy(err, L("Spazio insufficiente sulla destinazione.", "Not enough space on the destination."), en);
        return -1;
    }
    return copy_tree_rec(src, dst, fat32, &tp, err, en);
}

/* ---------- .pkg ---------- */

int pkg_content_id(const char *pkg, char *out, size_t n)
{
    unsigned char h[0x60];
    out[0] = 0;
    FILE *f = fopen(pkg, "rb");
    if (!f) return -1;
    size_t r = fread(h, 1, sizeof(h), f);
    fclose(f);
    if (r < sizeof(h) || h[0] != 0x7F || h[1] != 'P' || h[2] != 'K' || h[3] != 'G') return -1;
    char id[37];
    memcpy(id, h + 0x30, 36);
    id[36] = 0;
    for (int i = 0; i < 36; i++) {
        unsigned char ch = (unsigned char)id[i];
        if (!(isalnum(ch) || ch == '-' || ch == '_')) return -1;
    }
    str_copy(out, id, n);
    return 0;
}

static const char *game_pkg_root(char *buf, size_t n)
{
    path_join(buf, n, plat_hdd_root(), "vsh/game_pkg");
    return buf;
}

/* Scrittura dei file .pdb (Project Database) che descrivono un'attività di installazione.
 * Formato: intestazione a 32 bit, poi voci {id, dimensione, dimensione, valore} in big-endian. */
static void be32(FILE *f, uint32_t v) { unsigned char b[4] = { v >> 24, v >> 16, v >> 8, v }; fwrite(b, 1, 4, f); }
static void be64(FILE *f, uint64_t v) { be32(f, (uint32_t)(v >> 32)); be32(f, (uint32_t)v); }
static void pdb_u8(FILE *f, uint32_t id, uint8_t v) { be32(f, id); be32(f, 1); be32(f, 1); fputc(v, f); }
static void pdb_u32(FILE *f, uint32_t id, uint32_t v) { be32(f, id); be32(f, 4); be32(f, 4); be32(f, v); }
static void pdb_u64(FILE *f, uint32_t id, uint64_t v) { be32(f, id); be32(f, 8); be32(f, 8); be64(f, v); }
static void pdb_str(FILE *f, uint32_t id, const char *s)
{
    uint32_t len = (uint32_t)strlen(s) + 1;
    be32(f, id); be32(f, len); be32(f, len);
    fwrite(s, 1, len, f);
}

static int write_pdb(const char *path, int extended, uint64_t size, const char *title, const char *file_name,
                     const char *icon)
{
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    be32(f, 0);                       /* versione */
    pdb_u32(f, 0x64, 0);
    pdb_u32(f, 0x65, 0);
    pdb_u8(f, 0x66, 0);
    pdb_u32(f, 0x6B, 3);              /* tipo attività: installazione */
    pdb_u32(f, 0x68, 0);
    pdb_u32(f, 0x6C, 0);
    pdb_u8(f, 0xDA, 1);
    pdb_u8(f, 0xCD, 1);
    pdb_u64(f, 0xD0, size);           /* byte già scaricati */
    pdb_u64(f, 0xCE, size);           /* dimensione del pacchetto */
    pdb_str(f, 0x69, title);          /* titolo mostrato dall'XMB */
    pdb_str(f, 0xCB, file_name);      /* nome del .pkg nella cartella */
    if (extended) pdb_str(f, 0x00, icon);
    pdb_str(f, 0x6A, icon);           /* icona (PNG senza estensione) */
    pdb_u32(f, 0xF0, 5);
    pdb_u8(f, 0xF1, 1);
    pdb_u8(f, 0xF2, 0);
    pdb_u32(f, 0xF4, 0x1962);
    pdb_u8(f, 0xDA, 1);
    pdb_u8(f, 0xCD, 0);
    pdb_u8(f, 0xEC, 1);
    pdb_u8(f, 0xFC, 0);
    return fclose(f) == 0 ? 0 : -1;
}

int install_pkg_xmb_task(const char *pkg, const inst_ctx_t *c, char *final_path, size_t n, char *err, size_t en)
{
    char root[512], task[600], name[128], dst[760], icon[700], tmp[700];
    game_pkg_root(root, sizeof(root));
    if (plat_mkdirs(root) != 0) { str_copy(err, L("Impossibile creare la coda di installazione.", "Could not create the install queue."), en); return -1; }
    uint32_t id = 80000002;
    for (;; id++) {
        str_printf(task, sizeof(task), "%s/%u", root, (unsigned)id);
        if (!plat_exists(task)) break;
    }
    if (plat_mkdir(task) != 0 && !plat_is_dir(task)) { str_copy(err, L("Impossibile creare la coda di installazione.", "Could not create the install queue."), en); return -1; }

    if (pkg_content_id(pkg, name, sizeof(name) - 4) == 0) str_cat(name, ".pkg", sizeof(name));
    else { str_copy(name, path_basename(pkg), sizeof(name)); path_sanitize_name(name); }
    int64_t size = plat_file_size(pkg);
    path_join(icon, sizeof(icon), task, "ICON_FILE");
    path_join(tmp, sizeof(tmp), plat_app_dir(), "../ICON0.PNG");
    if (file_copy(tmp, icon, NULL, NULL, NULL) != 0) {
        path_join(tmp, sizeof(tmp), plat_app_dir(), "ICON0.PNG");
        file_copy(tmp, icon, NULL, NULL, NULL);
    }
    char title[160];
    str_printf(title, sizeof(title), "\xE2\x98\x85 %s", c && c->title && c->title[0] ? c->title : name);
    char d0[700], d1[700], f0[700];
    path_join(d0, sizeof(d0), task, "d0.pdb");
    path_join(d1, sizeof(d1), task, "d1.pdb");
    path_join(f0, sizeof(f0), task, "f0.pdb");
    FILE *ef = fopen(f0, "wb");
    if (ef) fclose(ef);
    if (write_pdb(d0, 0, (uint64_t)MAX(0, size), title, name, icon) != 0 ||
        write_pdb(d1, 1, (uint64_t)MAX(0, size), title, name, icon) != 0 || !ef) {
        dir_remove_recursive(task);
        str_copy(err, L("Impossibile scrivere la coda di installazione.", "Could not write the install queue."), en);
        return -1;
    }
    path_join(dst, sizeof(dst), task, name);
    if (move_or_copy_file(pkg, dst, 0, 0, c, err, en) != 0) {
        dir_remove_recursive(task);
        return -1;
    }
    str_copy(final_path, dst, n);
    return 0;
}

int install_pkg_to_folder(const char *pkg, const char *folder, const inst_ctx_t *c, char *final_path, size_t n,
                          char *err, size_t en)
{
    char dst[760], name[256];
    int64_t size = plat_file_size(pkg);
    if (install_is_usb(folder) && size > (int64_t)FAT32_MAX_FILE) {
        str_copy(err, L("Pacchetto oltre 4 GB: una chiavetta FAT32 non può contenerlo.", "Package over 4 GB: a FAT32 drive cannot hold it."), en);
        return -2;
    }
    plat_mkdirs(folder);
    str_copy(name, path_basename(pkg), sizeof(name));
    path_sanitize_name(name);
    if (!str_ends_ci(name, ".pkg")) str_cat(name, ".pkg", sizeof(name));
    path_join(dst, sizeof(dst), folder, name);
    unique_path(dst, sizeof(dst));
    if (move_or_copy_file(pkg, dst, 0, 0, c, err, en) != 0) return -1;
    str_copy(final_path, dst, n);
    return 0;
}

int install_game_folder(const char *game_dir, const char *root, const inst_ctx_t *c, char *final_path, size_t n,
                        char *err, size_t en)
{
    char sfo[700], name[200], dst[760];
    sfo_info_t info;
    path_join(sfo, sizeof(sfo), game_dir, "PS3_GAME/PARAM.SFO");
    if (sfo_read(sfo, &info) == 0 && info.title[0]) {
        if (info.title_id[0]) str_printf(name, sizeof(name), "%s [%s]", info.title, info.title_id);
        else str_copy(name, info.title, sizeof(name));
    } else {
        str_copy(name, path_basename(game_dir), sizeof(name));
    }
    path_sanitize_name(name);
    char games[700];
    path_join(games, sizeof(games), root, "GAMES");
    plat_mkdirs(games);
    path_join(dst, sizeof(dst), games, name);
    unique_path(dst, sizeof(dst));
    if (move_or_copy_tree(game_dir, dst, install_is_usb(root), c, err, en) != 0) return -1;
    str_copy(final_path, dst, n);
    return 0;
}

const char *iso_folder_for(const char *iso)
{
    char sys[33] = { 0 };
    FILE *f = fopen(iso, "rb");
    int64_t size = plat_file_size(iso);
    if (f) {
        if (fseek(f, 0x8008L, SEEK_SET) == 0 && fread(sys, 1, 32, f) == 32) sys[32] = 0;
        fclose(f);
    }
    if (strstr(sys, "PS3")) return "PS3ISO";
    if (strstr(sys, "PSP")) return "PSPISO";
    const char *name = path_basename(iso);
    if (strstr(sys, "PLAYSTATION")) {
        if (str_find_ci(name, "ps1") || str_find_ci(name, "psx")) return "PSXISO";
        if (str_find_ci(name, "ps2")) return "PS2ISO";
        return size > 900LL * 1024 * 1024 ? "PS2ISO" : "PSXISO";
    }
    if (str_find_ci(name, "psp")) return "PSPISO";
    if (str_find_ci(name, "ps2")) return "PS2ISO";
    return "PS3ISO";
}

int install_iso(const char *iso, const char *root, const inst_ctx_t *c, char *final_path, size_t n, char *err, size_t en)
{
    const char *folder = iso_folder_for(iso);
    char dir[700], dst[760], name[256];
    int usb = install_is_usb(root);
    int64_t size = plat_file_size(iso);
    int split = 0;
    if (usb && size > (int64_t)FAT32_MAX_FILE) {
        if (strcmp(folder, "PS3ISO") != 0) {
            str_copy(err, L("ISO oltre 4 GB: su FAT32 si possono dividere solo le ISO PS3.", "ISO over 4 GB: only PS3 ISOs can be split on FAT32."), en);
            return -2;
        }
        split = 1;
    }
    path_join(dir, sizeof(dir), root, folder);
    plat_mkdirs(dir);
    str_copy(name, path_basename(iso), sizeof(name));
    path_sanitize_name(name);
    path_join(dst, sizeof(dst), dir, name);
    unique_path(dst, sizeof(dst));
    if (move_or_copy_file(iso, dst, split ? ISO_SPLIT_SIZE : 0, 1, c, err, en) != 0) return -1;
    if (split) str_printf(final_path, n, "%s.0", dst);
    else str_copy(final_path, dst, n);
    return 0;
}

static void count_cb(const char *name, int is_dir, uint64_t size, void *ctx)
{
    (void)name; (void)size;
    if (is_dir) (*(int *)ctx)++;
}

int install_pending_tasks(void)
{
    char root[512];
    int n = 0;
    game_pkg_root(root, sizeof(root));
    plat_list_dir(root, count_cb, &n);
    return n;
}
