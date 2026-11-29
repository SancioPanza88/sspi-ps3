/* Coda dei download con worker in background (porting di DownloadManager/ResidentDownloadService). */
#ifndef SSPI_QUEUE_H
#define SSPI_QUEUE_H

#include <stdint.h>
#include <stddef.h>

typedef enum {
    Q_QUEUED, Q_DOWNLOADING, Q_PAUSED, Q_VERIFYING, Q_EXTRACTING, Q_INSTALLING,
    Q_READY, Q_DONE, Q_ERROR
} qstate_t;

#define Q_MAX_PARTS 32

/* Richiesta di aggiunta alla coda */
typedef struct {
    const char *title, *title_id, *kind, *label;
    const char *urls[Q_MAX_PARTS]; /* link diretti (più parti per i RAR multiparte) */
    int nurls;
    const char *local_path;        /* file locale (USB) al posto dei link */
    const char *file_name, *sha256, *password;
    uint64_t size;
} qrequest_t;

/* Vista di un elemento per l'interfaccia */
typedef struct {
    uint32_t id;
    char title[128], title_id[16], kind[12], label[128], file_name[160];
    char error[220], note[220];
    qstate_t state;
    uint64_t done, total;
    double speed;
    int part, parts, pkg_count, local;
    uint32_t eta;
} qview_t;

void queue_init(void);
void queue_start_worker(void);
void queue_shutdown(void);

uint32_t queue_add(const qrequest_t *r);
int queue_count(void);
int queue_snapshot(qview_t *out, int max);
int queue_active_count(void);

void queue_pause(uint32_t id);
void queue_resume(uint32_t id);
void queue_retry(uint32_t id);
void queue_remove(uint32_t id);
void queue_install(uint32_t id);  /* riprova l'installazione via webMAN */
void queue_clear_finished(void);
void queue_pause_all(int pause);

const char *queue_state_label(qstate_t s);
int queue_find_by_url(const char *url);

/* Cartella dove il Package Manager del PS3 cerca i .pkg */
int install_move_to_packages(const char *src, char *final_path, size_t n, volatile int *cancel,
                             void (*progress)(uint64_t, uint64_t, void *), void *ctx, char *err, size_t en);
int webman_available(void);
int webman_install(const char *pkg_path, char *err, size_t en);

#endif
