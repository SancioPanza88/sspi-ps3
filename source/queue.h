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

/* Destinazioni: 0 = HDD interno, 1..8 = /dev_usb000..007 */
#define DEST_HDD 0

/* Richiesta di aggiunta alla coda */
typedef struct {
    const char *title, *title_id, *kind, *label;
    const char *urls[Q_MAX_PARTS]; /* link diretti (più parti per i RAR multiparte) */
    int nurls;
    const char *local_path;        /* file locale (USB) al posto dei link */
    const char *file_name, *sha256, *password;
    uint64_t size;
    int dest;                      /* -1 = impostazione predefinita */
} qrequest_t;

/* Vista di un elemento per l'interfaccia */
typedef struct {
    uint32_t id;
    char title[128], title_id[16], kind[12], label[128], file_name[160];
    char error[220], note[220];
    qstate_t state;
    uint64_t done, total;
    double speed;
    int part, parts, pkg_count, local, dest, conns;
    int install_on_exit;           /* pacchetto in coda di installazione XMB */
    uint32_t eta;
} qview_t;

void queue_init(void);
void queue_start_worker(void);
void queue_shutdown(void);

uint32_t queue_add(const qrequest_t *r);
int queue_count(void);
int queue_snapshot(qview_t *out, int max);

void queue_pause(uint32_t id);
void queue_resume(uint32_t id);
void queue_retry(uint32_t id);
void queue_remove(uint32_t id);
void queue_install(uint32_t id);  /* prepara l'installazione automatica dall'XMB */
void queue_clear_finished(void);
void queue_pause_all(int pause);

const char *queue_state_label(qstate_t s);
int queue_find_by_url(const char *url);
const char *dest_name(int dest);   /* "HDD", "USB000"... */
const char *dest_root(int dest);   /* /dev_hdd0, /dev_usb000... */

#endif
