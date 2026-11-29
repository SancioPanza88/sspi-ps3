/* Installazione e sistemazione dei contenuti scaricati sul PS3.
 *
 * - .pkg su HDD: coda di installazione dell'XMB (/dev_hdd0/vsh/game_pkg, installati dal sistema
 *   quando si torna all'XMB) oppure /dev_hdd0/packages per il Package Manager.
 * - .pkg su USB: radice della chiavetta, dove "Installa pacchetti" del Package Manager li trova.
 * - Cartelle di gioco PS3 (PS3_GAME) in GAMES, immagini ISO in PS3ISO/PS2ISO/PSXISO/PSPISO,
 *   su HDD o USB (formato usato da webMAN MOD / multiMAN). Su FAT32 i file oltre 4 GB vengono divisi.
 */
#ifndef SSPI_INSTALL_H
#define SSPI_INSTALL_H

#include <stdint.h>
#include <stddef.h>

typedef void (*inst_progress_cb)(uint64_t done, uint64_t total, void *ctx);

typedef struct {
    volatile int *cancel;
    inst_progress_cb progress;
    void *ctx;
    const char *title;      /* titolo da mostrare (XMB) */
    int keep_source;        /* copia senza cancellare l'originale (file su USB dell'utente) */
} inst_ctx_t;

enum { CONTENT_NONE, CONTENT_PKG, CONTENT_GAME, CONTENT_ISO, CONTENT_FILES };

/* (ridefinibili solo per i test su PC) */
#ifndef FAT32_MAX_FILE
#define FAT32_MAX_FILE 0xFFFFFFFFULL
#endif
#ifndef ISO_SPLIT_SIZE
#define ISO_SPLIT_SIZE 0xFFFF0000ULL    /* parti .iso.0, .iso.1 ... */
#endif
#ifndef FILE_SPLIT_SIZE
#define FILE_SPLIT_SIZE 0xFFFF0000ULL   /* parti .66600, .66601 ... */
#endif

int install_is_usb(const char *path);
/* Sposta (rename) o copia un file; split_size > 0 divide i file grandi in parti */
int move_or_copy_file(const char *src, const char *dst, uint64_t split_size, int split_iso, const inst_ctx_t *c,
                      char *err, size_t en);
int move_or_copy_tree(const char *src, const char *dst, int fat32, const inst_ctx_t *c, char *err, size_t en);

/* Crea un'attività di installazione per l'XMB e vi sposta il .pkg */
int install_pkg_xmb_task(const char *pkg, const inst_ctx_t *c, char *final_path, size_t n, char *err, size_t en);
/* Mette il .pkg in /dev_hdd0/packages o nella radice della USB */
int install_pkg_to_folder(const char *pkg, const char *folder, const inst_ctx_t *c, char *final_path, size_t n,
                          char *err, size_t en);
int install_game_folder(const char *game_dir, const char *root, const inst_ctx_t *c, char *final_path, size_t n,
                        char *err, size_t en);
int install_iso(const char *iso, const char *root, const inst_ctx_t *c, char *final_path, size_t n, char *err, size_t en);

/* Content ID dall'intestazione del .pkg (es. UP0001-NPUB30001_00-...) */
int pkg_content_id(const char *pkg, char *out, size_t n);
/* Tipo di ISO: "PS3ISO", "PS2ISO", "PSXISO" o "PSPISO" */
const char *iso_folder_for(const char *iso);
/* Conta le attività di installazione in attesa nell'XMB */
int install_pending_tasks(void);

#endif
