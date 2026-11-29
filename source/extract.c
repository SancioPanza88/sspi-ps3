#include "extract.h"
#include "platform.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#ifdef SSPI_PS3
#include <zip.h>
#include <unrar.h>
#include <un7zip.h>
#endif

int archive_type(const char *name)
{
    if (str_ends_ci(name, ".zip")) return ARC_ZIP;
    if (str_ends_ci(name, ".rar")) return ARC_RAR;
    if (str_ends_ci(name, ".7z")) return ARC_7Z;
    return ARC_NONE;
}

int archive_is_secondary_volume(const char *name)
{
    const char *p = str_find_ci(name, ".part");
    if (p && str_ends_ci(name, ".rar")) {
        int n = atoi(p + 5);
        return n > 1;
    }
    size_t l = strlen(name);
    /* vecchio schema: .r00, .r01, ... */
    if (l > 4 && name[l - 4] == '.' && tolower((unsigned char)name[l - 3]) == 'r' &&
        isdigit((unsigned char)name[l - 2]) && isdigit((unsigned char)name[l - 1])) return 1;
    return 0;
}

/* evita percorsi assoluti o con ".." dentro l'archivio */
__attribute__((unused)) static int safe_member(const char *name)
{
    if (!name[0] || name[0] == '/' || name[0] == '\\') return 0;
    const char *p = name;
    while (*p) {
        if (p[0] == '.' && p[1] == '.' && (p[2] == '/' || p[2] == '\\' || p[2] == 0)) return 0;
        while (*p && *p != '/' && *p != '\\') p++;
        while (*p == '/' || *p == '\\') p++;
    }
    return 1;
}

__attribute__((unused)) static void ensure_parent(const char *path)
{
    char dir[1024];
    str_copy(dir, path, sizeof(dir));
    char *s = strrchr(dir, '/');
    if (s) { *s = 0; plat_mkdirs(dir); }
}

#ifdef SSPI_PS3

/* ---------- ZIP (libzip) ---------- */
static int extract_zip(const char *archive, const char *dest, volatile int *cancel,
                       extract_progress_cb cb, void *ctx, char *err, size_t en)
{
    int zerr = 0;
    struct zip *z = zip_open(archive, 0, &zerr);
    if (!z) { str_printf(err, en, "%s (%d)", L("Archivio ZIP non valido", "Invalid ZIP archive"), zerr); return -1; }
    int n = zip_get_num_files(z);
    uint64_t total = 0, done = 0;
    struct zip_stat st;
    for (int i = 0; i < n; i++) if (zip_stat_index(z, i, 0, &st) == 0) total += (uint64_t)st.size;
    char *buf = malloc(1024 * 1024);
    if (!buf) { zip_close(z); return -1; }
    int rc = 0;
    for (int i = 0; i < n && rc == 0; i++) {
        if (zip_stat_index(z, i, 0, &st) != 0) continue;
        const char *name = st.name;
        if (!safe_member(name)) continue;
        char out[1024];
        path_join(out, sizeof(out), dest, name);
        size_t l = strlen(name);
        if (l && (name[l - 1] == '/' || name[l - 1] == '\\')) { plat_mkdirs(out); continue; }
        if (st.encryption_method != 0) {
            str_copy(err, L("ZIP protetto da password: non supportato, usa RAR o 7z.", "Password-protected ZIP is not supported, use RAR or 7z."), en);
            rc = -1; break;
        }
        ensure_parent(out);
        struct zip_file *zf = zip_fopen_index(z, i, 0);
        if (!zf) { str_printf(err, en, "%s: %s", L("Impossibile leggere", "Cannot read"), name); rc = -1; break; }
        FILE *f = fopen(out, "wb");
        if (!f) { zip_fclose(zf); str_printf(err, en, "%s: %s", L("Impossibile creare", "Cannot create"), name); rc = -1; break; }
        for (;;) {
            if (cancel && *cancel) { rc = -2; break; }
            ssize_t r = zip_fread(zf, buf, 1024 * 1024);
            if (r < 0) { str_printf(err, en, "%s: %s", L("Dati ZIP danneggiati", "Corrupt ZIP data"), name); rc = -1; break; }
            if (r == 0) break;
            if (fwrite(buf, 1, (size_t)r, f) != (size_t)r) { str_copy(err, L("Errore di scrittura (spazio esaurito?)", "Write error (out of space?)"), en); rc = -1; break; }
            done += (uint64_t)r;
            if (cb) cb(done, total, name, ctx);
        }
        fclose(f);
        zip_fclose(zf);
    }
    free(buf);
    zip_close(z);
    if (rc == -2) str_copy(err, L("Interrotto", "Interrupted"), en);
    return rc;
}

/* ---------- RAR (unrar) ---------- */
typedef struct {
    const char *password;
    volatile int *cancel;
    extract_progress_cb cb;
    void *ctx;
    uint64_t done, total;
    char current[256];
    int missing_volume, need_password;
} rar_ctx_t;

static int CALLBACK rar_callback(UINT msg, LPARAM user, LPARAM p1, LPARAM p2)
{
    rar_ctx_t *r = (rar_ctx_t *)(uintptr_t)user;
    switch (msg) {
    case UCM_CHANGEVOLUME:
        if (p2 == RAR_VOL_ASK) { r->missing_volume = 1; return -1; }
        return 1;
    case UCM_PROCESSDATA:
        if (r->cancel && *r->cancel) return -1;
        r->done += (uint64_t)p2;
        if (r->cb) r->cb(r->done, r->total, r->current, r->ctx);
        return 1;
    case UCM_NEEDPASSWORD:
        if (r->password && r->password[0]) {
            str_copy((char *)(uintptr_t)p1, r->password, (size_t)p2);
            return 1;
        }
        r->need_password = 1;
        return -1;
    default:
        return 0;
    }
}

static int extract_rar(const char *archive, const char *dest, const char *password, volatile int *cancel,
                       extract_progress_cb cb, void *ctx, char *err, size_t en)
{
    rar_ctx_t r;
    memset(&r, 0, sizeof(r));
    r.password = password;
    r.cancel = cancel;
    r.cb = cb;
    r.ctx = ctx;

    /* primo passaggio: dimensione totale */
    struct RAROpenArchiveDataEx od;
    struct RARHeaderDataEx *hd = calloc(1, sizeof(struct RARHeaderDataEx));
    if (!hd) return -1;
    memset(&od, 0, sizeof(od));
    od.ArcName = (char *)archive;
    od.OpenMode = RAR_OM_LIST;
    HANDLE h = RAROpenArchiveEx(&od);
    if (h && od.OpenResult == 0) {
        RARSetCallback(h, rar_callback, (LPARAM)(uintptr_t)&r);
        if (password && password[0]) RARSetPassword(h, (char *)password);
        while (RARReadHeaderEx(h, hd) == ERAR_SUCCESS) {
            r.total += ((uint64_t)hd->UnpSizeHigh << 32) | hd->UnpSize;
            if (RARProcessFile(h, RAR_SKIP, NULL, NULL) != ERAR_SUCCESS) break;
        }
        RARCloseArchive(h);
    }
    r.missing_volume = r.need_password = 0;

    memset(&od, 0, sizeof(od));
    od.ArcName = (char *)archive;
    od.OpenMode = RAR_OM_EXTRACT;
    h = RAROpenArchiveEx(&od);
    if (!h || od.OpenResult != 0) {
        free(hd);
        str_printf(err, en, "%s (%u)", L("Archivio RAR non valido", "Invalid RAR archive"), od.OpenResult);
        return -1;
    }
    RARSetCallback(h, rar_callback, (LPARAM)(uintptr_t)&r);
    if (password && password[0]) RARSetPassword(h, (char *)password);
    int rc = 0, res;
    while ((res = RARReadHeaderEx(h, hd)) == ERAR_SUCCESS) {
        str_copy(r.current, hd->FileName, sizeof(r.current));
        if (!safe_member(hd->FileName)) { RARProcessFile(h, RAR_SKIP, NULL, NULL); continue; }
        int pr = RARProcessFile(h, RAR_EXTRACT, (char *)dest, NULL);
        if (pr != ERAR_SUCCESS) {
            if (cancel && *cancel) { str_copy(err, L("Interrotto", "Interrupted"), en); rc = -2; }
            else if (r.missing_volume) str_copy(err, L("Manca una parte dell'archivio RAR multiparte.", "A part of the multi-part RAR archive is missing."), en);
            else if (r.need_password || pr == ERAR_MISSING_PASSWORD) str_copy(err, L("L'archivio richiede una password.", "The archive needs a password."), en);
            else if (pr == ERAR_BAD_PASSWORD) str_copy(err, L("Password dell'archivio errata.", "Wrong archive password."), en);
            else if (pr == ERAR_ECREATE || pr == ERAR_EWRITE) str_copy(err, L("Errore di scrittura (spazio esaurito?)", "Write error (out of space?)"), en);
            else str_printf(err, en, "%s (%d)", L("Errore di estrazione RAR", "RAR extraction error"), pr);
            if (rc == 0) rc = -1;
            break;
        }
    }
    if (rc == 0 && res != ERAR_END_ARCHIVE) {
        if (r.missing_volume) str_copy(err, L("Manca una parte dell'archivio RAR multiparte.", "A part of the multi-part RAR archive is missing."), en);
        else if (res == ERAR_MISSING_PASSWORD || r.need_password) str_copy(err, L("L'archivio richiede una password.", "The archive needs a password."), en);
        else if (res == ERAR_BAD_PASSWORD) str_copy(err, L("Password dell'archivio errata.", "Wrong archive password."), en);
        else str_printf(err, en, "%s (%d)", L("Archivio RAR danneggiato", "Damaged RAR archive"), res);
        rc = -1;
    }
    RARCloseArchive(h);
    free(hd);
    return rc;
}

/* ---------- 7z (un7zip) ---------- */
static extract_progress_cb g7_cb;
static void *g7_ctx;

static void cb7z(const char *name, unsigned long size, unsigned num, unsigned total)
{
    if (g7_cb) g7_cb(num, total, name, g7_ctx);
    (void)size;
}

static int extract_7z(const char *archive, const char *dest, extract_progress_cb cb, void *ctx, char *err, size_t en)
{
    g7_cb = cb;
    g7_ctx = ctx;
    int rc = Extract7zFileEx(archive, dest, cb7z, DEFAULT_IN_BUF_SIZE);
    g7_cb = NULL;
    if (rc != 0) { str_printf(err, en, "%s (%d)", L("Errore di estrazione 7z", "7z extraction error"), rc); return -1; }
    return 0;
}

#endif /* SSPI_PS3 */

int extract_archive(const char *archive, const char *dest, const char *password, volatile int *cancel,
                    extract_progress_cb cb, void *ctx, char *err, size_t en)
{
    plat_mkdirs(dest);
#ifdef SSPI_PS3
    switch (archive_type(archive)) {
    case ARC_ZIP: return extract_zip(archive, dest, cancel, cb, ctx, err, en);
    case ARC_RAR: return extract_rar(archive, dest, password, cancel, cb, ctx, err, en);
    case ARC_7Z:  return extract_7z(archive, dest, cb, ctx, err, en);
    default: break;
    }
    str_copy(err, L("Formato di archivio non supportato", "Unsupported archive format"), en);
    return -1;
#else
    /* build di test su PC: usa gli strumenti di sistema */
    char cmd[2048];
    (void)password; (void)cancel;
    if (archive_type(archive) == ARC_ZIP) str_printf(cmd, sizeof(cmd), "unzip -o -q '%s' -d '%s' >/dev/null 2>&1", archive, dest);
    else if (archive_type(archive) == ARC_7Z) str_printf(cmd, sizeof(cmd), "7z x -y '-o%s' '%s' >/dev/null 2>&1", dest, archive);
    else { str_copy(err, "unsupported on host", en); return -1; }
    if (cb) cb(0, 1, path_basename(archive), ctx);
    int rc = system(cmd);
    if (cb) cb(1, 1, path_basename(archive), ctx);
    if (rc != 0) { str_copy(err, "host extraction failed", en); return -1; }
    return 0;
#endif
}
